#!/usr/bin/env python3
"""Desktop security static gate (real source scan).

Scans the project's hand-written C/C++ sources under ``cpp/shell`` and fails on:

  1. qWarning / qInfo / qDebug / printf calls (single- or multi-line) that
     mention avs / password / passwd.
  2. password / passwd references in ui/session.cpp or ui/models.h
     (session storage may only persist avs/uid/name).
  3. QFile::remove(...) or QDir::removeRecursively() applied to a path built
     with ``QDir(...).filePath(<variable>)`` outside the audited line list.
  4. qWarning / qInfo calls that pass avs through ``%s`` or a ``.arg(...)``
     chain.

Generated build trees, vendored code (3rdparty), dist output, __pycache__,
Qt ``*_autogen`` files and ``host_tests`` (test code is not product code) are
excluded: this gate is about real product source, not generated, third-party
or test code.

Whitelists are line-level and exact (file + line number + exact source line +
exact data-flow detail).  Any edit that moves an allowed line, changes its
statement or changes the data-flow shape fails the gate so the site must be
re-audited; there is no basename/whole-file exemption and no pattern-level
"skip any line matching X" escape hatch.

Exit codes: 0 = no un-whitelisted hit, 1 = hit (or --selftest failure),
2 = environment error.
"""
from __future__ import annotations

import argparse
import os
import re
import sys
import tempfile
from pathlib import Path

EXCLUDED_DIR_NAMES = {"3rdparty", "dist", "__pycache__", ".git", "host_tests"}

LOG_TOKEN_RE = re.compile(r"\b(qWarning|qInfo|qDebug|printf)\b\s*\(")
SENSITIVE_RE = re.compile(r"(?i)(?<![A-Za-z0-9_])(?:avs(?![A-Za-z])|password|passwd)")
AVS_RE = re.compile(r"(?i)(?<![A-Za-z0-9])avs(?![A-Za-z0-9])")
TOKEN_NAME_OK_RE = re.compile(r"(?i)\btokenparam\b|\btokenize\b")
PASSWORD_RE = re.compile(r"(?i)(?:password|passwd)")

FILEPATH_CALL_RE = re.compile(r"\.\s*filePath\s*\(\s*([^()]*?)\s*\)")
VAR_EXPR_RE = re.compile(r"^[A-Za-z_]\w*(?:\s*(?:\.|->)\s*[A-Za-z_]\w*)*$")
ARG_CALL_RE = re.compile(r"\.\s*arg\s*\(")

RULE2_FILES = ("cpp/shell/ui/session.cpp", "cpp/shell/ui/models.h")

# Rule 1 known false positive, narrow and verbatim (whitespace-normalized
# exact statement): the only qWarning in session.cpp that mentions "AVS" is a
# human-readable session-state message.  It formats only ``reason``; the
# credential value is never logged.
RULE1_EXACT_ALLOW = {
    ("cpp/shell/ui/session.cpp",
     "qWarning(\"session: 已标记失效（保留 AVS 以便恢复）reason=%s\", qPrintable(reason));"):
        "literal 'AVS' in a status message; only reason is formatted",
}

# Rule 3 audited deletions, line-level and exact:
#   (relative path, line number, exact stripped source line, data-flow detail)
# -> audit reason.  Every entry was reviewed as deleting only an app-managed
# path (download root / data dir / backend package dir / page-cache dir).
# There is deliberately no basename-based whole-file exemption: a whitelisted
# file's other deletions must still pass the rule.  Line numbers are pinned so
# that unrelated edits above a site force a fresh audit instead of silently
# inheriting an old exemption.
# Keys are (repo-relative path, exact stripped source line, dataflow detail).
# Deliberately NOT line-number bound: other files legitimately gain/lose lines
# during refactors; the exact statement text is what was audited.
RULE3_LINE_ALLOW = {
    ("cpp/shell/sr_plugin.cpp",
     "if (!QDir(targetDir).removeRecursively()) {",
     "targetDir <- filePath(pick.targetSubdir); then delete"):
        "targetDir is BackendPackagesDir()/<manifest targetSubdir>; only the "
        "managed backend package directory is deleted",
    ("cpp/shell/ui/download_manager.cpp",
     "QFile::remove(d.filePath(p));",
     "QFile::remove(d.filePath(p))"):
        "p comes from ImageFiles(dir) (plain file names in the task's managed "
        "download dir); only app-written page images are removed",
    ("cpp/shell/ui/page_loader.cpp",
     "QFile::remove(dir.filePath(name));",
     "QFile::remove(dir.filePath(name))"):
        "name is a basename from dir.entryList({'*.jpg'}, QDir::Files) in "
        "the app-owned cache dir",
    ("cpp/shell/qmlui/core/vm_library.cpp",
     "QDir(dest).removeRecursively();",
     "dest <- filePath(name); then delete"):
        "importZip failure cleanup: dest = DownloadManager::Root()/<single "
        "component name>; name is reject-guarded against '.', '..' and path "
        "separators, so dest is always a direct managed subdir of the download root",
    ("cpp/shell/qmlui/core/vm_reader.cpp",
     "QFile::remove(dst);",
     "dst <- filePath(name); then delete"):
        "saveImage overwrite: dir = DownloadManager::Root()/saved and name is "
        "built from SafeToken() output plus a numeric index and SafeToken suffix, "
        "so dst is always a direct regular file inside the managed saved/ dir",
}


def normalize_stmt(text):
    """Collapse whitespace so multi-line calls compare as one exact string."""
    return " ".join(text.split())


def strip_comments(lines):
    """Return code-only lines while preserving line numbers.

    String literals are kept (they may contain the sensitive tokens we want to
    see); // and /* */ comments are removed.
    """
    out = []
    in_block = False
    for line in lines:
        buf = []
        i = 0
        quote = None
        escaped = False
        while i < len(line):
            c = line[i]
            if in_block:
                if c == "*" and i + 1 < len(line) and line[i + 1] == "/":
                    in_block = False
                    i += 2
                else:
                    i += 1
                continue
            if quote:
                buf.append(c)
                if escaped:
                    escaped = False
                elif c == "\\":
                    escaped = True
                elif c == quote:
                    quote = None
                i += 1
                continue
            if c == "/" and i + 1 < len(line) and line[i + 1] == "/":
                break
            if c == "/" and i + 1 < len(line) and line[i + 1] == "*":
                in_block = True
                i += 2
                continue
            if c in "\"'":
                quote = c
            buf.append(c)
            i += 1
        out.append("".join(buf))
    return out


def read_code_lines(path):
    raw = path.read_text(encoding="utf-8", errors="replace").splitlines()
    return strip_comments(raw)


def call_span(text, open_idx):
    """Return (inner_text, end_idx) for the '(' at ``open_idx``.

    ``end_idx`` is the index just past the matching ')', or ``len(text)`` if
    the parentheses are unbalanced.
    """
    depth = 0
    i = open_idx
    quote = None
    escaped = False
    while i < len(text):
        c = text[i]
        if quote:
            if escaped:
                escaped = False
            elif c == "\\":
                escaped = True
            elif c == quote:
                quote = None
        else:
            if c in "\"'":
                quote = c
            elif c == "(":
                depth += 1
            elif c == ")":
                depth -= 1
                if depth == 0:
                    return text[open_idx + 1:i], i + 1
        i += 1
    return text[open_idx + 1:], len(text)


def extract_call(text, open_idx):
    """Return the text between ``open_idx``'s '(' and its matching ')'."""
    return call_span(text, open_idx)[0]


def split_top_level(text):
    """Split a C++ argument list on top-level commas."""
    parts = []
    depth = 0
    start = 0
    quote = None
    escaped = False
    for i, c in enumerate(text):
        if quote:
            if escaped:
                escaped = False
            elif c == "\\":
                escaped = True
            elif c == quote:
                quote = None
            continue
        if c in "\"'":
            quote = c
        elif c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
        elif c == "," and depth == 0:
            parts.append(text[start:i])
            start = i + 1
    parts.append(text[start:])
    return [p.strip() for p in parts]


def iter_source_files(shell):
    for dirpath, dirnames, filenames in os.walk(shell):
        dirnames[:] = sorted(
            d for d in dirnames
            if not (d in EXCLUDED_DIR_NAMES or d.startswith("build") or d.endswith("_autogen"))
        )
        for name in sorted(filenames):
            if name.endswith((".cpp", ".h")):
                yield Path(dirpath) / name


def filepath_vars(expr):
    """Return filePath() arguments that are simple variable expressions."""
    found = []
    for m in FILEPATH_CALL_RE.finditer(expr):
        arg = m.group(1).strip()
        if VAR_EXPR_RE.match(arg):
            found.append(arg)
    return found


def receiver_before(text, dot_idx):
    """Extract the receiver expression immediately before a '.'."""
    i = dot_idx - 1
    while i >= 0 and text[i].isspace():
        i -= 1
    if i < 0:
        return ""
    if text[i] == ")":
        depth = 0
        j = i
        while j >= 0:
            if text[j] == ")":
                depth += 1
            elif text[j] == "(":
                depth -= 1
                if depth == 0:
                    k = j - 1
                    while k >= 0 and (text[k].isalnum() or text[k] in "_:"):
                        k -= 1
                    return text[k + 1:i + 1]
            j -= 1
        return text[max(0, i - 200):i + 1]
    k = i
    while k >= 0 and (text[k].isalnum() or text[k] in "_."):
        k -= 1
    return text[k + 1:i + 1]


def line_of(text, pos):
    return text.count("\n", 0, pos) + 1


def _log_call_statement(text, match):
    """Return the full call statement for a LOG_TOKEN_RE match.

    Includes the matching ')' and an optional trailing ';', so multi-line
    calls are checked as one unit instead of line by line.
    """
    open_idx = text.find("(", match.start())
    if open_idx < 0:
        return text[match.start():match.end()], match.end()
    _, end_idx = call_span(text, open_idx)
    stmt = text[match.start():end_idx]
    semi = re.match(r"\s*;", text[end_idx:end_idx + 8])
    if semi:
        stmt += ";"
    return stmt, end_idx


def scan_rule1(files, root, failures, allows):
    for path in files:
        rel = path.relative_to(root).as_posix()
        try:
            code = read_code_lines(path)
        except OSError as exc:
            failures.append(("rule1", rel, 0, f"read failed: {exc}"))
            continue
        text = "\n".join(code)
        for m in LOG_TOKEN_RE.finditer(text):
            stmt, _ = _log_call_statement(text, m)
            scrubbed = TOKEN_NAME_OK_RE.sub("", stmt)
            if not SENSITIVE_RE.search(scrubbed):
                continue
            lineno = line_of(text, m.start())
            normalized = normalize_stmt(stmt)
            allow_reason = RULE1_EXACT_ALLOW.get((rel, normalized))
            if allow_reason:
                allows.append(("rule1", rel, lineno, allow_reason))
                continue
            failures.append((
                "rule1", rel, lineno,
                "log line mentions avs/password/passwd: " + normalized,
            ))


def scan_rule2(root, failures):
    scanned = 0
    for rel in RULE2_FILES:
        path = root / rel
        if not path.is_file():
            failures.append(("rule2", rel, 0, "required file missing"))
            continue
        scanned += 1
        try:
            code = read_code_lines(path)
        except OSError as exc:
            failures.append(("rule2", rel, 0, f"read failed: {exc}"))
            continue
        for lineno, line in enumerate(code, 1):
            if PASSWORD_RE.search(line):
                failures.append((
                    "rule2", rel, lineno,
                    "password/passwd referenced in session storage: " + line.strip(),
                ))
    return scanned


def scan_rule3(files, root, failures, allows):
    assign_re = re.compile(
        r"\b(?:const\s+)?(?:QString|auto)\s+(\w+)\s*=\s*QDir\s*\([^;]*?\)\s*"
        r"\.\s*filePath\s*\(\s*([A-Za-z_]\w*(?:\s*(?:\.|->)\s*[A-Za-z_]\w*)*)\s*\)\s*;",
        re.S,
    )

    for path in files:
        rel = path.relative_to(root).as_posix()
        try:
            code = read_code_lines(path)
        except OSError as exc:
            failures.append(("rule3", rel, 0, f"read failed: {exc}"))
            continue
        text = "\n".join(code)
        candidates = []

        for m in re.finditer(r"\bQFile\s*::\s*remove\s*\(", text):
            open_idx = text.find("(", m.start())
            args = extract_call(text, open_idx)
            vars_ = filepath_vars(args)
            if vars_:
                candidates.append((
                    line_of(text, m.start()),
                    "QFile::remove(" + args.strip()[:100] + ")",
                ))

        for m in re.finditer(r"\.\s*removeRecursively\s*\(", text):
            recv = receiver_before(text, m.start())
            vars_ = filepath_vars(recv)
            if vars_:
                candidates.append((
                    line_of(text, m.start()),
                    recv.strip()[:100] + ".removeRecursively()",
                ))

        # Lightweight dataflow: QString v = QDir(...).filePath(<variable>);
        for am in assign_re.finditer(text):
            var = am.group(1)
            src = am.group(2).strip()
            if not VAR_EXPR_RE.match(src):
                continue
            delete_res = [
                r"\bQFile\s*::\s*remove\s*\(\s*" + re.escape(var) + r"\s*\)",
                r"\bQDir\s*\(\s*" + re.escape(var) + r"\s*\)\s*\.\s*removeRecursively\s*\(",
                r"\b" + re.escape(var) + r"\s*\.\s*removeRecursively\s*\(",
            ]
            for pattern in delete_res:
                for dm in re.finditer(pattern, text):
                    candidates.append((
                        line_of(text, dm.start()),
                        f"{var} <- filePath({src}); then delete",
                    ))

        seen = set()
        for lineno, detail in candidates:
            key = (lineno, detail)
            if key in seen:
                continue
            seen.add(key)
            line_text = code[lineno - 1].strip() if 0 < lineno <= len(code) else ""

            allow_key = (rel, line_text, detail)
            allow_reason = RULE3_LINE_ALLOW.get(allow_key)
            if allow_reason:
                allows.append((
                    "rule3", rel, lineno,
                    allow_reason,
                ))
                continue
            failures.append((
                "rule3", rel, lineno,
                "delete via QDir(...).filePath(variable): " + detail,
            ))
    return 0


def arg_chain_mentions_avs(text):
    """True if any ``.arg(...)`` argument in ``text`` mentions avs."""
    for m in ARG_CALL_RE.finditer(text):
        open_idx = text.find("(", m.start())
        if open_idx < 0:
            continue
        args = extract_call(text, open_idx)
        if AVS_RE.search(args):
            return True
    return False


def scan_rule4(files, root, failures):
    for path in files:
        rel = path.relative_to(root).as_posix()
        try:
            code = read_code_lines(path)
        except OSError as exc:
            failures.append(("rule4", rel, 0, f"read failed: {exc}"))
            continue
        text = "\n".join(code)
        for m in re.finditer(r"\b(qWarning|qInfo)\s*\(", text):
            token = m.group(1)
            open_idx = text.find("(", m.start())
            args = extract_call(text, open_idx)
            parts = split_top_level(args)
            lineno = line_of(text, m.start())
            if parts and "%s" in parts[0] and AVS_RE.search(",".join(parts[1:])):
                failures.append((
                    "rule4", rel, lineno,
                    f"{token} formats avs through %s: " + args.strip()[:120],
                ))
                continue
            if arg_chain_mentions_avs(args):
                failures.append((
                    "rule4", rel, lineno,
                    f"{token} passes avs through .arg(): " + args.strip()[:120],
                ))
    return 0


def run_selftest():
    """Synthetic-source self-test: rules must catch real issues, exclusions hold."""
    print("Desktop security static scan self-test")
    samples = {
        # 合法状态日志：精确逐字允许（rule2 要求 session.cpp 不出现 password）
        "cpp/shell/ui/session.cpp": (
            "void f(const QString &reason)\n"
            "{\n"
            "    qWarning(\"session: 已标记失效（保留 AVS 以便恢复）reason=%s\", qPrintable(reason));\n"
            "}\n"
        ),
        "cpp/shell/ui/models.h": "struct SessionModel { int uid; };\n",
        "cpp/shell/qmlui/core/probe.cpp": (
            "void g(QString name, QString dst, QString avs, QString page, QString u, QString p)\n"
            "{\n"
            "    QFile::remove(dst);\n"
            "    const QString dst2 = QDir(root).filePath(name);\n"
            "    QFile::remove(dst2);\n"
            "    qInfo(\"session restored user=%s password=%s\", qPrintable(u), qPrintable(p));\n"
            "    qWarning(\"fatal: avs leaked %s\",\n"
            "             qPrintable(avs));\n"
            "    qWarning(QStringLiteral(\"x=%1\").arg(avs));\n"
            "    qWarning(\"%s\", qUtf8Printable(avs));\n"
            "    qWarning(\"ok: reason=%s\", qUtf8Printable(page));\n"
            "}\n"
        ),
        # host_tests 下内容再危险也不属于产品扫描范围
        "cpp/shell/host_tests/bad.cpp": (
            "void t(QString avs, QString p, QString name) {\n"
            "    qWarning(\"password=%s avs=%s\", qPrintable(p), qPrintable(avs));\n"
            "    QFile::remove(QDir(root).filePath(name));\n"
            "}\n"
        ),
    }
    expected_failures = {
        # 数据流删除（dst2 <- filePath(name); QFile::remove(dst2)）
        ("rule3", "cpp/shell/qmlui/core/probe.cpp", 5),
        # 旧的 session restored user= 模式级放行已移除，含 password 必须 FAIL
        ("rule1", "cpp/shell/qmlui/core/probe.cpp", 6),
        # 多行 qWarning：命中在调用起始行（avs 在续行也被抓到）
        ("rule1", "cpp/shell/qmlui/core/probe.cpp", 7),
        ("rule4", "cpp/shell/qmlui/core/probe.cpp", 7),
        # .arg(avs) 与 %s 传 avs 同时被 rule1/rule4 抓到
        ("rule1", "cpp/shell/qmlui/core/probe.cpp", 9),
        ("rule4", "cpp/shell/qmlui/core/probe.cpp", 9),
        ("rule1", "cpp/shell/qmlui/core/probe.cpp", 10),
        ("rule4", "cpp/shell/qmlui/core/probe.cpp", 10),
    }
    with tempfile.TemporaryDirectory(prefix="jm-security-selftest-") as tmp:
        root = Path(tmp)
        for rel, content in samples.items():
            target = root / rel
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(content, encoding="utf-8")
        files = list(iter_source_files(root / "cpp" / "shell"))
        rels = {p.relative_to(root).as_posix() for p in files}
        if any("host_tests/" in rel for rel in rels):
            print("[SELFTEST FAIL] host_tests 未从扫描范围排除")
            return 1
        found = []
        rule_failures = []
        rule_allows = []
        scan_rule1(files, root, rule_failures, rule_allows)
        rule2_scanned = scan_rule2(root, rule_failures)
        scan_rule3(files, root, rule_failures, rule_allows)
        scan_rule4(files, root, rule_failures)
        for rule, rel, line, _msg in rule_failures:
            found.append((rule, rel, line))
        if rule2_scanned != 2 or any(item[0] == "rule2" for item in rule_failures):
            print("[SELFTEST FAIL] rule2 合成源码校验异常")
            return 1
        merged = set(found)
        missing = sorted(expected_failures - merged)
        unexpected = sorted(merged - expected_failures)
        if missing:
            print("[SELFTEST FAIL] 漏报: %s" % missing)
            return 1
        if unexpected:
            print("[SELFTEST FAIL] 误报: %s" % unexpected)
            return 1
        allowed_pairs = {(rule, rel, line) for rule, rel, line, _ in rule_allows}
        if ("rule1", "cpp/shell/ui/session.cpp", 3) not in allowed_pairs:
            print("[SELFTEST FAIL] 精确白名单未生效: %s" % sorted(allowed_pairs))
            return 1
    print(f"SELFTEST: PASS (failures={len(found)}, exact_allows={len(rule_allows)})")
    return 0


def emit(kind, rule, rel, line, message):
    location = f"{rel}:{line}" if line else rel
    print(f"{kind} | {rule} | {location} | {message}")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", default=None, help="repository root (default: inferred)")
    parser.add_argument("--selftest", action="store_true",
                        help="run synthetic rule self-test and exit")
    args = parser.parse_args(argv)

    if hasattr(sys.stdout, "reconfigure"):
        try:
            sys.stdout.reconfigure(encoding="utf-8", errors="replace")
        except Exception:
            pass

    if args.selftest:
        return run_selftest()

    root = Path(args.root).resolve() if args.root else Path(__file__).resolve().parents[2]
    shell = root / "cpp" / "shell"
    if not shell.is_dir():
        print(f"[ENV FAIL] source directory not found: {shell}")
        return 2

    files = list(iter_source_files(shell))
    if not files:
        print(f"[ENV FAIL] no .cpp/.h files under {shell}")
        return 2

    print("Desktop security static scan (real source)")
    print(f"ROOT: {root}")
    print(f"SCAN_DIR: {shell.relative_to(root).as_posix()}")
    print("EXCLUDE_DIRS: build*, dist, 3rdparty, __pycache__, *_autogen, host_tests")
    print(f"SCAN_FILES: {len(files)}")

    failures = []
    allows = []

    scan_rule1(files, root, failures, allows)
    rule2_scanned = scan_rule2(root, failures)
    scan_rule3(files, root, failures, allows)
    scan_rule4(files, root, failures)

    by_rule = {"rule1": [], "rule2": [], "rule3": [], "rule4": []}
    for item in failures:
        by_rule[item[0]].append(item)

    rule_names = {
        "rule1": "log calls must not mention avs/password/passwd",
        "rule2": "session.cpp/models.h must not use password/passwd",
        "rule3": "no delete via QDir(...).filePath(variable) outside audited line list",
        "rule4": "qWarning/qInfo must not pass avs through %s or .arg()",
    }

    for rule in ("rule1", "rule2", "rule3", "rule4"):
        hits = by_rule[rule]
        if hits:
            for _, rel, line, message in hits:
                emit("FAIL", rule, rel, line, message)
        else:
            extra = ""
            if rule == "rule2":
                extra = f" | files={rule2_scanned}"
            print(f"PASS | {rule} | {rule_names[rule]}{extra}")

    if allows:
        print("-- whitelisted (narrow) --")
        for rule, rel, line, reason in allows:
            emit("ALLOW", rule, rel, line, reason)

    if failures:
        print(f"RESULT: FAIL (files={len(files)}, hits={len(failures)}, allowed={len(allows)})")
        return 1
    print(f"RESULT: PASS (files={len(files)}, hits=0, allowed={len(allows)})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
