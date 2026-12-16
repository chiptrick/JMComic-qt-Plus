#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""静态防回归：正常启动首屏的真实接线（不依赖 Qt 运行）。

背景（2026-12-14）：AppShell.qml 曾经把页面注册表写成
    Item { id: registry; property var map: ({}) ... Component.onCompleted: map = {...} }
而 StackView.initialItem: registry.map["home"] 在组件 completed 之前就求值，
拿到 undefined；属性又是 var 且赋值不会重新求值绑定。结果：正常启动（不带
--page / --regress）时 StackView.depth === 0，currentItem === null，首页永远
不创建、首页请求永远不会发——用户看到"进入主页面后不操作就没有下一步"。

本测试只检查产品代码里的真实接线（不再检查其它测试文件是否存在/含某子串）：
  1. AppShell.qml 的 registry.map 是声明式字面量绑定，且 Component.onCompleted
     中不再给 map 赋值、也不用“空栈就 push home”兜底掩盖 initialItem 回归；
  2. StackView.initialItem 的表达式可解析到真实目标：
     registry.map["home"] -> map 中的组件 id -> Component 声明 -> 页面 QML 文件，
     并校验页面文件声明的 pageId 与注册键一致；
  3. Main.qml 实例化 AppShell；PageHome 的 Component.onCompleted 调用 Home.load()，
     且 HomeVm::load() 真正受理（loadCount）并发起 /promote + /latest 首屏请求。

退出码：0 PASS；1 FAIL；2 环境缺失（找不到仓库根 / 源文件）。
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
QML_DIR = REPO / "cpp" / "shell" / "qmlui" / "qml"
CORE_DIR = REPO / "cpp" / "shell" / "qmlui" / "core"


def strip_comments(text: str) -> str:
    """把 // 与 /* */ 注释替换为空格，保留字符串字面量与所有偏移/换行。"""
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
        # string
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


def line_of(text: str, offset: int) -> int:
    return text.count("\n", 0, offset) + 1


def match_brace(code: str, open_idx: int):
    """Return index of matching '}' for code[open_idx] == '{' (strings skipped)."""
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


def find_blocks(code: str, type_name: str):
    """Yield (start_idx, body_start, body_end) for every `Type { ... }` in code."""
    for m in re.finditer(r"\b" + re.escape(type_name) + r"\s*\{", code):
        open_idx = code.find("{", m.start())
        close_idx = match_brace(code, open_idx)
        if close_idx is None:
            continue
        yield m.start(), open_idx + 1, close_idx


def find_on_completed_blocks(code: str):
    """Yield (onCompleted_index, body) for `Component.onCompleted: { ... }`."""
    for m in re.finditer(r"Component\.onCompleted\s*:\s*\{", code):
        open_idx = code.find("{", m.start())
        close_idx = match_brace(code, open_idx)
        if close_idx is None:
            continue
        yield m.start(), code[open_idx + 1:close_idx]


def rel(path: Path) -> str:
    return path.resolve().relative_to(REPO).as_posix()


def resolve_type_file(type_name: str):
    for sub in ("pages", "components", ""):
        cand = QML_DIR / sub / f"{type_name}.qml" if sub else QML_DIR / f"{type_name}.qml"
        if cand.is_file():
            return cand
    return None


class Gate:
    def __init__(self):
        self.passes = 0
        self.failures = 0

    def emit(self, ok, name, evidence, note=""):
        if ok:
            self.passes += 1
        else:
            self.failures += 1
        ev = "; ".join(evidence) if evidence else "no hit"
        suffix = f" | {note}" if note else ""
        print(f"{'PASS' if ok else 'FAIL'} | {name} | {ev}{suffix}")


def main() -> int:
    if hasattr(sys.stdout, "reconfigure"):
        try:
            sys.stdout.reconfigure(encoding="utf-8", errors="replace")
        except Exception:
            pass
    if not QML_DIR.is_dir():
        print(f"[ENV FAIL] QML 目录不存在：{QML_DIR}")
        return 2

    appshell_path = QML_DIR / "AppShell.qml"
    main_qml_path = QML_DIR / "Main.qml"
    page_home_path = QML_DIR / "pages" / "PageHome.qml"
    vm_home_h = CORE_DIR / "vm_home.h"
    vm_home_cpp = CORE_DIR / "vm_home.cpp"
    missing = [rel(p) for p in (appshell_path, main_qml_path, page_home_path,
                                vm_home_h, vm_home_cpp) if not p.is_file()]
    if missing:
        print(f"[ENV FAIL] 缺少源文件：{', '.join(missing)}")
        return 2

    gate = Gate()
    shell_text = appshell_path.read_text(encoding="utf-8", errors="replace")
    shell_code = strip_comments(shell_text)
    shell_rel = rel(appshell_path)

    # ---- 1) registry.map 声明式绑定 + 组件表 ----
    map_decl = re.search(r"\bproperty\s+var\s+map\s*:\s*\(\s*\{", shell_code)
    map_key = "map"
    map_items = {}
    comp_decls = {}
    for start, body_start, body_end in find_blocks(shell_code, "Component"):
        body = shell_code[body_start:body_end]
        id_m = re.search(r"\bid\s*:\s*([A-Za-z_]\w*)", body)
        type_m = re.search(r"\b([A-Z]\w*)\s*\{", body)
        if id_m and type_m:
            comp_decls[id_m.group(1)] = {
                "type": type_m.group(1),
                "line": line_of(shell_text, start),
            }

    map_owner = None
    if map_decl:
        open_idx = shell_code.find("{", map_decl.start())
        close_idx = match_brace(shell_code, open_idx)
        if close_idx is not None:
            map_body = shell_code[open_idx + 1:close_idx]
            map_decl_line = line_of(shell_text, map_decl.start())
            # 找到承载 map 声明的最近一层 Item 块，确认其 id（应为 registry）
            owners = []
            for bstart, bstart_body, bend in find_blocks(shell_code, "Item"):
                if bstart_body <= map_decl.start() < bend:
                    id_m = re.search(r"\bid\s*:\s*([A-Za-z_]\w*)",
                                     shell_code[bstart_body:bend])
                    if id_m:
                        owners.append((bend - bstart, id_m.group(1)))
            if owners:
                map_owner = min(owners, key=lambda x: x[0])[1]
            for m in re.finditer(r"""["']([^"']+)["']\s*:\s*([A-Za-z_]\w*)""", map_body):
                map_items[m.group(1)] = {
                    "component": m.group(2),
                    "line": line_of(shell_text, open_idx + 1 + m.start()),
                }
    gate.emit(
        bool(map_decl) and map_owner is not None and "home" in map_items,
        "registry_map_declarative",
        [f"{shell_rel}:{line_of(shell_text, map_decl.start())} {map_key} = ({{...}})"
         if map_decl else f"{shell_rel}:0 missing declarative map",
         f"id={map_owner}" if map_owner else f"{shell_rel}:0 missing registry id",
         f"entries={len(map_items)} home_line={map_items.get('home', {}).get('line', 0)}"],
        "map 字面量声明式绑定，Component.onCompleted 之前即可求值",
    )

    # 2) onCompleted 不得给 map 赋值 / 不得空栈 push 兜底
    bad_assign = []
    bad_fallback = []
    for start, body in find_on_completed_blocks(shell_code):
        ln = line_of(shell_text, start)
        if re.search(r"(?<![\.\w])map\s*=(?!=)", body):
            bad_assign.append(f"{shell_rel}:{ln} map 赋值")
        if re.search(r"stack\.depth\s*===\s*0", body) or "stack.push" in body:
            bad_fallback.append(f"{shell_rel}:{ln} 空栈兜底 push")
    gate.emit(not bad_assign, "no_oncompleted_map_assignment",
              bad_assign or [f"{shell_rel}: Component.onCompleted 无 map = 赋值"],
              "map 只能声明式绑定，不能靠 onCompleted 填充")
    gate.emit(not bad_fallback, "no_oncompleted_stack_fallback",
              bad_fallback or [f"{shell_rel}: Component.onCompleted 无 stack.push/空栈兜底"],
              "禁止空栈 push 掩盖 initialItem 回归")

    # 3) 整张注册表逐项解析：map 键 -> 组件 id -> Component 类型 -> 页面 QML 的 pageId
    chain_errors = []
    chain_evidence = []
    for key, info in sorted(map_items.items()):
        cid = info["component"]
        comp = comp_decls.get(cid)
        if not comp:
            chain_errors.append(f"map[{key!r}] -> 未声明 Component id={cid} ({shell_rel}:{info['line']})")
            continue
        type_file = resolve_type_file(comp["type"])
        if type_file is None:
            chain_errors.append(f"map[{key!r}] -> {cid} 类型 {comp['type']} 找不到 QML 文件")
            continue
        page_text = type_file.read_text(encoding="utf-8", errors="replace")
        page_code = strip_comments(page_text)
        pid_m = re.search(r"""\bpageId\s*:\s*["']([^"']+)["']""", page_code)
        if not pid_m or pid_m.group(1) != key:
            got = pid_m.group(1) if pid_m else "none"
            chain_errors.append(f"map[{key!r}] -> {rel(type_file)} pageId={got!r} 不一致")
        if len(chain_evidence) < 2:
            chain_evidence.append(
                f"{shell_rel}:{info['line']} {key}->{cid}->{comp['type']}"
                f"->{rel(type_file)}:{line_of(page_text, pid_m.start()) if pid_m else 0}")
    gate.emit(not chain_errors and len(map_items) > 0, "registry_map_component_chain",
              chain_errors or chain_evidence,
              f"registered={len(map_items)} components={len(comp_decls)} "
              f"pages_ok={len(map_items) - len(chain_errors)}")

    # 4) 解析 StackView.initialItem 目标并验证存在
    initial_m = re.search(r"\binitialItem\s*:\s*([^\n;]+)", shell_code)
    init_ok = False
    init_evidence = []
    init_note = ""
    if not initial_m:
        init_evidence.append(f"{shell_rel}:0 missing initialItem binding")
    else:
        expr = initial_m.group(1).strip()
        init_line = line_of(shell_text, initial_m.start())
        init_evidence.append(f"{shell_rel}:{init_line} initialItem: {expr}")
        map_ref = re.fullmatch(r"([A-Za-z_]\w*)\.map\s*\[\s*[\"']([^\"']+)[\"']\s*\]", expr)
        ident_ref = re.fullmatch(r"([A-Za-z_]\w*)", expr)
        target_comp = None
        target_key = None
        if map_ref:
            owner, target_key = map_ref.group(1), map_ref.group(2)
            if owner != map_owner:
                init_evidence.append(f"引用 {owner}.map 但 registry id={map_owner}")
            elif target_key not in map_items:
                init_evidence.append(f"map 中不存在键 {target_key!r}")
            else:
                target_comp = map_items[target_key]["component"]
        elif ident_ref:
            target_comp = ident_ref.group(1)
        elif expr.startswith("Component"):
            init_ok = True
            init_note = "内联 Component 作为 initialItem"
        else:
            init_evidence.append(f"无法解析的 initialItem 表达式：{expr}")
        if target_comp is not None and not init_ok:
            comp = comp_decls.get(target_comp)
            if not comp:
                init_evidence.append(f"目标组件 id={target_comp} 未在 AppShell 声明")
            else:
                type_file = resolve_type_file(comp["type"])
                if type_file is None:
                    init_evidence.append(f"目标类型 {comp['type']} 找不到 QML 文件")
                else:
                    page_text = type_file.read_text(encoding="utf-8", errors="replace")
                    page_code = strip_comments(page_text)
                    pid_m = re.search(r"""\bpageId\s*:\s*["']([^"']+)["']""", page_code)
                    expected = target_key if target_key is not None else None
                    if expected is not None and (not pid_m or pid_m.group(1) != expected):
                        init_evidence.append(
                            f"{rel(type_file)} pageId={pid_m.group(1) if pid_m else 'none'!r}"
                            f" != {expected!r}")
                    else:
                        init_ok = True
                        init_evidence.append(
                            f"{shell_rel}:{comp['line']} Component {target_comp}"
                            f"->{comp['type']} -> {rel(type_file)}"
                            f":{line_of(page_text, pid_m.start()) if pid_m else 0}")
                        init_note = "initialItem 解析到真实页面组件"
    gate.emit(init_ok, "initial_item_target_resolves", init_evidence, init_note)

    # ---- 5) Main.qml 实例化 AppShell ----
    main_text = main_qml_path.read_text(encoding="utf-8", errors="replace")
    main_code = strip_comments(main_text)
    shell_inst = next(find_blocks(main_code, "AppShell"), None)
    main_rel = rel(main_qml_path)
    gate.emit(
        shell_inst is not None and re.search(r"\bApplicationWindow\s*\{", main_code) is not None,
        "main_qml_instantiates_appshell",
        [f"{main_rel}:{line_of(main_text, shell_inst[0])} AppShell {{ ... }}"
         if shell_inst else f"{main_rel}:0 missing AppShell instance"],
        "Main.qml 根窗口挂载 AppShell",
    )

    # ---- 6) PageHome 自动加载 -> HomeVm::load 真实发起首屏请求 ----
    home_text = page_home_path.read_text(encoding="utf-8", errors="replace")
    home_code = strip_comments(home_text)
    home_rel = rel(page_home_path)
    home_load_lines = []
    for start, body in find_on_completed_blocks(home_code):
        if re.search(r"\bHome\.load\s*\(\s*\)", body):
            home_load_lines.append(f"{home_rel}:{line_of(home_text, start)} Component.onCompleted -> Home.load()")
    pid_m = re.search(r"""\bpageId\s*:\s*["']home["']""", home_code)
    gate.emit(
        bool(home_load_lines) and pid_m is not None,
        "page_home_autoload_wiring",
        home_load_lines + [f"{home_rel}:{line_of(home_text, pid_m.start())} pageId: \"home\""
                           if pid_m else f"{home_rel}:0 missing pageId home"],
        "PageHome 在组件完成时自动调用 Home.load()",
    )

    vm_h = vm_home_h.read_text(encoding="utf-8", errors="replace")
    vm_cpp = vm_home_cpp.read_text(encoding="utf-8", errors="replace")
    vm_h_rel, vm_cpp_rel = rel(vm_home_h), rel(vm_home_cpp)
    decl_m = re.search(r"\bQ_INVOKABLE\s+void\s+load\s*\(\s*\)\s*;", vm_h)
    count_prop_m = re.search(r"\bQ_PROPERTY\s*\(\s*int\s+loadCount\b", vm_h)
    load_m = re.search(r"\bvoid\s+HomeVm::load\s*\(\s*\)\s*\{", vm_cpp)
    load_body = ""
    if load_m:
        open_idx = vm_cpp.find("{", load_m.start())
        close_idx = match_brace(vm_cpp, open_idx)
        if close_idx is not None:
            load_body = vm_cpp[open_idx + 1:close_idx]
    promote_m = re.search(r"\bFetchPromote\s*\(\s*0\s*\)", load_body)
    latest_m = re.search(r"\bFetchLatestPage\s*\(\s*0\s*\)", load_body)
    count_m = re.search(r"\+\+\s*loadCount_\s*;", load_body)
    body_base = line_of(vm_cpp, vm_cpp.find("{", load_m.start()) + 1) if load_m else 0
    ev = []
    if decl_m:
        ev.append(f"{vm_h_rel}:{line_of(vm_h, decl_m.start())} Q_INVOKABLE void load();")
    if count_prop_m:
        ev.append(f"{vm_h_rel}:{line_of(vm_h, count_prop_m.start())} Q_PROPERTY(int loadCount ...)")
    if load_m:
        ev.append(f"{vm_cpp_rel}:{line_of(vm_cpp, load_m.start())} HomeVm::load()")
    for m, name in ((promote_m, "FetchPromote(0)"), (latest_m, "FetchLatestPage(0)"),
                    (count_m, "++loadCount_")):
        if m:
            ev.append(f"{vm_cpp_rel}:{body_base + load_body[:m.start()].count(chr(10))} {name}")
    ok = bool(decl_m and count_prop_m and load_m and promote_m and latest_m and count_m)
    gate.emit(ok, "home_vm_load_issues_first_screen_requests", ev,
              "HomeVm::load() 记数并同时发起 /promote 与 /latest")

    total = gate.passes + gate.failures
    print(f"SUMMARY: checks={total} pass={gate.passes} fail={gate.failures}")
    if gate.failures:
        print("RESULT: FAIL")
        return 1
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
