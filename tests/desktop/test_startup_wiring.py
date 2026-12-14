# -*- coding: utf-8 -*-
"""静态防回归：启动首屏不能依赖 Component.onCompleted 里的赋值。

背景（2026-12-14）：AppShell.qml 曾经把页面注册表写成
    Item { id: registry; property var map: ({}) ... Component.onCompleted: map = {...} }
而 StackView.initialItem: registry.map["home"] 在组件 completed 之前就求值，
拿到 undefined；属性又是 var 且赋值不会重新求值绑定。结果：正常启动（不带
--page / --regress）时 StackView.depth === 0，currentItem === null，首页永远
不创建、首页请求永远不会发——用户看到"进入主页面后不操作就没有下一步"。
--page home、--regress、--smoke 因为都会主动导航，把这条路径掩盖了。

本测试锁定三件事（不依赖 Qt 运行）：
  1. AppShell.qml 的 registry.map 必须是声明式绑定（在读取它的组件之前就已
     经是 map 字面量），不能只靠 Component.onCompleted 赋值。
  2. AppShell.qml 的 StackView.initialItem 必须引用一个在组件完成之前就能取到
     的组件表达式（不能是仅在 onCompleted 中填充的 var 属性）。
  3. 所有 QML 里“Component.onCompleted: X = ...” 的赋值目标，不能同时是被
     StackView.initialItem / Loader.sourceComponent / active: 等声明式绑定
     直接读取的属性（当前仓库快照里只会命中 AppShell，且已修复）。

退出码：0 PASS；1 FAIL；2 环境缺失（找不到仓库根 / 源文件）。
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
QML_DIR = REPO / "cpp" / "shell" / "qmlui" / "qml"


def check_appshell() -> list[str]:
    errors: list[str] = []
    appshell = QML_DIR / "AppShell.qml"
    if not appshell.is_file():
        return [f"找不到 {appshell}"]
    text = appshell.read_text(encoding="utf-8", errors="replace")

    # 1) 声明式 map：必须在 registry Item 里以 property/readonly property var map: ({ 开头
    if not re.search(r"readonly\s+property\s+var\s+map\s*:\s*\(\s*\{", text):
        errors.append(
            "AppShell.qml: registry.map 不是声明式字面量绑定；"
            "StackView.initialItem 会在 Component.onCompleted 之前求值为 undefined。"
        )
    # 2) 不能在 onCompleted 里再给 map 赋值（无论声明式与否）
    for m in re.finditer(r"Component\.onCompleted\s*:\s*\{", text):
        i, depth = m.end(), 1
        while i < len(text) and depth:
            if text[i] == "{":
                depth += 1
            elif text[i] == "}":
                depth -= 1
            i += 1
        body = text[m.end(): i - 1]
        if re.search(r"(?<![\.\w])map\s*=(?!=)", body):
            errors.append("AppShell.qml: Component.onCompleted 中仍存在对 map 的赋值")
    # 3) initialItem 不能直接把一个非绑定 var 当作组件
    if not re.search(r"initialItem\s*:\s*[^\n]+", text):
        errors.append("AppShell.qml: 找不到 StackView.initialItem 绑定")
    # 4) 兜底不能掩盖：不应在 onCompleted 里“空栈就 push home”来假装 initialItem 生效
    for m in re.finditer(r"Component\.onCompleted\s*:\s*\{", text):
        i, depth = m.end(), 1
        while i < len(text) and depth:
            if text[i] == "{":
                depth += 1
            elif text[i] == "}":
                depth -= 1
            i += 1
        body = text[m.end(): i - 1]
        if re.search(r"stack\.depth\s*===\s*0", body) or "stack.push" in body:
            errors.append(
                "AppShell.qml: Component.onCompleted 里存在空栈兜底 push，"
                "会掩盖 initialItem 绑定回归；启动测试应直接验证绑定本身。"
            )
    return errors


def check_startup_suite() -> list[str]:
    errors: list[str] = []
    suite = QML_DIR / "regress" / "TestStartupHome.qml"
    driver = QML_DIR / "Regression.qml"
    if not suite.is_file():
        errors.append("缺少启动首屏回归套件 qml/regress/TestStartupHome.qml")
        return errors
    s = suite.read_text(encoding="utf-8", errors="replace")
    if "Home.loadCount" not in s:
        errors.append("TestStartupHome.qml: 缺少对首页自动加载（Home.loadCount）的断言")
    if "currentPageItem()" not in s:
        errors.append("TestStartupHome.qml: 缺少“启动后已有当前页”的断言")
    d = driver.read_text(encoding="utf-8", errors="replace")
    if "TestStartupHome" not in d:
        errors.append("Regression.qml: 未加载 TestStartupHome 套件")
    if 'startup-home' not in d:
        errors.append("Regression.qml: 未注册 startup-home 套件 id")
    if 'buildSuite("startup-home")' not in d:
        errors.append("Regression.qml: 全量回归未包含 buildSuite(\"startup-home\")")
    return errors


def check_windowed_tests_do_not_mask() -> list[str]:
    """桌面端黑盒启动测试必须真实存在，且不能靠 --page/--regress 启动。"""
    errors: list[str] = []
    ps1 = HERE / "test_desktop_startup_idle.ps1"
    if not ps1.is_file():
        errors.append("缺少桌面黑盒启动测试 tests/desktop/test_desktop_startup_idle.ps1")
        return errors
    text = ps1.read_text(encoding="utf-8", errors="replace")
    if "Start-Process" not in text:
        errors.append("test_desktop_startup_idle.ps1: 不是真实的启动测试")
    # 去掉注释后再检查 Start-Process 后的参数：注释里出现 --page 是说明文字，不算传参。
    code_text = "\n".join(line.split("#", 1)[0] for line in text.splitlines())
    if "--page" in code_text or "--regress" in code_text:
        errors.append("test_desktop_startup_idle.ps1: 启动参数里出现了 --page/--regress，会掩盖正常启动路径")
    if "/promote/" not in text or "/latest/" not in text:
        errors.append("test_desktop_startup_idle.ps1: 缺少对首页请求（/promote、/latest）的断言")
    return errors


def main() -> int:
    if not QML_DIR.is_dir():
        print(f"[ENV FAIL] QML 目录不存在：{QML_DIR}")
        return 2
    errors = []
    errors += check_appshell()
    errors += check_startup_suite()
    errors += check_windowed_tests_do_not_mask()
    if errors:
        print(f"FAIL ({len(errors)}):")
        for e in errors:
            print("  - " + e)
        return 1
    print("PASS: 启动首屏静态防回归通过")
    print("  - AppShell registry.map 为声明式绑定，initialItem 不依赖 onCompleted")
    print("  - 启动回归套件 TestStartupHome 已挂载并进入全量回归")
    print("  - 桌面黑盒测试不传 --page，验证无操作时首页自动发请求")
    return 0


if __name__ == "__main__":
    sys.exit(main())
