#!/usr/bin/env python3
# coding:utf-8
"""JMComic-qt 测试状态报告生成器（F-01）。

目标：把本地门禁 runner 的**汇总行**自动采集进 markdown 报告，消除手写数字漂移。
不伪造任何数字：每个检查组的「汇总行」都来自 runner 自身输出；提取不到汇总行就
明确写 `NO SUMMARY（按失败处理）` 并把该组判为 FAIL。

覆盖的检查组（可用 --only 过滤，--list 查看命令）：
  1. host_tests          bash cpp/shell/host_tests/run_host_tests.sh
                         （19 个宿主目标；解析 `host tests: PASS a / FAIL b / SKIP c`）
  2. api_parity          python tests/api_parity/run_api_parity.py --no-build --skip-qml
                         （静态检查汇总 + C++ 测试退出码/汇总；--api-with-qml 可完整跑）
  3. security_scan       python tests/desktop/test_desktop_security_scan.py
                         （解析 `RESULT: PASS/FAIL (files=...,hits=...,allowed=...)`）
  4. apk_static          python tests/android/test_apk_static.py
                         （解析 `SUMMARY: PASS/FAIL (...)`；debug 证书预期 FAIL，如实记录）
  5. android_run_all     python tests/android/run_all.py --skip-device
                         （解析 `===== 汇总 =====` 中的 static-apk 行；设备侧未验证）
  6. android_host_tests  python python/android/tools/run_host_tests.py
                         （解析末行 `PASS n / FAIL m / SKIP k`）
  7. qml_regress         cpp/shell/qmlui/build/jmcomic_qml.exe --regress --size 1280x800
                         （解析末行 `PASS n / FAIL m / SKIP k`）
  8. regress_matrix      powershell ... -File tools/regress_matrix.ps1
                         （慢门禁：9 次 --regress 的 summary 行 + 最终 OK/FAIL 行）

输入方式（二选一；都不给时默认 `--from-logs build_logs`）：
  * `--run`：实际执行命令、捕获输出并解析汇总行、写报告；`--save-logs DIR` 可把
    各组完整输出按 `<name>.log` 落盘，供之后 `--from-logs` 快速重放。
  * `--from-logs <DIR|name=path,...>`：从已有日志解析（不执行任何测试），便于最后
    快速生成/复核报告。目录模式按 `<name>.log` / `<name>.txt` / `<name>.out`
    查找（qml_regress 兼容 `regress_latest.log`）。未显式给 `--only` 时：
    目录模式只选查到日志的组，`name=path` 映射模式只选映射里点名的组
    （点名但文件缺失仍会计入并按 NO LOG 判 FAIL）——报告会标注"部分生成"与未包含项。

判定口径（四态，与项目 A-04 约定一致）：
  * PASS：退出码成功且汇总行 FAIL=0、SKIP=0、PASS>0；
  * FAIL：退出码失败、汇总行 FAIL>0，或**提取不到汇总行（NO SUMMARY，按失败处理）**；
  * ENV ：环境不足 / 汇总行 SKIP>0 / 显式跳过（如 --skip-qml、--skip-device）——
          **未验证，不计入通过**；
  * 生成器退出码：0 = 全部 PASS；1 = 存在 FAIL；3 = 无 FAIL 但存在 ENV。

用法（在仓库根目录）：
    python tools/gen_test_report.py --list
    python tools/gen_test_report.py --run
    python tools/gen_test_report.py --run --only security_scan,qml_regress
    python tools/gen_test_report.py --run --only host_tests --host-no-build
    python tools/gen_test_report.py --from-logs build_logs
    python tools/gen_test_report.py --from-logs security_scan=logs/sec.log,qml_regress=build_logs/regress_latest.log
    python tools/gen_test_report.py --run --out docs/test_status_2026-12-15.md
"""
from __future__ import annotations

import argparse
import datetime as dt
import os
import re
import shlex
import subprocess
import sys
import time
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

EXIT_PASS = 0
EXIT_FAIL = 1
EXIT_ENV = 3

STATUS_PASS = "PASS"
STATUS_FAIL = "FAIL"
STATUS_ENV = "ENV"

NO_SUMMARY = "NO SUMMARY（按失败处理）"
NO_LOG_SUMMARY = "NO SUMMARY（按失败处理：未找到日志）"


# --------------------------------------------------------------------------- 基础工具


def _norm(text: str) -> str:
    return (text or "").replace("\r\n", "\n").replace("\r", "\n")


def _last_line(text: str, prefix: str, contains: str = "") -> str:
    found = ""
    for line in _norm(text).splitlines():
        if line.startswith(prefix) and (not contains or contains in line):
            found = line.rstrip()
    return found


def _last_match(pattern: str, text: str, flags: int = re.M) -> tuple[re.Match[str], str] | None:
    matches = list(re.finditer(pattern, _norm(text), flags))
    if not matches:
        return None
    m = matches[-1]
    return m, m.group(0).replace("\r", "").strip()


def _tail(text: str, lines: int = 15) -> list[str]:
    rows = [ln.rstrip() for ln in _norm(text).splitlines() if ln.strip()]
    return rows[-lines:]


def _first_dir(candidates) -> Path | None:
    for c in candidates:
        if c is None:
            continue
        p = Path(str(c).strip().strip('"'))
        if p.is_dir():
            return p
    return None


def _detect_tool_dirs() -> tuple[Path | None, Path | None]:
    """尽量定位 Qt bin 与 MinGW bin（与 run_api_parity.py / regress_matrix.ps1 同口径）。"""
    qt_bin = None
    raw = os.environ.get("QT_BIN", "").strip().strip('"')
    if raw and Path(raw).is_dir():
        qt_bin = Path(raw)
    if qt_bin is None:
        roots = []
        for name in ("QTDIR", "QT_PREFIX"):
            raw = os.environ.get(name, "").strip().strip('"')
            if raw:
                roots.append(Path(raw))
        for root in roots:
            for cand in (root / "bin", root / "mingw_64" / "bin", root / "lib" / "qt6" / "bin", root):
                if ((cand / "Qt6Core.dll").exists() or (cand / "qmake.exe").exists()
                        or (cand / "qmake6.exe").exists()):
                    qt_bin = cand
                    break
            if qt_bin:
                break
    if qt_bin is None:
        qt_bin = _first_dir([
            Path(r"C:/Qt/6.12.0/mingw_64/bin"),
            Path(r"C:/Qt/6.12.0/mingw_64"),
            Path("/usr/lib/qt6/bin"),
        ])
    mingw_bin = None
    raw = os.environ.get("MINGW_BIN", "").strip().strip('"')
    if raw and Path(raw).is_dir():
        mingw_bin = Path(raw)
    if mingw_bin is None:
        for cand in (Path(r"C:/Qt/Tools/mingw1310_64/bin"),):
            if (cand / "libstdc++-6.dll").exists() or (cand / "g++.exe").exists():
                mingw_bin = cand
                break
    return qt_bin, mingw_bin


def _env_with_qt(extra: dict[str, str] | None = None) -> dict[str, str]:
    env = os.environ.copy()
    qt_bin, mingw_bin = _detect_tool_dirs()
    prefix = [str(p) for p in (qt_bin, mingw_bin) if p]
    if prefix:
        env["PATH"] = os.pathsep.join(prefix) + os.pathsep + env.get("PATH", "")
    if extra:
        for k, v in extra.items():
            if v is not None:
                env[k] = str(v)
    return env


def _display_cmd(cmd: list[str], cwd: Path, env_overrides: dict[str, str] | None = None) -> str:
    try:
        rel_cwd = cwd.relative_to(ROOT).as_posix()
    except ValueError:
        rel_cwd = str(cwd)
    parts = []
    for k, v in (env_overrides or {}).items():
        if v:
            parts.append(f"{k}={v}")
    for arg in cmd:
        s = str(arg)
        if s == sys.executable:
            s = "python"
        try:
            p = Path(s)
            if p.is_absolute():
                s = p.relative_to(ROOT).as_posix()
        except (ValueError, OSError):
            pass
        parts.append(s)
    text = " ".join(parts)
    if rel_cwd not in ("", "."):
        text = f"(cd {rel_cwd} && {text})"
    return text


@dataclass
class Verdict:
    status: str
    summary_lines: list[str]
    detail_lines: list[str] = field(default_factory=list)
    reason: str = ""
    tail: list[str] = field(default_factory=list)


# --------------------------------------------------------------------------- 各 runner 汇总行解析


def parse_host_tests(output: str, rc: int | None) -> Verdict:
    text = _norm(output)
    summary_m = list(re.finditer(r"^host tests: PASS (\d+) / FAIL (\d+) / SKIP (\d+)\s*$", text, re.M))
    targets = re.findall(r"^== (\S+) == (PASS|FAIL|ENV) \((.*)\)\s*$", text, re.M)
    details = [f"== {n} == {k} ({d})" for n, k, d in targets]
    if not summary_m:
        return Verdict(STATUS_FAIL, [NO_SUMMARY], details,
                       "未提取到 runner 汇总行 `host tests: PASS a / FAIL b / SKIP c`"
                       + (f"（退出码 {rc}）" if rc is not None else ""))
    p, f, s = (int(x) for x in summary_m[-1].groups())
    summary = [summary_m[-1].group(0).strip()]
    if f > 0:
        return Verdict(STATUS_FAIL, summary, details, f"汇总行 FAIL={f} > 0")
    if rc == 1:
        return Verdict(STATUS_FAIL, summary, details, "runner 退出码 1（存在失败项）")
    if s > 0:
        return Verdict(STATUS_ENV, summary, details,
                       f"ENV/SKIP={s} 个目标因环境不足未验证（不计通过）")
    if rc == 3:
        return Verdict(STATUS_ENV, summary, details, "runner 退出码 3（ENV，环境不足未验证）")
    if rc is not None and rc != 0:
        return Verdict(STATUS_FAIL, summary, details, f"runner 退出码 {rc}")
    if p <= 0:
        return Verdict(STATUS_FAIL, summary, details, "汇总行 PASS=0（没有任何目标通过）")
    return Verdict(STATUS_PASS, summary, details, f"PASS={p} 个目标，FAIL=0，SKIP=0")


_STATIC_RE = re.compile(r"^静态检查：(\d+) 项，失败 (\d+)（(通过|失败)）\s*$")
_CPP_RE = re.compile(r"^C\+\+ 测试：(通过|失败|环境不足|跳过)（退出码 ([^；）]+)(?:；(.*))?）\s*$")
_QML_RE = re.compile(r"^QML 套件：(通过|失败|环境不足|跳过)（退出码 ([^；）]+)(?:；(.*))?）\s*$")


def parse_api_parity(output: str, rc: int | None) -> Verdict:
    text = _norm(output)
    stat_line = _last_line(text, "静态检查：")
    cpp_line = _last_line(text, "C++ 测试：", "（退出码")
    qml_line = _last_line(text, "QML 套件：", "（退出码")
    summary = [ln for ln in (stat_line, cpp_line, qml_line) if ln]
    details = []
    host_sum = _last_match(r"^PASS (\d+) / FAIL (\d+) / SKIP (\d+)\s*$", text)
    if host_sum:
        details.append("host_test_api_parity 汇总行: " + host_sum[1])
    missing = [label for label, line in (("静态检查", stat_line), ("C++ 测试", cpp_line),
                                         ("QML 套件", qml_line)) if not line]
    if missing or not (stat_line and _STATIC_RE.match(stat_line)):
        summary.append(NO_SUMMARY)
        return Verdict(STATUS_FAIL, summary, details,
                       "缺少汇总行：" + "、".join(missing or ["静态检查：格式无法解析"]))
    sm = _STATIC_RE.match(stat_line)
    cm = _CPP_RE.match(cpp_line)
    qm = _QML_RE.match(qml_line)
    if not (sm and cm and qm):
        summary.append(NO_SUMMARY)
        return Verdict(STATUS_FAIL, summary, details, "汇总行格式无法解析")
    n_static, n_bad, static_word = int(sm.group(1)), int(sm.group(2)), sm.group(3)
    cpp_state, qml_state = cm.group(1), qm.group(1)
    if static_word == "失败" or n_bad != 0:
        return Verdict(STATUS_FAIL, summary, details,
                       f"静态检查失败 {n_bad}/{n_static}")
    if cpp_state == "失败":
        return Verdict(STATUS_FAIL, summary, details, "C++ 测试失败")
    if qml_state == "失败":
        return Verdict(STATUS_FAIL, summary, details, "QML 套件失败")
    if rc == 1:
        return Verdict(STATUS_FAIL, summary, details, "run_api_parity.py 退出码 1")
    if cpp_state == "环境不足" or qml_state == "环境不足" or rc == 3:
        return Verdict(STATUS_ENV, summary, details, "子步骤环境不足（未验证）")
    if cpp_state == "跳过":
        return Verdict(STATUS_ENV, summary, details, "C++ 测试被跳过（未验证）")
    if qml_state == "跳过":
        return Verdict(STATUS_ENV, summary, details,
                       "QML 套件被显式跳过（--skip-qml，未验证；加 --api-with-qml 可完整跑）")
    if rc is not None and rc != 0:
        return Verdict(STATUS_FAIL, summary, details, f"run_api_parity.py 退出码 {rc}")
    if static_word == "通过" and cpp_state == "通过" and qml_state == "通过":
        return Verdict(STATUS_PASS, summary, details,
                       f"静态检查 {n_static} 项全通过；C++ 测试通过；QML 套件通过")
    return Verdict(STATUS_FAIL, summary, details, "汇总行状态组合无法判定为通过")


def parse_security_scan(output: str, rc: int | None) -> Verdict:
    text = _norm(output)
    result = _last_match(r"^RESULT: (PASS|FAIL) \(files=(\d+), hits=(\d+), allowed=(\d+)\)\s*$", text)
    details = []
    for line in text.splitlines():
        if re.match(r"^(PASS|FAIL) \| rule", line):
            details.append(line.rstrip())
        elif line.startswith("SCAN_FILES:"):
            details.append(line.rstrip())
    if not result:
        env_line = _last_line(text, "[ENV FAIL]")
        if env_line:
            details.append(env_line)
        return Verdict(STATUS_FAIL, [NO_SUMMARY], details,
                       "未提取到 `RESULT: PASS/FAIL (...)` 汇总行"
                       + (f"（退出码 {rc}）" if rc is not None else ""))
    m, raw = result
    summary = [raw]
    status_word = m.group(1)
    if status_word == "FAIL":
        return Verdict(STATUS_FAIL, summary, details,
                       f"扫描命中：files={m.group(2)} hits={m.group(3)} allowed={m.group(4)}")
    if rc is not None and rc != 0:
        return Verdict(STATUS_FAIL, summary, details,
                       f"RESULT: PASS 但进程退出码 {rc}（不一致）")
    return Verdict(STATUS_PASS, summary, details,
                   f"files={m.group(2)} hits=0 allowed={m.group(4)}")


def parse_apk_static(output: str, rc: int | None) -> Verdict:
    text = _norm(output)
    summary_line = _last_line(text, "SUMMARY:")
    env_line = _last_line(text, "[ENV ]")
    details = []
    for line in text.splitlines():
        if line.startswith("APK: ") or line.startswith("[FAIL] "):
            details.append(line.rstrip())
    if not summary_line:
        if env_line:
            details.append(env_line)
        return Verdict(STATUS_FAIL, [NO_SUMMARY], details,
                       "未提取到 `SUMMARY: PASS/FAIL (...)` 汇总行"
                       + (f"（退出码 {rc}）" if rc is not None else ""))
    summary = [summary_line]
    if summary_line.startswith("SUMMARY: PASS"):
        if rc is not None and rc != 0:
            return Verdict(STATUS_FAIL, summary, details,
                           f"SUMMARY: PASS 但进程退出码 {rc}（不一致）")
        return Verdict(STATUS_PASS, summary, details, "APK 静态门禁全部通过")
    return Verdict(STATUS_FAIL, summary, details,
                   "APK 静态门禁 FAIL（C-04：debug/非白名单证书按设计拒绝，如实记录不掩盖）")


def parse_android_run_all(output: str, rc: int | None) -> Verdict:
    text = _norm(output)
    lines = text.splitlines()
    start = None
    for i, line in enumerate(lines):
        if line.strip() == "===== 汇总 =====":
            start = i + 1
    details = []
    for line in lines:
        if line.startswith("[FAIL] ") or line.startswith("SUMMARY: FAIL"):
            details.append(line.rstrip())
    if start is None:
        env_line = _last_line(text, "[ENV FAIL]")
        if env_line:
            details.append(env_line)
        return Verdict(STATUS_FAIL, [NO_SUMMARY], details,
                       "未找到 `===== 汇总 =====` 段"
                       + (f"（退出码 {rc}）" if rc is not None else ""))
    block = [ln.rstrip() for ln in lines[start:] if ln.strip()]
    entries: list[tuple[str, str, str]] = []  # (name, state, raw)
    for line in block:
        m = re.match(r"^(\S+)\s+(PASS|FAIL|TIMEOUT)\s+exit=(-?\d+)\s+[\d.]+s\s*$", line)
        if m:
            entries.append((m.group(1), m.group(2), line))
            continue
        m2 = re.match(r"^(\S+)\s+未运行（(.*)）\s*$", line)
        if m2:
            entries.append((m2.group(1), "未运行", line))
    if not entries:
        return Verdict(STATUS_FAIL, [NO_SUMMARY] + block[-3:], details,
                       "汇总段没有可解析的步骤行")
    summary = [raw for _, _, raw in entries]
    states = {name: state for name, state, _ in entries}
    static_state = states.get("static-apk")
    if static_state is None:
        return Verdict(STATUS_FAIL, [NO_SUMMARY] + summary, details,
                       "汇总段缺少 static-apk 行")
    if static_state != "PASS" or any(st in ("FAIL", "TIMEOUT") for st in states.values()):
        return Verdict(STATUS_FAIL, summary, details,
                       "static-apk=" + str(static_state))
    if rc == 1:
        return Verdict(STATUS_FAIL, summary, details, "run_all.py 退出码 1")
    if rc == 2 or rc == 3:
        return Verdict(STATUS_ENV, summary, details, f"run_all.py 退出码 {rc}（环境不足）")
    not_run = [name for name, st in states.items() if st == "未运行"]
    if not_run:
        return Verdict(STATUS_ENV, summary, details,
                       "static-apk 通过，但 " + ", ".join(not_run) + " 未运行（--skip-device，未验证）")
    if rc is not None and rc != 0:
        return Verdict(STATUS_FAIL, summary, details, f"run_all.py 退出码 {rc}")
    return Verdict(STATUS_PASS, summary, details, "static-apk PASS，设备套件全部 PASS")


def parse_android_host_tests(output: str, rc: int | None) -> Verdict:
    text = _norm(output)
    summary_m = list(re.finditer(r"^PASS (\d+) / FAIL (\d+) / SKIP (\d+)\s*$", text, re.M))
    details = []
    for line in text.splitlines():
        if re.match(r"^\s{2}(PASS|FAIL|SKIP)\s+rc=", line) and not re.match(r"^\s{2}PASS\s+rc=", line):
            details.append(line.rstrip())
    if not summary_m:
        return Verdict(STATUS_FAIL, [NO_SUMMARY], details,
                       "未提取到末行 `PASS n / FAIL m / SKIP k`"
                       + (f"（退出码 {rc}）" if rc is not None else ""))
    p, f, s = (int(x) for x in summary_m[-1].groups())
    summary = [summary_m[-1].group(0).strip()]
    if f > 0:
        return Verdict(STATUS_FAIL, summary, details, f"FAIL={f} 个脚本失败")
    if rc == 1:
        return Verdict(STATUS_FAIL, summary, details, "run_host_tests.py 退出码 1")
    if s > 0:
        return Verdict(STATUS_ENV, summary, details,
                       f"SKIP={s} 个脚本环境不足/跳过（未验证，不计通过）")
    if rc == 3:
        return Verdict(STATUS_ENV, summary, details, "run_host_tests.py 退出码 3（ENV）")
    if rc is not None and rc != 0:
        return Verdict(STATUS_FAIL, summary, details, f"run_host_tests.py 退出码 {rc}")
    if p <= 0:
        return Verdict(STATUS_FAIL, summary, details, "PASS=0（没有脚本通过）")
    return Verdict(STATUS_PASS, summary, details, f"PASS={p} 个脚本，FAIL=0，SKIP=0")


def parse_qml_regress(output: str, rc: int | None) -> Verdict:
    text = _norm(output)
    summary_m = list(re.finditer(r"^PASS (\d+) / FAIL (\d+) / SKIP (\d+)\s*$", text, re.M))
    details = []
    for line in text.splitlines():
        if re.match(r"^\s*SKIP\s+", line):
            details.append(line.rstrip())
    if len(details) > 12:
        extra = len(details) - 12
        details = details[:12] + [f"...（共 {len(details)} 条 SKIP，仅列前 12 条）"]
    if not summary_m:
        return Verdict(STATUS_FAIL, [NO_SUMMARY], details,
                       "未提取到末行 `PASS n / FAIL m / SKIP k`"
                       + (f"（退出码 {rc}）" if rc is not None else ""))
    p, f, s = (int(x) for x in summary_m[-1].groups())
    summary = [summary_m[-1].group(0).strip()]
    if f > 0:
        return Verdict(STATUS_FAIL, summary, details, f"FAIL={f} > 0")
    if rc is not None and rc != 0:
        extra = "（退出码 2：Regression.qml 加载失败/驱动创建失败）" if rc == 2 else ""
        return Verdict(STATUS_FAIL, summary, details, f"jmcomic_qml 退出码 {rc}{extra}")
    if s > 0:
        return Verdict(STATUS_ENV, summary, details,
                       f"SKIP={s}（需要真实会话/外网的用例，未验证，不计通过）")
    if p <= 0:
        return Verdict(STATUS_FAIL, summary, details, "PASS=0（全 SKIP / 0 断言）")
    return Verdict(STATUS_PASS, summary, details, f"PASS={p}，FAIL=0，SKIP=0")


def parse_regress_matrix(output: str, rc: int | None) -> Verdict:
    text = _norm(output)
    summaries = []
    totals = [0, 0, 0]
    for m in re.finditer(r"^\s*summary: PASS (\d+) / FAIL (\d+) / SKIP (\d+)\s*$", text, re.M):
        summaries.append(m.group(0).strip())
        totals[0] += int(m.group(1))
        totals[1] += int(m.group(2))
        totals[2] += int(m.group(3))
    final_line = ""
    for line in text.splitlines():
        if line.startswith("OK: ") or line.startswith("FAIL: "):
            final_line = line.rstrip()
    details = []
    for line in text.splitlines():
        if "[FAIL]" in line or "[ENV FAIL]" in line:
            details.append(line.rstrip())
    if not summaries or not final_line:
        found = list(summaries)
        if final_line:
            found.append(final_line)
        return Verdict(STATUS_FAIL, [NO_SUMMARY] + found, details,
                       "未找到完整的 `summary: PASS n / FAIL m / SKIP k` 或最终 OK/FAIL 行"
                       + (f"（退出码 {rc}）" if rc is not None else ""))
    summary = summaries + [final_line]
    if final_line.startswith("FAIL:") or rc == 1:
        return Verdict(STATUS_FAIL, summary, details, "矩阵门禁失败（见 FAIL 行）")
    if any(int(m.group(2)) > 0 or int(m.group(1)) <= 0
           for m in re.finditer(r"summary: PASS (\d+) / FAIL (\d+) / SKIP (\d+)", "\n".join(summaries))):
        return Verdict(STATUS_FAIL, summary, details,
                       f"存在 FAIL>0 或 PASS=0 的运行（合计 PASS {totals[0]} / FAIL {totals[1]} / SKIP {totals[2]}）")
    if rc is not None and rc != 0:
        return Verdict(STATUS_FAIL if rc != 2 else STATUS_ENV, summary, details,
                       f"regress_matrix.ps1 退出码 {rc}")
    if totals[2] > 0:
        return Verdict(STATUS_ENV, summary, details,
                       f"{len(summaries)} 次运行 SKIP 合计 {totals[2]}（未验证，不计通过）")
    return Verdict(STATUS_PASS, summary, details,
                   f"{len(summaries)} 次运行合计 PASS {totals[0]} / FAIL 0 / SKIP 0")


# --------------------------------------------------------------------------- 检查组定义


@dataclass
class CheckGroup:
    name: str
    title: str
    timeout: int
    parse: object
    cmd: list[str] = field(default_factory=list)
    workdir: Path = ROOT
    env: dict[str, str] | None = None
    use_qt_env: bool = False
    log_names: tuple[str, ...] = ()
    note: str = ""
    slow: bool = False
    custom_runner: str = ""  # "host_no_build" 为特殊执行器


def _build_groups(args) -> list[CheckGroup]:
    py = sys.executable
    host_build_dir = None
    if args.host_build_dir:
        host_build_dir = Path(args.host_build_dir)
        if not host_build_dir.is_absolute():
            host_build_dir = (ROOT / host_build_dir).resolve()
    elif os.environ.get("BUILD_DIR"):
        host_build_dir = Path(os.environ["BUILD_DIR"])
    else:
        for cand in (ROOT / "cpp/shell/host_tests/build-win", ROOT / "cpp/shell/host_tests/build"):
            if cand.is_dir():
                host_build_dir = cand
                break

    groups: list[CheckGroup] = []

    # 1. 宿主测试（run_host_tests.sh）
    host_env = {}
    if host_build_dir is not None:
        # Git Bash / cmake 都接受正斜杠路径
        host_env["BUILD_DIR"] = host_build_dir.as_posix()
    groups.append(CheckGroup(
        name="host_tests",
        title="C++ 宿主测试（19 目标）",
        timeout=3600,
        parse=parse_host_tests,
        cmd=["bash", "cpp/shell/host_tests/run_host_tests.sh"],
        workdir=ROOT,
        env=host_env,
        log_names=("host_tests.log", "host_tests.txt", "host_tests.out"),
        note=("默认经 BUILD_DIR 复用已有 build-win（增量 cmake/ninja，无改动时秒级）；"
              "--host-no-build 不调用 cmake/ninja，直接按 run_host_tests.sh 的目标清单执行已有 exe。"),
        custom_runner="host_no_build" if args.host_no_build else "",
    ))

    # 2. API 对齐
    api_cmd = [py, "tests/api_parity/run_api_parity.py"]
    if not args.api_build:
        api_cmd.append("--no-build")
    if not args.api_with_qml:
        api_cmd.append("--skip-qml")
    groups.append(CheckGroup(
        name="api_parity",
        title="API 对齐静态门禁 + 离线 C++（可选 QML 套件）",
        timeout=1800,
        parse=parse_api_parity,
        cmd=api_cmd,
        workdir=ROOT,
        log_names=("api_parity.log", "api_parity.txt", "api_parity.out"),
        note=("默认 --no-build --skip-qml（QML 套件显式跳过时按 ENV 计，未验证）；"
              "--api-with-qml 会追加运行 --regress-suite api-parity-ui；--api-build 允许重编 host_test_api_parity。"),
    ))

    # 3. 桌面安全扫描
    groups.append(CheckGroup(
        name="security_scan",
        title="桌面安全静态门禁（security_scan）",
        timeout=300,
        parse=parse_security_scan,
        cmd=[py, "tests/desktop/test_desktop_security_scan.py"],
        workdir=ROOT,
        log_names=("security_scan.log", "security_scan.txt", "desktop_security_scan.log"),
        note="C-03 整改后的真实源码扫描：命中白名单为行级精确豁免；提取 `RESULT: PASS/FAIL (...)`。",
    ))

    # 4. APK 静态门禁
    groups.append(CheckGroup(
        name="apk_static",
        title="Android APK 静态门禁（test_apk_static.py）",
        timeout=600,
        parse=parse_apk_static,
        cmd=[py, "tests/android/test_apk_static.py"],
        workdir=ROOT,
        log_names=("apk_static.log", "apk_static.txt", "test_apk_static.log"),
        note=("C-04：debug / 非白名单签名证书按设计判 FAIL；如需通过发布包校验，设置 "
              "`JM_APK_CERT_SHA256` 或 `--cert-sha256`。预期 FAIL 也如实记录，不掩盖。"),
    ))

    # 5. Android 套件入口（无设备）
    groups.append(CheckGroup(
        name="android_run_all",
        title="Android 套件入口（--skip-device）",
        timeout=1800,
        parse=parse_android_run_all,
        cmd=[py, "tests/android/run_all.py", "--skip-device"],
        workdir=ROOT,
        log_names=("android_run_all.log", "android_run_all.txt"),
        note=("只跑静态 APK 门禁；device-regress / grid-layout / lifecycle 未运行（--skip-device），"
              "按 ENV（未验证）计。"),
    ))

    # 6. python/android/tools host_test 矩阵
    groups.append(CheckGroup(
        name="android_host_tests",
        title="python/android/tools host_test_*.py 统一矩阵",
        timeout=1800,
        parse=parse_android_host_tests,
        cmd=[py, "python/android/tools/run_host_tests.py"],
        workdir=ROOT,
        log_names=("android_host_tests.log", "android_host_tests.txt", "run_host_tests.log"),
        note=("覆盖 python/android/tools 下全部 host_test_*.py（当前 28 个 + 1 个 runner）；"
              "缺 PySide6/原生库的脚本按 SKIP（rc=3）计 ENV。"),
    ))

    # 7. QML 回归
    qml_exe = ROOT / "cpp/shell/qmlui/build/jmcomic_qml.exe"
    groups.append(CheckGroup(
        name="qml_regress",
        title="QML 离线回归（--regress --size 1280x800）",
        timeout=900,
        parse=parse_qml_regress,
        cmd=[str(qml_exe), "--regress", "--size", "1280x800"],
        workdir=ROOT,
        use_qt_env=True,
        log_names=("qml_regress.log", "qml_regress.txt", "regress_latest.log", "regress.log"),
        note=("解析末行 `PASS n / FAIL m / SKIP k`；固定 SKIP 为需要真实会话/外网的用例，"
              "按 ENV（未验证）计。需要 Qt bin 在 PATH（生成器自动探测 QTDIR/QT_BIN 或 C:/Qt）。"),
    ))

    # 8. 多视口矩阵（慢）
    groups.append(CheckGroup(
        name="regress_matrix",
        title="多视口 / 动效开关回归矩阵（9 次 --regress，慢）",
        timeout=9000,
        parse=parse_regress_matrix,
        cmd=["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
             "tools/regress_matrix.ps1"],
        workdir=ROOT,
        use_qt_env=True,
        log_names=("regress_matrix.log", "regress_matrix.txt", "regress_matrix_final.log"),
        note="6 视口 + --no-anim + JM_REDUCED_MOTION=1 + JM_LOW_PERF=1，共 9 次运行；每次用 summary 行判定。",
        slow=True,
    ))
    return groups


# --------------------------------------------------------------------------- 特殊执行器：--host-no-build


def _parse_host_target_summary(text: str) -> tuple[int, int, int] | None:
    patterns = [
        (re.compile(r"PASS\s+(\d+)\s*/\s*FAIL\s+(\d+)\s*/\s*SKIP\s+(\d+)"), True),
        (re.compile(r"PASS\s+(\d+)\s*/\s*FAIL\s+(\d+)"), False),
        (re.compile(r"SUMMARY:\s*PASS\s+(\d+)\s+FAIL\s+(\d+)\s+SKIP\s+(\d+)"), True),
        (re.compile(r"RESULT\s+pass=(\d+)\s+fail=(\d+)"), False),
        (re.compile(r"(\d+)\s+passed,\s+(\d+)\s+failed"), False),
    ]
    last_line = ""
    for line in _norm(text).splitlines():
        if any(p.search(line) for p, _ in patterns):
            last_line = line
    if not last_line:
        return None
    for pat, has_skip in patterns:
        m = pat.search(last_line)
        if m:
            if has_skip:
                return int(m.group(1)), int(m.group(2)), int(m.group(3))
            return int(m.group(1)), int(m.group(2)), 0
    return None


def run_host_no_build(group: CheckGroup, timeout: int, build_dir: Path) -> tuple[int, str]:
    """按 run_host_tests.sh 的目标清单直接执行 build_dir 下已有 exe（不调用 cmake/ninja）。"""
    script = ROOT / "cpp/shell/host_tests/run_host_tests.sh"
    targets: list[tuple[str, list[str]]] = []
    for line in script.read_text(encoding="utf-8", errors="replace").splitlines():
        m = re.match(r"^\s*run_one\s+(\S+)(.*)$", line)
        if m:
            rest = m.group(2).split("#", 1)[0].strip()
            targets.append((m.group(1), shlex.split(rest) if rest else []))
    if not targets:
        return 1, NO_SUMMARY + "\n（无法从 run_host_tests.sh 解析 run_one 目标清单）\n"

    qt_bin, mingw_bin = _detect_tool_dirs()
    qt_prefix = None
    for cand in ([qt_bin.parent] if qt_bin else []) + [
            os.environ.get("QTDIR", ""), os.environ.get("QT_PREFIX", ""),
            r"C:/Qt/6.12.0/mingw_64", "/opt/Qt/6.12.0/gcc_64"]:
        if not cand:
            continue
        p = Path(str(cand).strip().strip('"'))
        if (p / "lib" / "cmake" / "Qt6" / "Qt6Config.cmake").exists():
            qt_prefix = p
            break
    env = _env_with_qt({"JM_REPO_ROOT": ROOT.as_posix()})
    if qt_prefix is not None:
        env["QT_PREFIX"] = qt_prefix.as_posix()
        env["PATH"] = os.pathsep.join(
            [str(qt_prefix / "bin")] + ([str(mingw_bin)] if mingw_bin else [])
        ) + os.pathsep + env.get("PATH", "")
    sr_app = ROOT / "cpp/shell/qmlui/build"
    if "JM_VK_SHADER_DIR" not in env and (sr_app / "generated/vkshaders").is_dir():
        env["JM_VK_SHADER_DIR"] = (sr_app / "generated/vkshaders").as_posix()
    if "JM_SR_MODEL_DIR" not in env and (sr_app / "sr_models").is_dir():
        env["JM_SR_MODEL_DIR"] = (sr_app / "sr_models").as_posix()
    if "JM_ORT_DIR" not in env and (sr_app / "onnxruntime.dll").is_file():
        env["JM_ORT_DIR"] = sr_app.as_posix()
    per_timeout = timeout if timeout != group.timeout else int(
        os.environ.get("HOST_TEST_TIMEOUT", "300") or "300")

    out_parts: list[str] = []
    n_pass = n_fail = n_env = 0
    for name, extra_args in targets:
        exe = build_dir / name
        if not exe.is_file():
            exe = build_dir / (name + ".exe")
        if not exe.is_file():
            n_fail += 1
            out_parts.append(f"== {name} == MISSING ({exe})")
            out_parts.append(f"== {name} == FAIL (MISSING：找不到可执行文件)")
            continue
        try:
            proc = subprocess.run([str(exe)] + extra_args, cwd=str(ROOT), env=env,
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  timeout=per_timeout)
            text = (proc.stdout or b"").decode("utf-8", "replace")
            rc = proc.returncode
        except subprocess.TimeoutExpired as exc:
            raw = exc.stdout or b""
            text = raw.decode("utf-8", "replace") if isinstance(raw, bytes) else str(raw)
            text += f"\n[TIMEOUT] {per_timeout}s 内未结束\n"
            rc = 124
        except OSError as exc:
            text = f"无法启动 {exe}: {exc}\n"
            rc = 127
        text = _norm(text)
        out_parts.append(f"== {name} {' '.join(extra_args)} ==".rstrip())
        out_parts.append(text.rstrip("\n"))
        parsed = _parse_host_target_summary(text)
        detail = (f"PASS={parsed[0]} FAIL={parsed[1]} SKIP={parsed[2]}" if parsed
                  else "无汇总行")
        if rc == 0 and parsed is not None and parsed[1] > 0:
            rc = 1  # 有 FAIL 断言但进程错误地返回 0
        if rc == 0:
            n_pass += 1
            out_parts.append(f"== {name} == PASS ({detail} rc=0)")
        elif rc == 3:
            n_env += 1
            out_parts.append(f"== {name} == ENV ({detail} rc=3)")
        else:
            n_fail += 1
            out_parts.append(f"== {name} == FAIL ({detail} rc={rc})")
    out_parts.append("")
    out_parts.append(f"host tests: PASS {n_pass} / FAIL {n_fail} / SKIP {n_env}")
    if n_fail:
        rc_all = 1
    elif n_env:
        rc_all = 3
    else:
        rc_all = 0
    return rc_all, "\n".join(out_parts) + "\n"


# --------------------------------------------------------------------------- 执行 / 读取日志


@dataclass
class CheckOutcome:
    group: CheckGroup
    command_display: str
    source: str
    exit_code: int | None
    verdict: Verdict
    duration_s: float | None = None
    output: str = ""
    log_path: str = ""


def _run_group(group: CheckGroup, args) -> CheckOutcome:
    timeout = args.timeout if args.timeout else group.timeout
    cmd = list(group.cmd)
    if group.use_qt_env:
        env = _env_with_qt(group.env)
    elif group.env:
        env = os.environ.copy()
        env.update(group.env)
    else:
        env = os.environ.copy()
    command_display = _display_cmd(cmd, group.workdir, group.env if not group.use_qt_env else None)
    if group.name == "host_tests" and group.custom_runner == "host_no_build":
        build_dir = Path(group.env.get("BUILD_DIR", "")) if group.env else None
        if build_dir is None or not str(build_dir):
            build_dir = ROOT / "cpp/shell/host_tests/build-win"
        command_display = (f"（--host-no-build）直接执行 {build_dir.as_posix()} 下已有 exe × N，"
                           "目标清单取自 cpp/shell/host_tests/run_host_tests.sh（不跑 cmake/ninja）")
        t0 = time.monotonic()
        rc, output = run_host_no_build(group, timeout, build_dir)
        elapsed = time.monotonic() - t0
        verdict = group.parse(output, rc)
        verdict.tail = _tail(output) if verdict.status == STATUS_FAIL else []
        return CheckOutcome(group, command_display, "--run (--host-no-build)", rc, verdict,
                            elapsed, output)

    t0 = time.monotonic()
    rc: int | None = None
    output = ""
    try:
        proc = subprocess.run(cmd, cwd=str(group.workdir), env=env,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              timeout=timeout)
        output = _norm((proc.stdout or b"").decode("utf-8", "replace"))
        rc = proc.returncode
    except subprocess.TimeoutExpired as exc:
        raw = exc.stdout or b""
        output = raw.decode("utf-8", "replace") if isinstance(raw, bytes) else str(raw)
        output += f"\n[TIMEOUT] 超过 {timeout}s，进程已终止\n"
        rc = None
    except (FileNotFoundError, OSError) as exc:
        output = f"无法启动命令：{exc}\n"
        rc = None
    elapsed = time.monotonic() - t0
    verdict = group.parse(output, rc)
    if rc is None:
        verdict.status = STATUS_FAIL
        verdict.reason = verdict.reason or f"命令无法启动或超时（{timeout}s）"
        if timeout and "[TIMEOUT]" in output:
            verdict.reason = f"命令超时（{timeout}s），未得到完整汇总"
    if verdict.status == STATUS_FAIL:
        verdict.tail = _tail(output)
    return CheckOutcome(group, command_display, "--run", rc, verdict, elapsed, output)


def _find_log_for(dir_path: Path, group: CheckGroup) -> Path | None:
    names = [f"{group.name}.log", f"{group.name}.txt", f"{group.name}.out"] + list(group.log_names)
    seen = set()
    for name in names:
        if name in seen:
            continue
        seen.add(name)
        cand = dir_path / name
        if cand.is_file():
            return cand
    return None


def _load_from_logs(group: CheckGroup, args) -> CheckOutcome:
    spec: str = args.from_logs
    log_path: Path | None = None
    p = Path(spec)
    if not p.is_absolute() and not p.exists():
        alt = ROOT / spec
        if alt.exists():
            p = alt
    if p.is_dir():
        log_path = _find_log_for(p, group)
    elif "=" in spec:
        for item in spec.split(","):
            item = item.strip()
            if not item or "=" not in item:
                continue
            name, path_text = item.split("=", 1)
            if name.strip() == group.name:
                cand = Path(path_text.strip().strip('"'))
                if not cand.is_absolute():
                    cand = (Path.cwd() / cand)
                    if not cand.is_file():
                        cand = ROOT / path_text.strip().strip('"')
                if cand.is_file():
                    log_path = cand
                break
    elif p.is_file():
        stem = p.stem.lower()
        if stem == group.name or p.name.lower() in [n.lower() for n in group.log_names]:
            log_path = p
    command_display = _display_cmd(group.cmd, group.workdir, group.env if not group.use_qt_env else None)

    if log_path is None:
        verdict = Verdict(STATUS_FAIL, [NO_LOG_SUMMARY], [],
                          f"未找到日志（期望 <dir>/{group.name}.log，或 name=path 映射）")
        return CheckOutcome(group, command_display, f"--from-logs {spec}", None, verdict)

    try:
        output = _norm(log_path.read_text(encoding="utf-8", errors="replace"))
    except OSError as exc:
        verdict = Verdict(STATUS_FAIL, [NO_SUMMARY], [],
                          f"日志读取失败：{exc}")
        return CheckOutcome(group, command_display, f"--from-logs {spec}", None, verdict)
    verdict = group.parse(output, None)
    if verdict.status == STATUS_FAIL:
        verdict.tail = _tail(output)
    return CheckOutcome(group, command_display, f"日志：{log_path.as_posix()}", None, verdict,
                        output=output, log_path=log_path.as_posix())


# --------------------------------------------------------------------------- 报告渲染


def _md_cell(text: str) -> str:
    return (text or "").replace("|", "\\|").replace("\n", "<br>")


def _md_fence(lines: list[str], lang: str = "text") -> str:
    body = "\n".join(lines) if lines else "（无）"
    return f"```{lang}\n{body}\n```"


def render_report(outcomes: list[CheckOutcome], all_groups: list[CheckGroup], args,
                  generated_at: str, exit_code: int) -> str:
    today = dt.date.today().isoformat()
    n_pass = sum(1 for o in outcomes if o.verdict.status == STATUS_PASS)
    n_fail = sum(1 for o in outcomes if o.verdict.status == STATUS_FAIL)
    n_env = sum(1 for o in outcomes if o.verdict.status == STATUS_ENV)
    selected = {o.group.name for o in outcomes}
    omitted = [g.name for g in all_groups if g.name not in selected]
    mode_text = ("`--run`（本次实际执行各检查组命令并捕获输出）" if args.run
                 else f"`--from-logs {args.from_logs}`（解析已有日志，未执行任何测试）")

    lines: list[str] = []
    lines.append(f"# JMComic-qt 测试状态报告（{today}）")
    lines.append("")
    lines.append("> **由工具生成，数字不手写**：本报告由 `tools/gen_test_report.py` 生成，"
                 "每个检查组的数字均来自 runner / 门禁自身的汇总行；"
                 "提取不到汇总行时明确标注 `NO SUMMARY（按失败处理）` 并按 FAIL 统计。")
    lines.append(f"> - 生成时间：{generated_at}")
    lines.append(f"> - 输入方式：{mode_text}")
    lines.append(f"> - 生成器退出码：`{exit_code}`（0 = 全部 PASS；1 = 存在 FAIL；"
                 "3 = 无 FAIL 但存在 ENV，未验证不计通过）")
    lines.append("")
    lines.append("## 判定口径")
    lines.append("")
    lines.append("| 判定 | 含义 |")
    lines.append("|---|---|")
    lines.append("| **PASS** | 进程退出码成功，且汇总行 `FAIL=0`、`SKIP=0`、`PASS>0` |")
    lines.append("| **FAIL** | 退出码失败、汇总行 `FAIL>0`，或**提取不到汇总行（NO SUMMARY，按失败处理）** |")
    lines.append("| **ENV** | 环境不足 / 汇总行 `SKIP>0` / 显式跳过（如 `--skip-qml`、`--skip-device`）——**未验证，不计入通过** |")
    lines.append("")
    lines.append("## 总览")
    lines.append("")
    lines.append("| 判定 | 数量 |")
    lines.append("|---|---:|")
    lines.append(f"| PASS | {n_pass} |")
    lines.append(f"| FAIL | {n_fail} |")
    lines.append(f"| ENV（未验证） | {n_env} |")
    lines.append(f"| 合计 | {len(outcomes)} |")
    lines.append("")
    if omitted:
        lines.append(f"> **本次为部分生成**：仅包含 {len(outcomes)}/{len(all_groups)} 个检查组，"
                     f"未包含：{'、'.join('`' + n + '`' for n in omitted)}。"
                     "整合完成后请用下面的全量命令重跑本报告。")
        lines.append("")
    lines.append("推荐重跑命令（仓库根目录）：")
    lines.append("")
    lines.append("```bash")
    default_out = f"docs/test_status_{today}.md"
    lines.append(f"python tools/gen_test_report.py --run --out {default_out}")
    lines.append("# 或从已保存的日志快速重放（日志按 <name>.log 命名，见 --list）：")
    lines.append(f"python tools/gen_test_report.py --from-logs build_logs --out {default_out}")
    lines.append("```")
    lines.append("")

    lines.append("## 检查组结果")
    lines.append("")
    lines.append("| 检查组 | 说明 | 判定 | 退出码 | 提取到的汇总行 |")
    lines.append("|---|---|---|---|---|")
    for o in outcomes:
        first = o.verdict.summary_lines[0] if o.verdict.summary_lines else NO_SUMMARY
        if len(o.verdict.summary_lines) > 1:
            first += f"（共 {len(o.verdict.summary_lines)} 行，见明细）"
        rc_text = "-" if o.exit_code is None else str(o.exit_code)
        lines.append(f"| `{o.group.name}` | {_md_cell(o.group.title)} | "
                     f"**{o.verdict.status}** | `{rc_text}` | `{_md_cell(first)}` |")
    lines.append("")

    lines.append("## 明细")
    lines.append("")
    for o in outcomes:
        v = o.verdict
        lines.append(f"### `{o.group.name}` — {v.status}")
        lines.append("")
        lines.append("| 项 | 值 |")
        lines.append("|---|---|")
        lines.append(f"| 名称 | {o.group.title} |")
        lines.append(f"| 命令 | `{_md_cell(o.command_display)}` |")
        try:
            wd = o.group.workdir.relative_to(ROOT).as_posix()
        except ValueError:
            wd = str(o.group.workdir)
        lines.append(f"| 工作目录 | `{wd or '.'}` |")
        lines.append(f"| 退出码 | `{'-' if o.exit_code is None else o.exit_code}` |")
        lines.append(f"| 判定 | **{v.status}** — {v.reason} |")
        lines.append(f"| 来源 | {o.source} |")
        if o.duration_s is not None:
            lines.append(f"| 耗时 | {o.duration_s:.1f}s |")
        else:
            lines.append("| 耗时 | -（未执行，仅解析日志） |")
        if o.group.note:
            lines.append(f"| 备注 | {o.group.note} |")
        lines.append("")
        lines.append("提取到的汇总行：")
        lines.append("")
        lines.append(_md_fence(v.summary_lines or [NO_SUMMARY]))
        lines.append("")
        if v.detail_lines:
            shown = v.detail_lines[:40]
            extra = len(v.detail_lines) - len(shown)
            if extra > 0:
                shown = shown + [f"...（共 {len(v.detail_lines)} 行，仅列前 40 行）"]
            lines.append(f"其他提取行（{len(v.detail_lines)} 行）：")
            lines.append("")
            lines.append(_md_fence(shown))
            lines.append("")
        if v.status == STATUS_FAIL and v.tail:
            lines.append("输出尾部（最后 15 行，供失败定位）：")
            lines.append("")
            lines.append(_md_fence(v.tail))
            lines.append("")
    lines.append("---")
    lines.append("")
    lines.append("说明：本报告由 `tools/gen_test_report.py` 生成；"
                 "旧的手写报告（如 `docs/api_parity_test_report_2026-12-14.md`、"
                 "`docs/cpp_ui_qml_migration.md`、`docs/desktop_test_report_2026-12-11.md`、"
                 "`docs/test_coverage_gap_2026-12-11.md`）已标注为历史快照，不再作为当前状态依据。")
    lines.append("")
    return "\n".join(lines)


# --------------------------------------------------------------------------- CLI


def _select_groups(groups: list[CheckGroup], args, parser) -> list[CheckGroup]:
    names = [g.name for g in groups]
    chosen = list(groups)
    if args.skip_slow:
        chosen = [g for g in chosen if not g.slow]
    if args.only:
        wanted = [x.strip() for x in args.only.split(",") if x.strip()]
        if not wanted:
            parser.error("--only 不能为空")
        unknown = [x for x in wanted if x not in names]
        if unknown:
            parser.error("--only 含未知检查组：%s（可选：%s）" % (", ".join(unknown), ", ".join(names)))
        chosen = [g for g in chosen if g.name in wanted]
    elif args.from_logs:
        # --from-logs 未显式给 --only 时，目录模式只选查到日志的组；映射模式只选
        # 映射里点名且文件存在的组（点名但文件缺失仍会选中并按 NO LOG 判 FAIL）。
        spec = args.from_logs
        p = Path(spec)
        if not p.is_absolute() and not p.exists():
            alt = ROOT / spec
            if alt.exists():
                p = alt
        available: list[str] = []
        if p.is_dir():
            available = [g.name for g in chosen if _find_log_for(p, g) is not None]
        elif "=" in spec:
            mapped = {item.split("=", 1)[0].strip()
                      for item in spec.split(",") if "=" in item}
            available = [g.name for g in chosen if g.name in mapped]
        if available:
            chosen = [g for g in chosen if g.name in available]
    if not chosen:
        parser.error("没有选中任何检查组")
    return chosen


def main(argv=None) -> int:
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
        sys.stderr.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError):
        pass

    ap = argparse.ArgumentParser(
        description="把本地门禁 runner 的汇总行采集进 markdown 测试状态报告（F-01）",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="判定：PASS / FAIL / ENV（SKIP/显式跳过=未验证，不计通过）；"
               "提取不到汇总行标 NO SUMMARY（按失败处理）。\n"
               "生成器退出码：0=全部 PASS；1=存在 FAIL；3=无 FAIL 但存在 ENV。\n"
               "示例：\n"
               "  python tools/gen_test_report.py --run\n"
               "  python tools/gen_test_report.py --run --only security_scan,qml_regress\n"
               "  python tools/gen_test_report.py --run --only host_tests --host-no-build\n"
               "  python tools/gen_test_report.py --from-logs build_logs\n"
               "  python tools/gen_test_report.py --from-logs security_scan=logs/sec.log,qml_regress=build_logs/regress_latest.log\n")
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument("--run", action="store_true",
                      help="实际执行各检查组命令，捕获输出并解析汇总行")
    mode.add_argument("--from-logs", metavar="DIR|name=path,...",
                      help="从已有日志解析（目录按 <name>.log 查找，或 name=path 映射）；不执行测试；"
                           "未给 --only 时只选查到/映射到的检查组")
    ap.add_argument("--out", metavar="PATH",
                    help="报告输出路径（相对路径按仓库根解析；默认 docs/test_status_<今天>.md）")
    ap.add_argument("--only", metavar="name,name",
                    help="只跑/只解析指定检查组（逗号分隔）；--list 可看名字")
    ap.add_argument("--timeout", type=int, default=None,
                    help="覆盖所有检查组的超时秒数（默认各组自带超时）")
    ap.add_argument("--save-logs", metavar="DIR",
                    help="仅 --run：把各组完整输出按 <name>.log 写入该目录，便于之后 --from-logs")
    ap.add_argument("--list", action="store_true", help="列出全部检查组、命令、超时与日志名后退出")
    ap.add_argument("--skip-slow", action="store_true",
                    help="跳过慢门禁（目前为 regress_matrix）")
    ap.add_argument("--host-no-build", action="store_true",
                    help="host_tests 不调用 cmake/ninja，直接按目标清单执行已有 build-win exe")
    ap.add_argument("--host-build-dir", metavar="PATH",
                    help="host_tests 使用的 BUILD_DIR（默认复用已有 cpp/shell/host_tests/build-win）")
    ap.add_argument("--api-with-qml", action="store_true",
                    help="api_parity 不传 --skip-qml，完整运行 QML api-parity-ui 套件")
    ap.add_argument("--api-build", action="store_true",
                    help="api_parity 不传 --no-build（允许重编 host_test_api_parity）")
    args = ap.parse_args(argv)

    if args.timeout is not None and args.timeout <= 0:
        ap.error("--timeout 必须为正整数秒")
    if args.save_logs and not args.run:
        ap.error("--save-logs 只能与 --run 一起使用")

    if not args.list and not args.run and not args.from_logs:
        args.from_logs = "build_logs"
        print("[info] 未指定 --run / --from-logs，默认 --from-logs build_logs", file=sys.stderr)

    groups = _build_groups(args)
    if args.list:
        for g in groups:
            print(f"{g.name:20s} timeout={g.timeout:5d}s slow={'yes' if g.slow else 'no ':3s} "
                  f"log={'/'.join(g.log_names)}")
            print(f"    {g.title}")
            if g.name == "host_tests" and args.host_no_build:
                print("    命令：(host_no_build) 直接执行已有 build-win exe（目标清单取自 run_host_tests.sh）")
            else:
                print("    命令：" + _display_cmd(g.cmd, g.workdir, g.env if not g.use_qt_env else None))
            if g.note:
                print("    备注：" + g.note)
        return EXIT_PASS

    selected = _select_groups(groups, args, ap)
    outcomes: list[CheckOutcome] = []
    for g in selected:
        print(f"[run] {g.name}: {g.title}" if args.run else f"[logs] {g.name}: {g.title}",
              flush=True)
        o = _run_group(g, args) if args.run else _load_from_logs(g, args)
        outcomes.append(o)
        print(f"      -> {o.verdict.status} ({o.verdict.reason})", flush=True)

    if args.run and args.save_logs:
        save_dir = Path(args.save_logs)
        if not save_dir.is_absolute():
            save_dir = (ROOT / save_dir).resolve()
        save_dir.mkdir(parents=True, exist_ok=True)
        for o in outcomes:
            target = save_dir / f"{o.group.name}.log"
            target.write_text(_norm(o.output), encoding="utf-8")
            print(f"[saved] {target}")

    n_fail = sum(1 for o in outcomes if o.verdict.status == STATUS_FAIL)
    n_env = sum(1 for o in outcomes if o.verdict.status == STATUS_ENV)
    exit_code = EXIT_FAIL if n_fail else (EXIT_ENV if n_env else EXIT_PASS)

    out_path = Path(args.out) if args.out else (ROOT / "docs" / f"test_status_{dt.date.today().isoformat()}.md")
    if not out_path.is_absolute():
        out_path = (ROOT / out_path).resolve()
    out_path.parent.mkdir(parents=True, exist_ok=True)
    generated_at = dt.datetime.now().strftime("%Y-%m-%d %H:%M:%S")
    report = render_report(outcomes, groups, args, generated_at, exit_code)
    out_path.write_text(report, encoding="utf-8")

    print("\n== 汇总 ==")
    for o in outcomes:
        first = o.verdict.summary_lines[0] if o.verdict.summary_lines else NO_SUMMARY
        print(f"  {o.verdict.status:4s}  {o.group.name:20s} {first}")
    print(f"PASS {sum(1 for o in outcomes if o.verdict.status == STATUS_PASS)} / "
          f"FAIL {n_fail} / ENV {n_env}")
    print(f"report: {out_path}")
    print(f"exit: {exit_code}")
    return exit_code


if __name__ == "__main__":
    sys.exit(main())
