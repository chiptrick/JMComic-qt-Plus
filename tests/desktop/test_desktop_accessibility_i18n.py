#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Accessibility / i18n gate: real QML/TS coverage + runtime translator wiring.

替代旧版只查 `qsTr >= 50` / `Accessible > 0`（恒真）/ `unfinished == 0` 的弱断言：
  1. 统计 QML 中 qsTr(...) 调用数与唯一字面量，与 .ts 的 <message>/<translation>
     对比覆盖率（阈值见 MIN_TS_MESSAGE_RATIO / MIN_UNIQUE_COVERAGE），并输出未
     翻译清单（超过 MAX_UNTRANSLATED 个唯一串直接失败）；
  2. 逐块检查 AppButton / AppIconButton / AppSearchField 的 Accessible.role/name
     真实声明（注释剥离后按行定位 file:line，而非全文子串）；
  3. 结构化解析 main.cpp 的运行时接线：installTranslatorForLanguage 的加载/安装/
     回退、languageChanged -> setLayoutDirection -> engine.retranslate() 的连接
     顺序、启动时在 engine.loadFromModule 之前安装 translator；并检查 CMake 的
     qt_add_translations / I18N_TRANSLATED_LANGUAGES、SettingsVm::setLanguage 的
     持久化与语言信号、PageSettings 的语言选择绑定；
  4. 默认额外做一次带超时的运行时检查：用隔离配置（language=en_US，自定义域名
     指向 127.0.0.1、关闭 DoH/H3，确保不出网）启动 jmcomic_qml.exe，断言 stderr
     出现 `i18n: language=en_US`（证明 :/i18n/jmcomic_en_US.qm 资源真实加载，
     未回退 zh_CN）。可用 --skip-runtime 跳过，或用 --exe 指定产物。

退出码：0 通过；1 失败；2 环境不足（缺 QML/源文件或运行时 exe 不可用）。
"""
from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import time
import uuid
import xml.etree.ElementTree as ET
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
QML = ROOT / "cpp/shell/qmlui/qml"
TS_DIR = ROOT / "cpp/shell/qmlui/translations"
MAIN_CPP = ROOT / "cpp/shell/qmlui/main.cpp"
CMAKE = ROOT / "cpp/shell/qmlui/CMakeLists.txt"
SETTINGS_H = ROOT / "cpp/shell/qmlui/core/vm_settings.h"
SETTINGS_CPP = ROOT / "cpp/shell/qmlui/core/vm_settings.cpp"
PAGE_SETTINGS = QML / "pages/PageSettings.qml"

DEFAULT_EXES = [
    ROOT / "cpp/shell/qmlui/build/jmcomic_qml.exe",
    ROOT / "dist/JMComic-qt-win64/jmcomic_qml.exe",
]

# 2026-12-15 基线：QML qsTr 调用 839（唯一串 658）；jmcomic_en_US.ts
# <message> 411（唯一 source 357）；未翻译唯一串 317；ratio=411/839=0.4899，
# 唯一覆盖率=341/658=0.5182。阈值留少量余量并防止继续恶化。
MIN_TS_MESSAGE_RATIO = 0.45
MIN_UNIQUE_COVERAGE = 0.50
MAX_UNTRANSLATED = 330


def blank_comments(text: str) -> str:
    """Blank // and /* */ comments (strings kept, offsets/newlines preserved)."""
    out = list(text)
    i, n = 0, len(text)
    state = "code"
    quote = ""
    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if state == "code":
            if ch == "/" and nxt == "/":
                out[i] = out[i + 1] = " "
                state = "line"
                i += 2
                continue
            if ch == "/" and nxt == "*":
                out[i] = out[i + 1] = " "
                state = "block"
                i += 2
                continue
            if ch in ('"', "'", "`"):
                quote = ch
                state = "string"
                i += 1
                continue
            i += 1
            continue
        if state == "line":
            if ch == "\n":
                state = "code"
            else:
                out[i] = " "
            i += 1
            continue
        if state == "block":
            if ch == "*" and nxt == "/":
                out[i] = out[i + 1] = " "
                state = "code"
                i += 2
                continue
            if ch != "\n":
                out[i] = " "
            i += 1
            continue
        if ch == "\\":
            if i + 1 < n and text[i + 1] != "\n":
                i += 2
            else:
                i += 1
            continue
        if ch == quote:
            state = "code"
        i += 1
    return "".join(out)


def blank_cmake_comments(text: str) -> str:
    """CMake comment syntax: '#' to end of line, outside double-quoted strings."""
    out = list(text)
    in_quote = False
    escaped = False
    in_comment = False
    for i, ch in enumerate(text):
        if ch == "\n":
            in_comment = False
            continue
        if in_comment:
            out[i] = " "
            continue
        if in_quote:
            if escaped:
                escaped = False
                continue
            if ch == "\\":
                escaped = True
                continue
            if ch == '"':
                in_quote = False
            continue
        if ch == '"':
            in_quote = True
            continue
        if ch == "#":
            in_comment = True
            out[i] = " "
    return "".join(out)


def line_of(text: str, offset: int) -> int:
    return text.count("\n", 0, offset) + 1


def match_brace(code: str, open_idx: int):
    depth = 0
    i, n = open_idx, len(code)
    quote = ""
    while i < n:
        ch = code[i]
        if quote:
            if ch == "\\":
                i += 2
                continue
            if ch == quote:
                quote = ""
            i += 1
            continue
        if ch in ('"', "'", "`"):
            quote = ch
            i += 1
            continue
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return None


def extract_function(code: str, signature_regex: str):
    """Return (match, body, body_start) for `sig { ... }` with brace matching."""
    m = re.search(signature_regex, code)
    if not m:
        return None, "", 0
    open_idx = code.find("{", m.end() - 1)
    if open_idx < 0:
        return None, "", 0
    close_idx = match_brace(code, open_idx)
    if close_idx is None:
        return None, "", 0
    return m, code[open_idx + 1:close_idx], open_idx + 1


def find_line(code: str, pattern: str):
    m = re.search(pattern, code)
    return m


def unescape_qml(s: str) -> str:
    out = []
    i = 0
    while i < len(s):
        ch = s[i]
        if ch == "\\" and i + 1 < len(s):
            nxt = s[i + 1]
            if nxt == "n":
                out.append("\n")
            elif nxt == "t":
                out.append("\t")
            elif nxt == "r":
                out.append("\r")
            elif nxt in ('"', "'", "\\"):
                out.append(nxt)
            else:
                out.append(nxt)
            i += 2
            continue
        out.append(ch)
        i += 1
    return "".join(out)


def collect_qml_strings():
    files = sorted(QML.rglob("*.qml"))
    call_re = re.compile(r"\bqsTr\s*\(")
    lit_re = re.compile(r"""\bqsTr\s*\(\s*(?:"((?:[^"\\]|\\.)*)"|'((?:[^'\\]|\\.)*)')""")
    calls = 0
    literals = []
    for path in files:
        text = path.read_text(encoding="utf-8", errors="replace")
        calls += len(call_re.findall(text))
        for m in lit_re.finditer(text):
            raw = m.group(1) if m.group(1) is not None else m.group(2)
            literals.append(unescape_qml(raw))
    return files, calls, literals


def parse_ts_files():
    files = sorted(TS_DIR.glob("*.ts"))
    messages = 0
    translations = 0
    unfinished = 0
    obsolete = 0
    vanished = 0
    empty = 0
    sources = []
    parse_errors = []
    for path in files:
        try:
            tree = ET.fromstring(path.read_text(encoding="utf-8", errors="replace"))
        except ET.ParseError as exc:
            parse_errors.append(f"{path.name}: {exc}")
            continue
        for msg in tree.iter("message"):
            messages += 1
            src = msg.find("source")
            src_text = (src.text or "") if src is not None else ""
            sources.append(unescape_qml(src_text))
            tr = msg.find("translation")
            if tr is None:
                empty += 1
                continue
            translations += 1
            ttype = (tr.get("type") or "").lower()
            if ttype == "unfinished":
                unfinished += 1
            elif ttype == "obsolete":
                obsolete += 1
            elif ttype == "vanished":
                vanished += 1
            elif not (tr.text or "").strip():
                empty += 1
    return files, {
        "messages": messages,
        "translations": translations,
        "unfinished": unfinished,
        "obsolete": obsolete,
        "vanished": vanished,
        "empty": empty,
        "sources": sources,
        "errors": parse_errors,
    }


def find_qt_bin_dirs(explicit_qt: str | None):
    dirs = []
    candidates = []
    if explicit_qt:
        p = Path(explicit_qt)
        candidates += [p / "bin", p]
    for env_name in ("QTDIR", "QT_DIR", "QT_ROOT"):
        val = os.environ.get(env_name)
        if val:
            p = Path(val)
            candidates += [p / "bin", p]
    for base in (Path("C:/Qt"),):
        if base.is_dir():
            for kit in sorted(base.glob("*/mingw_64")) + sorted(base.glob("*/msvc2022_64")):
                candidates.append(kit / "bin")
            for tool in sorted(base.glob("Tools/mingw*_64")):
                candidates.append(tool / "bin")
    for c in candidates:
        try:
            if c.is_dir() and (c / "Qt6Core.dll").is_file() or (
                    c.is_dir() and c.name == "bin" and any(c.glob("libstdc++-6.dll"))):
                s = str(c.resolve())
                if s not in dirs:
                    dirs.append(s)
        except OSError:
            continue
    return dirs


def make_isolated_base(prefix: str) -> Path:
    up = os.environ.get("USERPROFILE")
    low = Path(up) / "AppData" / "LocalLow" if up else None
    if low and low.is_dir():
        base = low / f"{prefix}-{uuid.uuid4().hex[:10]}"
    else:
        base = Path(os.environ.get("TEMP", ".")) / f"{prefix}-{uuid.uuid4().hex[:10]}"
    for sub in ("cfg", "data", "cache"):
        (base / sub).mkdir(parents=True, exist_ok=True)
    return base


def run_runtime_language_check(exe: Path, timeout: float):
    """Launch exe in isolated config with language=en_US; expect i18n log line."""
    base = make_isolated_base("jmcomic-i18n")
    cfg, data, cache = base / "cfg", base / "data", base / "cache"
    ini = (
        "[ui]\r\n"
        "language=en_US\r\n"
        "logLevel=debug\r\n"
        "[proxy]\r\n"
        "customApiDomain=127.0.0.1\r\n"
        "customImgDomain=127.0.0.1\r\n"
        "http3On=false\r\n"
        "dohOn=false\r\ndohEnabled=false\r\nenableEch=false\r\n"
        "mode=0\r\napiLine=1\r\nimgLine=1\r\n"
    )
    (cfg / "ui.ini").write_text(ini, encoding="utf-8")
    out_path = base / "run.log"
    env = os.environ.copy()
    env["JM_UI_CONFIG"] = str(cfg)
    env["JM_DATA_DIR"] = str(data)
    env["JM_CACHE_DIR"] = str(cache)
    qt_dirs = find_qt_bin_dirs(None)
    if qt_dirs:
        env["PATH"] = ";".join(qt_dirs) + ";" + env.get("PATH", "")
    creationflags = 0
    if os.name == "nt":
        creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
    proc = None
    try:
        with open(out_path, "wb") as logf:
            proc = subprocess.Popen(
                [str(exe)],
                stdout=logf,
                stderr=subprocess.STDOUT,
                stdin=subprocess.DEVNULL,
                cwd=str(exe.parent),
                env=env,
                creationflags=creationflags,
            )
            start = time.monotonic()
            lang_seen = None
            exited = None
            while time.monotonic() - start < timeout:
                time.sleep(0.25)
                try:
                    data_bytes = out_path.read_bytes()
                except OSError:
                    data_bytes = b""
                text = data_bytes.decode("utf-8", errors="replace")
                m = re.search(r"i18n: language=([A-Za-z_]+)", text)
                if m:
                    lang_seen = m.group(1)
                    break
                rc = proc.poll()
                if rc is not None:
                    exited = rc
                    break
            elapsed = time.monotonic() - start
            if proc.poll() is None:
                proc.kill()
                try:
                    proc.wait(timeout=5)
                except Exception:
                    pass
            if lang_seen == "en_US":
                return True, f"exe={exe}; i18n: language=en_US (elapsed={elapsed:.2f}s)"
            if lang_seen is None:
                tail = ""
                try:
                    tail = out_path.read_bytes().decode("utf-8", errors="replace")[-300:]
                except OSError:
                    pass
                tail = " ".join(tail.split())
                return False, (f"exe={exe}; 未观察到 i18n: language=en_US "
                               f"(exited={exited}, elapsed={elapsed:.2f}s) tail={tail!r}")
            return False, (f"exe={exe}; 翻译未加载或回退：i18n: language={lang_seen} "
                           f"(elapsed={elapsed:.2f}s)")
    except OSError as exc:
        return None, f"无法启动 {exe}: {exc}"
    finally:
        if proc is not None and proc.poll() is None:
            proc.kill()
        shutil.rmtree(base, ignore_errors=True)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--exe", default=None, help="jmcomic_qml.exe path for runtime check")
    ap.add_argument("--skip-runtime", action="store_true",
                    help="只跑静态/覆盖率断言，不启动 exe")
    ap.add_argument("--timeout", type=float, default=20.0,
                    help="runtime startup timeout seconds (default 20)")
    args = ap.parse_args(argv)

    if hasattr(sys.stdout, "reconfigure"):
        try:
            sys.stdout.reconfigure(encoding="utf-8", errors="replace")
        except Exception:
            pass

    required = [QML, TS_DIR, MAIN_CPP, CMAKE, SETTINGS_H, SETTINGS_CPP, PAGE_SETTINGS]
    missing = [str(p) for p in required if not p.exists()]
    if missing:
        print(f"[ENV FAIL] missing: {', '.join(missing)}")
        return 2

    checks = []
    env_failures = 0
    skips = 0

    def check(name, ok, detail):
        checks.append(bool(ok))
        print(("PASS" if ok else "FAIL"), "|", name, "|", detail)

    def rel(p: Path) -> str:
        return p.resolve().relative_to(ROOT).as_posix()

    # ---- 1) QML qsTr / TS 覆盖率 ----
    qml_files, qs_calls, literals = collect_qml_strings()
    unique_lits = set(literals)
    check("qml files and qsTr calls",
          len(qml_files) > 0 and qs_calls > 0,
          f"files={len(qml_files)} qsTr_calls={qs_calls} unique_literals={len(unique_lits)}")

    ts_files, ts = parse_ts_files()
    ts_ok = (len(ts_files) > 0 and not ts["errors"] and ts["messages"] > 0
             and ts["messages"] == ts["translations"]
             and ts["unfinished"] == 0 and ts["obsolete"] == 0 and ts["vanished"] == 0
             and ts["empty"] == 0)
    check("ts catalog present and complete",
          ts_ok,
          f"files={[p.name for p in ts_files]} messages={ts['messages']} "
          f"translations={ts['translations']} unfinished={ts['unfinished']} "
          f"obsolete={ts['obsolete']} vanished={ts['vanished']} empty={ts['empty']}"
          + (f" errors={ts['errors']}" if ts["errors"] else ""))

    ts_sources = set(ts["sources"])
    covered_unique = unique_lits & ts_sources
    missing_unique = sorted(unique_lits - ts_sources)
    msg_ratio = (ts["messages"] / qs_calls) if qs_calls else 0.0
    unique_cov = (len(covered_unique) / len(unique_lits)) if unique_lits else 0.0
    check("ts coverage thresholds",
          msg_ratio >= MIN_TS_MESSAGE_RATIO and unique_cov >= MIN_UNIQUE_COVERAGE,
          f"messages/qsTr_calls={ts['messages']}/{qs_calls}={msg_ratio:.4f} "
          f"(>= {MIN_TS_MESSAGE_RATIO}); unique_covered={len(covered_unique)}/"
          f"{len(unique_lits)}={unique_cov:.4f} (>= {MIN_UNIQUE_COVERAGE})")

    sample = [s.replace("\n", "\\n") for s in missing_unique[:8]]
    check("untranslated qsTr strings within threshold",
          len(missing_unique) <= MAX_UNTRANSLATED,
          f"untranslated_unique={len(missing_unique)} (<= {MAX_UNTRANSLATED}) "
          f"sample={sample}")

    # ---- 2) 组件 Accessible 声明（注释剥离后的真实行） ----
    comp_checks = [
        ("AppButton.qml", "Accessible.role", "Accessible.Button"),
        ("AppButton.qml", "Accessible.name", "text"),
        ("AppIconButton.qml", "Accessible.name", "accessibleName"),
        ("AppSearchField.qml", "Accessible.role", "Accessible.EditableText"),
        ("AppSearchField.qml", "Accessible.name", "placeholder"),
    ]
    comp_ev = []
    comp_ok = True
    comp_cache = {}
    for fname, prop, expected in comp_checks:
        p = QML / "components" / fname
        if fname not in comp_cache:
            t = p.read_text(encoding="utf-8", errors="replace") if p.exists() else ""
            comp_cache[fname] = (t, blank_comments(t))
        t, code = comp_cache[fname]
        m = re.search(r"\b" + re.escape(prop) + r"\s*:\s*([^\n]+)", code)
        val = m.group(1).strip() if m else None
        if m and val == expected:
            comp_ev.append(f"{rel(p)}:{line_of(t, m.start())} {prop}: {expected}")
        else:
            comp_ev.append(f"{rel(p)}:0 expected {prop}: {expected}, got {val!r}")
            comp_ok = False
    check("component Accessible declarations", comp_ok, "; ".join(comp_ev))

    # ---- 3) main.cpp 翻译加载/切换接线 ----
    main_text = MAIN_CPP.read_text(encoding="utf-8", errors="replace")
    main_code = blank_comments(main_text)
    main_rel = rel(MAIN_CPP)

    cat_m = re.search(r"QString\s+i18nCatalogPath\s*\([^)]*\)\s*\{([^}]*)\}", main_code)
    cat_ok = cat_m is not None and ":/i18n/jmcomic_%1.qm" in cat_m.group(1)
    fn_m, fn_body, fn_start = extract_function(
        main_code, r"\bbool\s+installTranslatorForLanguage\s*\([^)]*\)\s*\{")
    fn_reqs = [
        ("removeTranslator", r"QCoreApplication::removeTranslator\s*\(\s*&translator\s*\)"),
        ("translator.load(i18nCatalogPath)", r"translator\.load\s*\(\s*i18nCatalogPath\s*\(\s*language\s*\)\s*\)"),
        ("installTranslator", r"QCoreApplication::installTranslator\s*\(\s*&translator\s*\)"),
        ("fallback zh_CN", r'effectiveLanguage\s*=\s*QStringLiteral\s*\(\s*"zh_CN"\s*\)'),
        ("return false on fallback", r"return\s+false\s*;"),
        ("zh_CN returns true", r'language\s*==\s*QStringLiteral\s*\(\s*"zh_CN"\s*\)'),
    ]
    fn_ev = []
    fn_ok = cat_ok and fn_m is not None
    if cat_m:
        fn_ev.append(f"{main_rel}:{line_of(main_text, cat_m.start())} i18nCatalogPath -> :/i18n/jmcomic_%1.qm"
                     if cat_ok else f"{main_rel}:{line_of(main_text, cat_m.start())} i18nCatalogPath 内容不符")
    if fn_m:
        fn_base = line_of(main_text, fn_m.start())
        fn_ev.append(f"{main_rel}:{fn_base} installTranslatorForLanguage")
        for label, pat in fn_reqs:
            mm = re.search(pat, fn_body)
            if mm:
                fn_ev.append(f"{main_rel}:{line_of(main_text, fn_start + mm.start())} {label}")
            else:
                fn_ev.append(f"{main_rel}:0 missing {label}")
                fn_ok = False
    else:
        fn_ev.append(f"{main_rel}:0 missing installTranslatorForLanguage")
    check("translator install/fallback implementation", fn_ok, "; ".join(fn_ev))

    conn_m = re.search(
        r"QObject::connect\s*\(\s*&SettingsVm::I\(\)\s*,\s*&SettingsVm::languageChanged\s*,\s*&engine\s*,",
        main_code)
    conn_ok = False
    conn_ev = []
    if conn_m:
        open_idx = main_code.find("{", conn_m.start())
        close_idx = match_brace(main_code, open_idx) if open_idx >= 0 else None
        if close_idx is not None:
            body = main_code[open_idx + 1:close_idx]
            body_start = open_idx + 1
            steps = [
                ("installTranslatorForLanguage", r"installTranslatorForLanguage\s*\(\s*appTranslator\s*,\s*language\s*,\s*&effective\s*\)"),
                ("setLayoutDirection", r"QGuiApplication::setLayoutDirection\s*\(\s*layoutDirectionForLanguage\s*\(\s*effective\s*\)\s*\)"),
                ("engine.retranslate()", r"engine\.retranslate\s*\(\s*\)"),
            ]
            lines = []
            order_ok = True
            for label, pat in steps:
                mm = re.search(pat, body)
                if mm:
                    ln = line_of(main_text, body_start + mm.start())
                    lines.append(ln)
                    conn_ev.append(f"{main_rel}:{ln} {label}")
                else:
                    conn_ev.append(f"{main_rel}:0 missing {label}")
                    order_ok = False
            conn_ok = order_ok and len(lines) == 3 and lines == sorted(lines)
            conn_ev.insert(0, f"{main_rel}:{line_of(main_text, conn_m.start())} connect languageChanged")
    else:
        conn_ev.append(f"{main_rel}:0 missing languageChanged connect")
    check("languageChanged -> setLayoutDirection -> retranslate order",
          conn_ok, "; ".join(conn_ev))

    tr_decl = find_line(main_code, r"\bQTranslator\s+appTranslator\s*;")
    tr_install = find_line(main_code, r"installTranslatorForLanguage\s*\(\s*appTranslator\s*,\s*appLanguage")
    engine_load = find_line(main_code, r"engine\.loadFromModule\s*\(")
    startup_ok = (tr_decl and tr_install and engine_load
                  and line_of(main_text, tr_decl.start()) < line_of(main_text, engine_load.start())
                  and line_of(main_text, tr_install.start()) < line_of(main_text, engine_load.start()))
    check("startup installs translator before engine.loadFromModule",
          bool(startup_ok),
          f"{main_rel}:{line_of(main_text, tr_decl.start()) if tr_decl else 0} appTranslator; "
          f"{main_rel}:{line_of(main_text, tr_install.start()) if tr_install else 0} install; "
          f"{main_rel}:{line_of(main_text, engine_load.start()) if engine_load else 0} engine.loadFromModule")

    # ---- 4) CMake 翻译资源 ----
    cmake_text = CMAKE.read_text(encoding="utf-8", errors="replace")
    cmake_code = blank_cmake_comments(cmake_text)
    qt_scope = find_line(cmake_code, r"qt_standard_project_setup\s*\([^)]*I18N_TRANSLATED_LANGUAGES\s+en_US")
    tr_call = find_line(cmake_code, r"qt_add_translations\s*\(")
    tr_ok = False
    tr_ev = []
    if tr_call:
        start = tr_call.start()
        open_paren = cmake_code.find("(", start)
        depth = 0
        end = open_paren
        for i in range(open_paren, len(cmake_code)):
            if cmake_code[i] == "(":
                depth += 1
            elif cmake_code[i] == ")":
                depth -= 1
                if depth == 0:
                    end = i
                    break
        block = cmake_code[open_paren:end + 1]
        ts_m = re.search(r"TS_FILES\s+[^\n]*jmcomic_en_US\.ts", block)
        tr_ok = qt_scope is not None and ts_m is not None
        tr_ev.append(f"{rel(CMAKE)}:{line_of(cmake_text, tr_call.start())} qt_add_translations")
        if ts_m:
            tr_ev.append(f"{rel(CMAKE)}:{line_of(cmake_text, open_paren + ts_m.start())} TS_FILES jmcomic_en_US.ts")
        if qt_scope:
            tr_ev.append(f"{rel(CMAKE)}:{line_of(cmake_text, qt_scope.start())} I18N_TRANSLATED_LANGUAGES en_US")
    check("cmake embeds en_US translation catalog", tr_ok, "; ".join(tr_ev) or "missing")

    # ---- 5) SettingsVm + PageSettings 语言切换产品代码 ----
    sh_text = SETTINGS_H.read_text(encoding="utf-8", errors="replace")
    sh_code = blank_comments(sh_text)
    sc_text = SETTINGS_CPP.read_text(encoding="utf-8", errors="replace")
    sc_code = blank_comments(sc_text)
    prop_m = find_line(sh_code, r"Q_PROPERTY\s*\(\s*QString\s+language\b[^\n]*NOTIFY\s+languageChanged\s*\)")
    sig_m = find_line(sh_code, r"\bvoid\s+languageChanged\s*\(\s*const\s+QString\s*&language\s*\)\s*;")
    set_m, set_body, set_start = extract_function(
        sc_code, r"\bvoid\s+SettingsVm::setLanguage\s*\(\s*const\s+QString\s*&language\s*\)\s*\{")
    set_reqs = [
        ("NormalizeLanguage", r"UiPrefs::NormalizeLanguage\s*\(\s*language\s*\)"),
        ("UiPrefs::SetLanguage", r"UiPrefs::SetLanguage\s*\(\s*normalized\s*\)"),
        ("readback check", r'UiPrefs::GetString\s*\(\s*QStringLiteral\s*\(\s*"language"\s*\)\s*\)\s*!=\s*normalized'),
        ("emit languageChanged", r"emit\s+languageChanged\s*\(\s*normalized\s*\)"),
    ]
    set_ev = []
    set_ok = bool(prop_m and sig_m and set_m)
    if prop_m:
        set_ev.append(f"{rel(SETTINGS_H)}:{line_of(sh_text, prop_m.start())} Q_PROPERTY language NOTIFY languageChanged")
    if sig_m:
        set_ev.append(f"{rel(SETTINGS_H)}:{line_of(sh_text, sig_m.start())} signal languageChanged")
    if set_m:
        set_ev.append(f"{rel(SETTINGS_CPP)}:{line_of(sc_text, set_m.start())} SettingsVm::setLanguage")
        for label, pat in set_reqs:
            mm = re.search(pat, set_body)
            if mm:
                set_ev.append(f"{rel(SETTINGS_CPP)}:{line_of(sc_text, set_start + mm.start())} {label}")
            else:
                set_ev.append(f"{rel(SETTINGS_CPP)}:0 missing {label}")
                set_ok = False
    else:
        set_ev.append(f"{rel(SETTINGS_CPP)}:0 missing SettingsVm::setLanguage")
    check("SettingsVm language property/persist/emit", set_ok, "; ".join(set_ev))

    ps_text = PAGE_SETTINGS.read_text(encoding="utf-8", errors="replace")
    ps_code = blank_comments(ps_text)
    sel_read = find_line(ps_code, r"Settings\.language\s*===\s*modelData\.value")
    sel_write = find_line(ps_code, r"Settings\.language\s*=\s*modelData\.value")
    has_zh = re.search(r"""["']zh_CN["']""", ps_code)
    has_en = re.search(r"""["']en_US["']""", ps_code)
    check("PageSettings language selector bindings",
          bool(sel_read and sel_write and has_zh and has_en),
          f"{rel(PAGE_SETTINGS)}:{line_of(ps_text, sel_read.start()) if sel_read else 0} "
          f"selected binding; :{line_of(ps_text, sel_write.start()) if sel_write else 0} "
          f"click setter; zh_CN_line={line_of(ps_text, has_zh.start()) if has_zh else 0} "
          f"en_US_line={line_of(ps_text, has_en.start()) if has_en else 0}")

    # ---- 6) 运行时检查：启动加载 en_US catalog ----
    if args.skip_runtime:
        skips += 1
        print("SKIP | runtime startup language=en_US | --skip-runtime")
    else:
        exe = Path(args.exe).resolve() if args.exe else next(
            (p for p in DEFAULT_EXES if p.is_file()), None)
        if exe is None or not exe.is_file():
            env_failures += 1
            print("ENV | runtime startup language=en_US | exe missing "
                  f"(checked {', '.join(str(p) for p in DEFAULT_EXES)})")
        else:
            ok, detail = run_runtime_language_check(exe, args.timeout)
            if ok is None:
                env_failures += 1
                print("ENV | runtime startup language=en_US |", detail)
            else:
                check("runtime startup language=en_US", ok, detail)

    total = len(checks)
    failed = checks.count(False)
    print(f"SUMMARY: checks={total} pass={total - failed} fail={failed} "
          f"env={env_failures} skip={skips}")
    if failed:
        print("RESULT: FAIL")
        return 1
    if env_failures:
        print("RESULT: ENV")
        return 2
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
