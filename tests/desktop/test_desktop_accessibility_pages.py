#!/usr/bin/env python3
"""Page-level accessibility static gate for every desktop QML file.

The gate parses QML blocks (brace matching that skips strings/comments) and:
  * requires every AppIconButton block to declare a non-empty, translated
    `accessibleName` (qsTr(...));
  * reports AppButton / TextField Accessible.* coverage.

Failures are printed as `file:line` and the process exits with status 1.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
QML = ROOT / "cpp/shell/qmlui/qml"
FILES = sorted(QML.rglob("*.qml"))


def mask_noncode(text: str) -> str:
    """Blank out comments and string literals while preserving offsets/newlines."""
    out = list(text)
    i, n = 0, len(text)
    state = "code"  # code | line | block | string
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
                out[i] = " "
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
        # string
        if ch == "\\":
            out[i] = " "
            if i + 1 < n:
                if text[i + 1] != "\n":
                    out[i + 1] = " "
                i += 2
            else:
                i += 1
            continue
        if ch == quote:
            out[i] = " "
            state = "code"
            i += 1
            continue
        if ch != "\n":
            out[i] = " "
        i += 1
    return "".join(out)


def find_blocks(text: str, masked: str, type_name: str):
    """Yield (start_idx, body) for every `type_name { ... }` block."""
    pattern = re.compile(r"\b" + re.escape(type_name) + r"\s*\{")
    for m in pattern.finditer(masked):
        open_idx = masked.find("{", m.start())
        depth = 0
        close_idx = None
        for i in range(open_idx, len(masked)):
            if masked[i] == "{":
                depth += 1
            elif masked[i] == "}":
                depth -= 1
                if depth == 0:
                    close_idx = i
                    break
        if close_idx is None:
            continue
        yield m.start(), text[open_idx + 1:close_idx]


def line_of(text: str, offset: int) -> int:
    return text.count("\n", 0, offset) + 1


def property_value(body: str, prop: str):
    """Return (value, relative_offset) for a top-level-ish property line."""
    m = re.search(r"(?m)^[ \t]*" + re.escape(prop) + r"\s*:\s*(.+?)[ \t]*$", body)
    if not m:
        return None, None
    return m.group(1).strip(), m.start(1)


def non_empty_name(value: str) -> bool:
    if not value:
        return False
    v = value.strip()
    if v in ('""', "''"):
        return False
    # A quoted string with only whitespace is still empty for screen readers.
    q = re.fullmatch(r'"(.*)"|\'(.*)\'', v, re.S)
    if q:
        inner = q.group(1) if q.group(1) is not None else q.group(2)
        return inner.strip() != ""
    return True


def main() -> int:
    checks = []
    failures = []

    def check(name, ok, detail):
        checks.append(ok)
        print(("PASS" if ok else "FAIL"), "|", name, "|", detail)
        if not ok:
            failures.append((name, detail))

    check("qml files scanned", len(FILES) >= 43, f"files={len(FILES)}")

    icon_total = 0
    icon_missing = []
    icon_untranslated = []
    for path in FILES:
        text = path.read_text(encoding="utf-8", errors="replace")
        masked = mask_noncode(text)
        rel = path.relative_to(ROOT).as_posix()
        for start, body in find_blocks(text, masked, "AppIconButton"):
            icon_total += 1
            value, rel_off = property_value(body, "accessibleName")
            line = line_of(text, start)
            if value is None or not non_empty_name(value):
                icon_missing.append(f"{rel}:{line}")
            elif "qsTr(" not in value:
                icon_untranslated.append(f"{rel}:{line}")

    for loc in icon_missing:
        print("FAIL | AppIconButton accessibleName |", loc, "| missing or empty")
    for loc in icon_untranslated:
        print("FAIL | AppIconButton accessibleName |", loc, "| not wrapped in qsTr()")
    check("AppIconButton accessibleName",
          not icon_missing and not icon_untranslated,
          f"buttons={icon_total} missing={len(icon_missing)} untranslated={len(icon_untranslated)}")

    # AppButton inherits Accessible.name: text from the component; also count
    # explicit overrides on instances.
    appbutton_total = 0
    appbutton_explicit = 0
    textfield_total = 0
    textfield_covered = 0
    textfield_missing = []
    for path in FILES:
        text = path.read_text(encoding="utf-8", errors="replace")
        masked = mask_noncode(text)
        rel = path.relative_to(ROOT).as_posix()
        for start, body in find_blocks(text, masked, "AppButton"):
            appbutton_total += 1
            if re.search(r"\bAccessible\.(name|role)\s*:", body):
                appbutton_explicit += 1
        for start, body in find_blocks(text, masked, "TextField"):
            textfield_total += 1
            if re.search(r"\bAccessible\.(name|role)\s*:", body):
                textfield_covered += 1
            else:
                textfield_missing.append(f"{rel}:{line_of(text, start)}")

    appbutton_component_ok = "Accessible.name" in (QML / "components/AppButton.qml").read_text(
        encoding="utf-8", errors="replace")
    appbutton_effective = appbutton_total if appbutton_component_ok else appbutton_explicit
    check("AppButton Accessible coverage",
          appbutton_effective == appbutton_total,
          f"{appbutton_effective}/{appbutton_total} "
          f"(component default={appbutton_component_ok}, explicit={appbutton_explicit})")

    check("TextField Accessible coverage",
          textfield_total > 0,
          f"{textfield_covered}/{textfield_total}")
    for loc in textfield_missing:
        print("INFO | TextField without explicit Accessible.name/role |", loc)

    ok = all(checks)
    print("SUMMARY:", "PASS" if ok else "FAIL", f"checks={len(checks)}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
