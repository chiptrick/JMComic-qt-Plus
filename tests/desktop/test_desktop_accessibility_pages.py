#!/usr/bin/env python3
"""Page-level accessibility static gate for every desktop QML file.

The gate parses QML blocks (brace matching that skips strings/comments) and
checks each control class individually instead of one global "component
default" shortcut:

  * AppButton component must declare Accessible.role/name (name bound to text),
    and every AppButton instance must carry a real label (non-empty text or
    explicit Accessible.name, translated when it is a string literal);
  * every AppIconButton instance must declare a non-empty, translated
    `accessibleName` (qsTr(...)) and the component must bind it to
    Accessible.name;
  * every TextField instance must declare a non-empty Accessible.name
    (translated literal), missing coverage is a FAIL (not INFO);
  * AppSearchField / AppBusy / ToastHost / EmptyState / progress bars are
    checked on their real declarations (role, name, announce);
  * a per-page roll-up verifies every page containing interactive blocks has
    zero uncovered blocks.

Failures are printed as `file:line` and the process exits with status 1.
Exit codes: 0 PASS, 1 FAIL, 2 environment error (QML directory missing).
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
QML = ROOT / "cpp/shell/qmlui/qml"
FILES = sorted(QML.rglob("*.qml")) if QML.is_dir() else []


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


def match_brace(masked: str, open_idx: int):
    depth = 0
    for i in range(open_idx, len(masked)):
        if masked[i] == "{":
            depth += 1
        elif masked[i] == "}":
            depth -= 1
            if depth == 0:
                return i
    return None


def find_blocks(text: str, masked: str, type_name: str):
    """Yield (start_idx, raw_body, masked_body, body_offset) for `type_name { ... }`."""
    pattern = re.compile(r"\b" + re.escape(type_name) + r"\s*\{")
    for m in pattern.finditer(masked):
        open_idx = masked.find("{", m.start())
        close_idx = match_brace(masked, open_idx)
        if close_idx is None:
            continue
        yield m.start(), text[open_idx + 1:close_idx], masked[open_idx + 1:close_idx], open_idx + 1


def line_of(text: str, offset: int) -> int:
    return text.count("\n", 0, offset) + 1


def clean_value(raw: str) -> str:
    """Drop a trailing // comment that is outside string literals."""
    quote = ""
    i = 0
    while i < len(raw):
        ch = raw[i]
        if quote:
            if ch == "\\":
                i += 2
                continue
            if ch == quote:
                quote = ""
        elif ch in ('"', "'"):
            quote = ch
        elif ch == "/" and i + 1 < len(raw) and raw[i + 1] == "/":
            return raw[:i].strip()
        i += 1
    return raw.strip()


def property_value(raw_body: str, masked_body: str, prop: str):
    """Return (cleaned_raw_value, relative_offset) for a property in a block."""
    pattern = (r"(?m)^[ \t]*(?:(?:readonly|required)\s+)?"
               r"(?:property\s+[A-Za-z_][\w.]*\s+)?"
               + re.escape(prop) + r"\s*:")
    m = re.search(pattern, masked_body)
    if not m:
        return None, None
    start = m.end()
    line_end = masked_body.find("\n", start)
    if line_end < 0:
        line_end = len(masked_body)
    masked_rest = masked_body[start:line_end]
    if masked_rest.strip().startswith("{"):
        open_idx = masked_body.find("{", start)
        close_idx = match_brace(masked_body, open_idx)
        if close_idx is None:
            return None, None
        return clean_value(raw_body[start:close_idx + 1]), start
    return clean_value(raw_body[start:line_end]), start


def non_empty_name(value) -> bool:
    if value is None:
        return False
    v = value.strip()
    if v in ('""', "''", ""):
        return False
    q = re.fullmatch(r'"(.*)"|\'(.*)\'', v, re.S)
    if q:
        inner = q.group(1) if q.group(1) is not None else q.group(2)
        return inner.strip() != ""
    return True


def is_bare_string_literal(value: str) -> bool:
    return re.fullmatch(r'"(?:[^"\\]|\\.)*"|\'(?:[^\'\\]|\\.)*\'', value.strip(), re.S) is not None


def label_state(value, require_qs_tr_on_literal: bool = True):
    """Classify a label property value: ok | missing | empty | untranslated."""
    if value is None:
        return "missing"
    v = clean_value(value)
    if not non_empty_name(v):
        return "empty"
    if require_qs_tr_on_literal and is_bare_string_literal(v):
        return "untranslated"
    return "ok"


def main() -> int:
    if hasattr(sys.stdout, "reconfigure"):
        try:
            sys.stdout.reconfigure(encoding="utf-8", errors="replace")
        except Exception:
            pass
    if not QML.is_dir() or not FILES:
        print(f"[ENV FAIL] QML 目录不存在或为空：{QML}")
        return 2

    checks = []

    def check(name, ok, detail):
        checks.append(bool(ok))
        print(("PASS" if ok else "FAIL"), "|", name, "|", detail)

    def rel_of(path: Path) -> str:
        return path.relative_to(ROOT).as_posix()

    check("qml files scanned", len(FILES) >= 43, f"files={len(FILES)}")

    # 预读 + 掩码一次，避免反复读盘
    parsed = []
    for path in FILES:
        text = path.read_text(encoding="utf-8", errors="replace")
        parsed.append((path, text, mask_noncode(text)))

    # ---------------------------------------------------------- AppButton
    app_button_path = QML / "components" / "AppButton.qml"
    ab_text = app_button_path.read_text(encoding="utf-8", errors="replace") if app_button_path.exists() else ""
    ab_masked = mask_noncode(ab_text)
    ab_root = next(find_blocks(ab_text, ab_masked, "Button"), None)
    ab_role = ab_name = None
    if ab_root:
        ab_role, _ = property_value(ab_root[1], ab_root[2], "Accessible.role")
        ab_name, _ = property_value(ab_root[1], ab_root[2], "Accessible.name")
    ab_component_ok = (ab_role == "Accessible.Button" and ab_name == "text")
    check("AppButton component role/name contract", ab_component_ok,
          f"{rel_of(app_button_path)}:{line_of(ab_text, ab_root[0]) if ab_root else 0} "
          f"role={ab_role!r} name={ab_name!r}")

    # 逐块：每个 AppButton 实例必须有可用文本（显式 Accessible.name 或非空 text）
    appbutton_total = 0
    appbutton_missing = []
    appbutton_files = set()
    for path, text, masked in parsed:
        rp = rel_of(path)
        for start, raw_body, masked_body, body_off in find_blocks(text, masked, "AppButton"):
            appbutton_total += 1
            appbutton_files.add(rp)
            exp_name, name_off = property_value(raw_body, masked_body, "Accessible.name")
            text_val, text_off = property_value(raw_body, masked_body, "text")
            name_state = label_state(exp_name) if exp_name is not None else None
            text_state = label_state(text_val) if text_val is not None else None
            ok = (name_state == "ok") or (text_state == "ok")
            if not ok:
                line = line_of(text, start)
                reason = []
                if exp_name is not None and name_state != "ok":
                    reason.append(f"Accessible.name={exp_name!r}({name_state})")
                if text_val is not None and text_state != "ok":
                    reason.append(f"text={text_val!r}({text_state})")
                if not reason:
                    reason.append("no text / Accessible.name")
                safe = "".join(ch if ord(ch) < 128 else "?" for ch in " ".join(reason))
                appbutton_missing.append(f"{rp}:{line} ({safe})")
    for loc in appbutton_missing[:20]:
        print("FAIL | AppButton label |", loc)
    check("AppButton labels (per instance)",
          appbutton_total > 0 and not appbutton_missing,
          f"blocks={appbutton_total} files={len(appbutton_files)} "
          f"missing_or_untranslated={len(appbutton_missing)}")

    # ---------------------------------------------------------- AppIconButton
    aib_path = QML / "components" / "AppIconButton.qml"
    aib_text = aib_path.read_text(encoding="utf-8", errors="replace") if aib_path.exists() else ""
    aib_masked = mask_noncode(aib_text)
    aib_root = next(find_blocks(aib_text, aib_masked, "Button"), None)
    aib_role = aib_name = None
    if aib_root:
        aib_role, _ = property_value(aib_root[1], aib_root[2], "Accessible.role")
        aib_name, _ = property_value(aib_root[1], aib_root[2], "Accessible.name")
    check("AppIconButton component role/name contract",
          aib_role == "Accessible.Button" and aib_name == "accessibleName",
          f"{rel_of(aib_path)}:{line_of(aib_text, aib_root[0]) if aib_root else 0} "
          f"role={aib_role!r} name={aib_name!r}")

    icon_total = 0
    icon_missing = []
    icon_untranslated = []
    for path, text, masked in parsed:
        rp = rel_of(path)
        for start, raw_body, masked_body, _ in find_blocks(text, masked, "AppIconButton"):
            icon_total += 1
            value, _ = property_value(raw_body, masked_body, "accessibleName")
            line = line_of(text, start)
            if value is None or not non_empty_name(value):
                icon_missing.append(f"{rp}:{line}")
            elif "qsTr(" not in value:
                icon_untranslated.append(f"{rp}:{line}")
    for loc in icon_missing:
        print("FAIL | AppIconButton accessibleName |", loc, "| missing or empty")
    for loc in icon_untranslated:
        print("FAIL | AppIconButton accessibleName |", loc, "| not wrapped in qsTr()")
    check("AppIconButton accessibleName (per instance)",
          icon_total > 0 and not icon_missing and not icon_untranslated,
          f"buttons={icon_total} missing={len(icon_missing)} untranslated={len(icon_untranslated)}")

    # ---------------------------------------------------------- TextField
    asf_path = QML / "components" / "AppSearchField.qml"
    asf_text = asf_path.read_text(encoding="utf-8", errors="replace") if asf_path.exists() else ""
    asf_masked = mask_noncode(asf_text)
    asf_root = next(find_blocks(asf_text, asf_masked, "TextField"), None)
    asf_role = asf_name = asf_placeholder = None
    if asf_root:
        asf_role, _ = property_value(asf_root[1], asf_root[2], "Accessible.role")
        asf_name, _ = property_value(asf_root[1], asf_root[2], "Accessible.name")
        asf_placeholder, _ = property_value(asf_root[1], asf_root[2], "placeholder")
    check("AppSearchField component role/name contract",
          asf_role == "Accessible.EditableText" and asf_name == "placeholder"
          and asf_placeholder is not None and "qsTr(" in asf_placeholder,
          f"{rel_of(asf_path)}:{line_of(asf_text, asf_root[0]) if asf_root else 0} "
          f"role={asf_role!r} name={asf_name!r} placeholder={asf_placeholder!r}")

    textfield_total = 0
    textfield_covered = 0
    textfield_missing = []
    textfield_untranslated = []
    for path, text, masked in parsed:
        rp = rel_of(path)
        for start, raw_body, masked_body, _ in find_blocks(text, masked, "TextField"):
            textfield_total += 1
            name_val, name_off = property_value(raw_body, masked_body, "Accessible.name")
            line = line_of(text, start)
            state = label_state(name_val)
            if state in ("missing", "empty"):
                textfield_missing.append(f"{rp}:{line}")
            elif state == "untranslated":
                textfield_untranslated.append(f"{rp}:{line}")
            else:
                textfield_covered += 1
    for loc in textfield_missing:
        print("FAIL | TextField Accessible.name |", loc, "| missing or empty")
    for loc in textfield_untranslated:
        print("FAIL | TextField Accessible.name |", loc, "| not wrapped in qsTr()")
    check("TextField Accessible.name (per instance)",
          textfield_total > 0 and not textfield_missing and not textfield_untranslated,
          f"covered={textfield_covered}/{textfield_total} missing={len(textfield_missing)} "
          f"untranslated={len(textfield_untranslated)}")

    # ---------------------------------------------------------- 状态/播报控件
    busy_path = QML / "components" / "AppBusy.qml"
    busy_text = busy_path.read_text(encoding="utf-8", errors="replace") if busy_path.exists() else ""
    busy_masked = mask_noncode(busy_text)
    busy_root = next(find_blocks(busy_text, busy_masked, "Item"), None)
    busy_role = busy_name = busy_label = None
    if busy_root:
        busy_role, _ = property_value(busy_root[1], busy_root[2], "Accessible.role")
        busy_name, _ = property_value(busy_root[1], busy_root[2], "Accessible.name")
        busy_label, _ = property_value(busy_root[1], busy_root[2], "label")
    busy_announce = re.search(r"\bAccessible\.announce\s*\(", busy_masked)
    check("AppBusy role/name/announce contract",
          busy_role == "Accessible.ProgressBar" and busy_name == "label"
          and busy_label is not None and "qsTr(" in busy_label
          and busy_announce is not None,
          f"{rel_of(busy_path)}:{line_of(busy_text, busy_root[0]) if busy_root else 0} "
          f"role={busy_role!r} name={busy_name!r} announce="
          f"{line_of(busy_text, busy_announce.start()) if busy_announce else 0}")

    for comp, filename, need_role in (
        ("ToastHost", "components/ToastHost.qml", "Accessible.AlertMessage"),
        ("EmptyState", "components/EmptyState.qml", "Accessible.AlertMessage"),
    ):
        p = QML / filename
        t = p.read_text(encoding="utf-8", errors="replace") if p.exists() else ""
        mk = mask_noncode(t)
        role_m = re.search(r"\bAccessible\.role\s*:\s*([^\n]+)", t)
        name_m = re.search(r"\bAccessible\.name\s*:\s*([^\n{]+|\{)", t)
        announce_m = re.search(r"\bAccessible\.announce\s*\(", mk)
        role_ok = role_m is not None and need_role in role_m.group(1)
        # Toast/EmptyState 的 name 绑定到 text/信息表达式；只要求存在非空绑定
        name_val = name_m.group(1).strip() if name_m else None
        name_ok = name_val is not None and (name_val == "{" or non_empty_name(name_val))
        check(f"{comp} status role/name",
              role_ok and name_ok and (comp != "ToastHost" or announce_m is not None),
              f"{rel_of(p)}:{line_of(t, role_m.start()) if role_m else 0} role={role_m.group(1).strip() if role_m else 'missing'}; "
              f"name_line={line_of(t, name_m.start()) if name_m else 0} "
              f"announce_line={line_of(t, announce_m.start()) if announce_m else 0}")

    for filename in ("pages/PageAbout.qml", "pages/PageNas.qml"):
        p = QML / filename
        t = p.read_text(encoding="utf-8", errors="replace") if p.exists() else ""
        lines = t.splitlines()
        prog_lines = [i + 1 for i, l in enumerate(lines)
                      if re.search(r"\bAccessible\.role\s*:\s*Accessible\.ProgressBar\b", l)]
        name_lines = [i + 1 for i, l in enumerate(lines)
                      if re.search(r"\bAccessible\.name\s*:", l)]
        # 进度条 role 下一行必须配有 name 绑定
        paired = any(any(0 < nl - pl <= 3 for nl in name_lines) for pl in prog_lines)
        check(f"{filename} progress role/name",
              bool(prog_lines) and paired,
              f"{rel_of(p)}:{prog_lines[0] if prog_lines else 0} ProgressBar role; "
              f"name_lines={name_lines[:3]}")

    # ---------------------------------------------------------- 逐页汇总
    pages_with_controls = 0
    pages_covered = 0
    page_failures = []
    for path in sorted((QML / "pages").glob("*.qml")):
        text = path.read_text(encoding="utf-8", errors="replace")
        masked = mask_noncode(text)
        has_controls = False
        bad = False
        for comp in ("TextField", "AppButton", "AppIconButton"):
            for start, raw_body, masked_body, _ in find_blocks(text, masked, comp):
                has_controls = True
                if comp == "TextField":
                    val, _ = property_value(raw_body, masked_body, "Accessible.name")
                    if label_state(val) != "ok":
                        bad = True
                elif comp == "AppIconButton":
                    val, _ = property_value(raw_body, masked_body, "accessibleName")
                    if val is None or not non_empty_name(val) or "qsTr(" not in val:
                        bad = True
                else:
                    nval, _ = property_value(raw_body, masked_body, "Accessible.name")
                    tval, _ = property_value(raw_body, masked_body, "text")
                    if not ((nval is not None and label_state(nval) == "ok")
                            or (tval is not None and label_state(tval) == "ok")):
                        bad = True
        if has_controls:
            pages_with_controls += 1
            if not bad:
                pages_covered += 1
            else:
                page_failures.append(rel_of(path))
    check("pages with interactive controls covered",
          pages_with_controls > 0 and not page_failures,
          f"pages_with_controls={pages_with_controls} covered={pages_covered} "
          f"bad={','.join(page_failures) if page_failures else 'none'}")

    ok = all(checks)
    print("SUMMARY:", "PASS" if ok else "FAIL", f"checks={len(checks)} fail={checks.count(False)}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
