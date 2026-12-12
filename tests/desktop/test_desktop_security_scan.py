#!/usr/bin/env python3
"""Desktop security static gate (real source scan).

Scans the project's hand-written C/C++ sources under ``cpp/shell`` and fails on:

  1. qWarning / qInfo / qDebug / printf lines that also mention
     avs / password / passwd.
  2. password / passwd references in ui/session.cpp or ui/models.h
     (session storage may only persist avs/uid/name).
  3. QFile::remove(...) or QDir::removeRecursively() applied to a path built
     with ``QDir(...).filePath(<variable>)`` outside the audited file list.
  4. qWarning / qInfo calls whose printf format contains ``%s`` and whose
     argument list mentions avs.

Generated build trees, vendored code (3rdparty), dist output, __pycache__ and
Qt ``*_autogen`` files are excluded: this gate is about real project source,
not generated or third-party code.

Exit codes: 0 = no un-whitelisted hit, 1 = hit, 2 = environment error.
"""
from __future__ import annotations

import argparse
import os
import re
import sys
from pathlib import Path

EXCLUDED_DIR_NAMES = {"3rdparty", "dist", "__pycache__", ".git"}

LOG_TOKEN_RE = re.compile(r"\b(qWarning|qInfo|qDebug|printf)\b\s*\(")
SENSITIVE_RE = re.compile(r"(?i)(?<![A-Za-z0-9_])(?:avs(?![A-Za-z])|password|passwd)")
AVS_RE = re.compile(r"(?i)(?<![A-Za-z0-9])avs(?![A-Za-z0-9])")
TOKEN_NAME_OK_RE = re.compile(r"(?i)\btokenparam\b|\btokenize\b")
SESSION_RESTORED_RE = re.compile(r"session restored user=")
PASSWORD_RE = re.compile(r"(?i)(?:password|passwd)")

FILEPATH_CALL_RE = re.compile(r"\.\s*filePath\s*\(\s*([^()]*?)\s*\)")
VAR_EXPR_RE = re.compile(r"^[A-Za-z_]\w*(?:\s*(?:\.|->)\s*[A-Za-z_]\w*)*$")

RULE2_FILES = ("cpp/shell/ui/session.cpp", "cpp/shell/ui/models.h")

# Rule 1 known false positive, narrow and verbatim: the only qWarning in
# session.cpp that mentions "AVS" is a human-readable session-state message.
# It formats only ``reason``; the credential value is never logged.
RULE1_EXACT_ALLOW = {
    ("cpp/shell/ui/session.cpp",
     'qWarning("session: 已标记失效（保留 AVS 以便恢复）reason=%s", qPrintable(reason));'):
        "literal 'AVS' in a status message; only reason is formatted",
}

# Rule 3: files already audited/fixed for managed-path deletion. These are the
# only files allowed to keep a filePath(<variable>) based delete while the gate
# is being rolled out.
RULE3_FILE_WHITELIST = {
    "sr_plugin.cpp",
    "nas_store.cpp",
    "download_manager.cpp",
    "data_migrator.cpp",
    "historystore.cpp",
}

# Rule 3 known false positive, narrow and verbatim: ``name`` is produced by
# ``dir.entryList({"*.jpg"}, QDir::Files)`` in the same function, i.e. a bare
# file name from the app-owned page-cache directory. No caller-controlled path
# can escape that directory, so only this exact call is allowed.
RULE3_LINE_ALLOW = {
    ("cpp/shell/ui/page_loader.cpp", "QFile::remove(dir.filePath(name));"):
        "name is a basename from dir.entryList({'*.jpg'}, QDir::Files) in "
        "the app-owned cache dir",
}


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


def extract_call(text, open_idx):
    """Return the text between ``open_idx``'s '(' and its matching ')'."""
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
                    return text[open_idx + 1:i]
        i += 1
    return text[open_idx + 1:]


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


def scan_rule1(files, root, failures, allows):
    for path in files:
        rel = path.relative_to(root).as_posix()
        try:
            code = read_code_lines(path)
        except OSError as exc:
            failures.append(("rule1", rel, 0, f"read failed: {exc}"))
            continue
        for lineno, line in enumerate(code, 1):
            if not LOG_TOKEN_RE.search(line):
                continue
            scrubbed = TOKEN_NAME_OK_RE.sub("", line)
            if not SENSITIVE_RE.search(scrubbed):
                continue
            stripped = line.strip()
            allow_reason = RULE1_EXACT_ALLOW.get((rel, stripped))
            if allow_reason:
                allows.append(("rule1", rel, lineno, allow_reason))
                continue
            if SESSION_RESTORED_RE.search(scrubbed) and not AVS_RE.search(scrubbed):
                allows.append(("rule1", rel, lineno, "session restored user= line without avs"))
                continue
            failures.append((
                "rule1", rel, lineno,
                "log line mentions avs/password/passwd: " + stripped,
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

            if Path(rel).name in RULE3_FILE_WHITELIST:
                allows.append((
                    "rule3", rel, lineno,
                    f"audited file {Path(rel).name}: {detail}",
                ))
                continue
            allow_key = (rel, line_text)
            if allow_key in RULE3_LINE_ALLOW:
                allows.append((
                    "rule3", rel, lineno,
                    RULE3_LINE_ALLOW[allow_key],
                ))
                continue
            failures.append((
                "rule3", rel, lineno,
                "delete via QDir(...).filePath(variable): " + detail,
            ))
    return 0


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
            if not parts or "%s" not in parts[0]:
                continue
            if AVS_RE.search(",".join(parts[1:])):
                failures.append((
                    "rule4", rel, line_of(text, m.start()),
                    f"{token} formats avs through %s: " + args.strip()[:120],
                ))
    return 0


def emit(kind, rule, rel, line, message):
    location = f"{rel}:{line}" if line else rel
    print(f"{kind} | {rule} | {location} | {message}")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", default=None, help="repository root (default: inferred)")
    args = parser.parse_args(argv)

    if hasattr(sys.stdout, "reconfigure"):
        try:
            sys.stdout.reconfigure(encoding="utf-8", errors="replace")
        except Exception:
            pass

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
    print("EXCLUDE_DIRS: build*, dist, 3rdparty, __pycache__, *_autogen")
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
        "rule1": "log lines must not mention avs/password/passwd",
        "rule2": "session.cpp/models.h must not use password/passwd",
        "rule3": "no delete via QDir(...).filePath(variable) outside audit list",
        "rule4": "qWarning/qInfo must not pass avs through %s",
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