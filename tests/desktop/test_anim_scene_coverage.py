#!/usr/bin/env python3
"""动画全场景覆盖静态门禁（合并版）：按 docs/anim_scene_coverage_audit_2026-12-12.md
的 32 个编号（P0 3 / P1 16 / P2 13）逐项校验落点仍在代码里。

本文件是 anim + motion/a11y 两套静态检查合并后的唯一实现：
  * 原 test_desktop_motion_a11y.py 的 73 项里有 68 项与这里重复（同一 token、
    同一文件），已删除；只保留它独有的 5 项（AppIconButton / AppChip 悬停按下
    过渡、Regression 的「加载指示器淡出」「Home 超时收口」用例、--low-perf CLI）；
  * 原 anim 的 A-05「静态动效门禁存在」只检查另一个测试文件存在，属于自证项，
    已删除；
  * 每项证据给出真实 file:line（由 Locator 在源码中定位），不再只打印 token。
test_desktop_motion_a11y.py 保留为兼容入口，直接调用本文件的 main()。

只做静态取证（源码里的开关、令牌、组件接线与回归用例名），运行时行为由
`jmcomic_qml.exe --regress` 与 tools/regress_matrix.ps1 覆盖。
退出码：0 PASS；1 FAIL；2 环境缺失（找不到仓库源文件）。
"""
from __future__ import annotations

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
QML_DIR = ROOT / "cpp" / "shell" / "qmlui" / "qml"
CORE = ROOT / "cpp" / "shell" / "qmlui" / "core"
MAIN_CPP = ROOT / "cpp" / "shell" / "qmlui" / "main.cpp"
JM_API = ROOT / "cpp" / "shell" / "jm_api.cpp"
MATRIX = ROOT / "tools" / "regress_matrix.ps1"


class Locator:
    def __init__(self):
        self._cache = {}
        self._lines = {}

    def text(self, path: Path) -> str:
        key = str(path)
        if key not in self._cache:
            self._cache[key] = path.read_text(encoding="utf-8", errors="replace") if path.exists() else ""
        return self._cache[key]

    def lines(self, path: Path):
        key = str(path)
        if key not in self._lines:
            self._lines[key] = self.text(path).splitlines()
        return self._lines[key]

    def rel(self, path: Path) -> str:
        try:
            return path.resolve().relative_to(ROOT).as_posix()
        except ValueError:
            return str(path)

    def line(self, path: Path, needle: str) -> int:
        for i, line in enumerate(self.lines(path), 1):
            if needle in line:
                return i
        return 0

    def ev(self, path: Path, needle: str) -> str:
        ln = self.line(path, needle)
        if ln:
            return f"{self.rel(path)}:{ln}"
        return f"{self.rel(path)}:0 missing {needle!r}"


LOC = Locator()


def qp(rel: str) -> Path:
    return QML_DIR / rel


def cp(name: str) -> Path:
    return CORE / name


def qtext(rel: str) -> str:
    return LOC.text(qp(rel))


def ctext(name: str) -> str:
    return LOC.text(cp(name))


def main() -> int:
    if hasattr(sys.stdout, "reconfigure"):
        try:
            sys.stdout.reconfigure(encoding="utf-8", errors="replace")
        except Exception:
            pass
    if not QML_DIR.is_dir() or not (ROOT / "cpp" / "shell" / "qmlui").is_dir():
        print(f"[ENV FAIL] QML/内核源码目录不存在：{ROOT}")
        return 2

    checks = []

    def chk(item, name, cond, evidence):
        ok = bool(cond)
        checks.append((item, name, ok))
        ev = "; ".join(evidence) if isinstance(evidence, (list, tuple)) else str(evidence)
        print(("PASS" if ok else "FAIL"), "|", item, name, "|", ev)

    def both(path_a, tok_a, path_b=None, tok_b=None):
        """便利：返回 (condition, evidence_list) 对于若干 (path, token) 包含断言。"""
        pairs = [(path_a, tok_a)]
        if path_b is not None:
            pairs.append((path_b, tok_b))
        ok = all(tok in LOC.text(p) for p, tok in pairs)
        ev = [LOC.ev(p, tok) for p, tok in pairs]
        return ok, ev

    reg = qtext("Regression.qml")
    theme_h = ctext("theme.h")
    theme_cpp = ctext("theme.cpp")
    main_cpp = LOC.text(MAIN_CPP)
    matrix = LOC.text(MATRIX)
    pager = qtext("components/Pager.qml")
    app_busy = qtext("components/AppBusy.qml")
    about = qtext("pages/PageAbout.qml")
    app_shell = qtext("AppShell.qml")
    app_switch = qtext("components/AppSwitch.qml")
    main_qml = qtext("Main.qml")

    # ---- P0 ----
    ok, ev = both(qp("components/Pager.qml"), "function goTo(index, animate)",
                  qp("components/Pager.qml"), "anim.restart()")
    ok = ok and "Theme.durationSlow" in pager
    ev.append(LOC.ev(qp("components/Pager.qml"), "Theme.durationSlow"))
    chk("I-01", "Pager 唯一翻页入口带过渡", ok, ev)

    ok, ev = both(qp("components/Pager.qml"), "onCurrentIndexChanged",
                  qp("components/Pager.qml"), "easing.type: Easing.OutCubic")
    chk("I-01", "外部 currentIndex 也走位移", ok, ev)

    ok, ev = both(qp("Regression.qml"), "翻页动画正在运行",
                  qp("Regression.qml"), "jumpTo 路径也播放位移动画")
    chk("I-01", "回归断言翻页动画运行", ok, ev)

    ok, ev = both(cp("theme.cpp"), "ANIMATOR_DURATION_SCALE",
                  cp("theme.cpp"), "JM_REDUCED_MOTION")
    chk("V-01", "系统减少动效三平台接入", ok, ev)

    ev = [LOC.ev(cp("theme.cpp"), "systemReducedMotion")]
    chk("V-01", "减少动效参与最终开关",
        "!systemReducedMotion_" in theme_cpp or "systemReducedMotion()" in theme_cpp, ev)

    chk("V-01", "回归覆盖减少动效模式", "JM_REDUCED_MOTION" in matrix,
        [LOC.ev(MATRIX, "JM_REDUCED_MOTION")])

    ok, ev = both(cp("theme.h"), "Q_PROPERTY(bool motionEnabled",
                  cp("theme.h"), "int durationFast() const")
    chk("V-02", "Theme 动效开关可运行时求值", ok, ev)

    ok, ev = both(MAIN_CPP, "no-anim", MAIN_CPP, "noAnimOpt")
    chk("V-02", "--no-anim 命令行开关", ok, ev)

    ok, ev = both(cp("vm_settings.h"), "motionEnabled",
                  cp("vm_settings.h"), "systemReducedMotion")
    chk("V-02", "设置项持久化动效开关", ok, ev)

    ok, ev = both(MATRIX, "--no-anim", qp("Regression.qml"), "动效开关")
    chk("V-02", "回归覆盖 no-anim 模式", ok, ev)

    # ---- P1：页面/组件状态 ----
    for rel in ["pages/PageHome.qml", "pages/PageSearch.qml", "pages/PageLibrary.qml",
                "pages/PageComments.qml", "pages/PageDetail.qml", "pages/PageReader.qml",
                "pages/PageCategory.qml"]:
        s = qtext(rel)
        ok = "Behavior on opacity" in s and "Theme.durationFast" in s
        ev = [LOC.ev(qp(rel), "Behavior on opacity"), LOC.ev(qp(rel), "Theme.durationFast")]
        chk("S-01", "四态淡入淡出 " + rel, ok, ev)

    ok, ev = both(qp("components/AppBusy.qml"), "Behavior on opacity",
                  qp("components/AppBusy.qml"), "visible: opacity > 0")
    chk("S-02", "AppBusy 停止后淡出", ok, ev)

    ok, ev = both(qp("components/AppBusy.qml"), "Theme.lowPerformance",
                  qp("components/AppBusy.qml"), "Theme.motionEnabled")
    chk("S-02", "AppBusy 静态回退", ok, ev)

    ok, ev = both(qp("pages/PageAbout.qml"), "SequentialAnimation on x",
                  qp("pages/PageAbout.qml"), "Theme.shimmerEnabled")
    ok = ok and "indeterminate" in about
    ev.append(LOC.ev(qp("pages/PageAbout.qml"), "indeterminate"))
    chk("S-03", "更新不确定进度条运动", ok, ev)

    for rel, token in {
        "pages/PageDownloads.qml": "Behavior on width",
        "pages/PageBatchSr.qml": "Behavior on width",
        "pages/PageNas.qml": "Behavior on value",
        "pages/PageSr.qml": "Behavior on value",
    }.items():
        chk("S-04", "进度补间 " + rel, token in qtext(rel), [LOC.ev(qp(rel), token)])

    ok, ev = both(qp("components/Skeleton.qml"), "Theme.durationSlow",
                  qp("components/Skeleton.qml"), "Theme.shimmerEnabled")
    chk("S-05", "骨架屏走 Theme 令牌", ok, ev)

    chk("S-05", "骨架屏隐藏即停", "root.visible" in qtext("components/Skeleton.qml"),
        [LOC.ev(qp("components/Skeleton.qml"), "root.visible")])

    skeleton_pages = sum("SkeletonList" in qtext(rel) for rel in [
        "pages/PageHome.qml", "pages/PageSearch.qml", "pages/PageLibrary.qml",
        "pages/PageComments.qml", "pages/PageDetail.qml", "pages/PageReader.qml",
        "pages/PageCategory.qml", "pages/PageSr.qml"])
    chk("S-05", "骨架屏多页覆盖", skeleton_pages >= 5,
        "pages=" + str(skeleton_pages) + "; " + LOC.ev(qp("pages/PageHome.qml"), "SkeletonList"))

    chk("S-06", "禁用开关不播放滑块",
        "control.enabled && Theme.motionEnabled" in app_switch,
        [LOC.ev(qp("components/AppSwitch.qml"), "control.enabled && Theme.motionEnabled")])

    chk("S-06", "焦点环有淡入",
        "opacity: control.visualFocus ? 1 : 0" in qtext("components/AppButton.qml"),
        [LOC.ev(qp("components/AppButton.qml"), "opacity: control.visualFocus ? 1 : 0")])

    # ---- P1：交互 ----
    ok, ev = both(qp("components/ComicCard.qml"), "scale: mouse.down ? 0.975 : 1",
                  qp("components/ComicCard.qml"), "Behavior on scale")
    chk("I-02", "卡片按下缩放反馈", ok, ev)

    ok, ev = both(qp("components/AppButton.qml"), "hoverEnabled",
                  qp("components/AppButton.qml"), "Behavior on")
    chk("I-02", "按钮悬停/按下过渡", ok, ev)

    ok, ev = both(qp("components/AppListRow.qml"), "hoverEnabled",
                  qp("components/AppListRow.qml"), "Behavior on")
    chk("I-02", "列表行按下过渡", ok, ev)

    # motion 独有 1/2：AppIconButton / AppChip 的悬停按下过渡（anim 原检查未覆盖）
    ok, ev = both(qp("components/AppIconButton.qml"), "hoverEnabled",
                  qp("components/AppIconButton.qml"), "Behavior on")
    chk("I-02", "图标按钮悬停/按下过渡(独有)", ok, ev)

    ok, ev = both(qp("components/AppChip.qml"), "hoverEnabled",
                  qp("components/AppChip.qml"), "Behavior on")
    chk("I-02", "Chip 悬停/按下过渡(独有)", ok, ev)

    for rel in ["components/ConfirmDialog.qml", "components/AppCombo.qml",
                "pages/PageHome.qml", "pages/PageSearch.qml", "pages/PageReader.qml",
                "pages/PageDetail.qml", "pages/PageLibrary.qml", "pages/PageNas.qml"]:
        ok, ev = both(qp(rel), "AppPopupEnter", qp(rel), "AppPopupExit")
        chk("I-03", "弹层进出场 " + rel, ok, ev)

    toasts = qtext("Toasts.qml")
    toast_host = qtext("components/ToastHost.qml")
    ok = "ListModel" in toasts and "append" in toasts and "remove" in toasts
    ev = [LOC.ev(qp("Toasts.qml"), "ListModel"), LOC.ev(qp("Toasts.qml"), "append")]
    chk("I-04", "Toast 改 ListModel 增量", ok and "remove" in toasts, ev)

    ok = "enterAnim" in toast_host and "exitAnim" in toast_host and "ParallelAnimation" in toast_host
    ev = [LOC.ev(qp("components/ToastHost.qml"), "enterAnim"),
          LOC.ev(qp("components/ToastHost.qml"), "ParallelAnimation")]
    chk("I-04", "Toast 进出场动画", ok, ev)

    chk("I-04", "回归验证计时不重置", "Toast 到期独立" in reg,
        [LOC.ev(qp("Regression.qml"), "Toast 到期独立")])

    nav = qtext("Nav.qml")
    ok = "stack.busy" in app_shell and "pendingSwitch" in app_shell and "property bool busy" in nav
    ev = [LOC.ev(qp("AppShell.qml"), "stack.busy"),
          LOC.ev(qp("Nav.qml"), "property bool busy")]
    chk("I-05", "路由切换忙碌守卫", ok, ev)

    chk("I-05", "回归覆盖连点导航", "快速连点导航" in reg,
        [LOC.ev(qp("Regression.qml"), "快速连点导航")])

    for rel in ["components/AppText.qml", "components/AppIcon.qml",
                "components/SectionStrip.qml", "AppShell.qml"]:
        chk("I-06", "选中态过渡 " + rel, "Behavior on" in qtext(rel),
            [LOC.ev(qp(rel), "Behavior on")])

    chk("I-07", "批量条展开过渡",
        "page.selecting ? 1 : 0" in qtext("pages/PageDetail.qml"),
        [LOC.ev(qp("pages/PageDetail.qml"), "page.selecting ? 1 : 0")])

    ok, ev = both(qp("AppShell.qml"), "Behavior on width",
                  qp("AppShell.qml"), "Behavior on height")
    chk("I-07", "侧栏/底栏尺寸过渡", ok, ev)

    chk("I-07", "分区栏自动滚动", "stripScroll" in qtext("components/SectionStrip.qml"),
        [LOC.ev(qp("components/SectionStrip.qml"), "stripScroll")])

    scrollbar = qtext("components/AppScrollBar.qml")
    ok = "moving" in scrollbar and "flicking" in scrollbar and "visibleArea" in scrollbar
    ev = [LOC.ev(qp("components/AppScrollBar.qml"), "moving"),
          LOC.ev(qp("components/AppScrollBar.qml"), "visibleArea")]
    chk("I-08", "滚动条组件条件完整", ok, ev)

    scrollbar_pages = sum("AppScrollBar" in qtext(rel) for rel in [
        "pages/PageReader.qml", "pages/PageComments.qml", "pages/PageLibrary.qml",
        "pages/PageNas.qml", "pages/PageSr.qml", "pages/PageDetail.qml",
        "pages/PageDownloads.qml", "pages/PageBatchSr.qml"])
    chk("I-08", "滚动条覆盖 8 页", scrollbar_pages >= 8,
        "pages=" + str(scrollbar_pages))

    # ---- P1：异常与边界 ----
    chk("E-01", "内核请求 15s 超时", "timeoutMs = 15000" in LOC.text(JM_API),
        [LOC.ev(JM_API, "timeoutMs = 15000")])

    chk("E-01", "首页看门狗 15s", "setInterval(15000)" in ctext("vm_home.cpp"),
        [LOC.ev(cp("vm_home.cpp"), "setInterval(15000)")])

    vm_app = ctext("vm_app.cpp")
    ok, ev = both(cp("vm_app.cpp"), "SessionExpired", cp("vm_app.cpp"), "busy_ = false")
    chk("E-01", "会话过期复位 busy", ok, ev)

    chk("E-02", "详情迟到响应丢弃", "album.id != albumId_" in ctext("vm_detail.cpp"),
        [LOC.ev(cp("vm_detail.cpp"), "album.id != albumId_")])
    chk("E-02", "分类迟到响应丢弃", "day != day_" in ctext("vm_category.cpp"),
        [LOC.ev(cp("vm_category.cpp"), "day != day_")])

    ok, ev = both(qp("Regression.qml"), "Detail 迟到响应被丢弃",
                  qp("Regression.qml"), "Category 迟到响应被丢弃")
    chk("E-02", "回归注入迟到响应", ok, ev)

    vm_proxy = ctext("vm_proxy.cpp")
    ok = "已取消" in vm_proxy and "if (!testingNodes_)" in vm_proxy
    ev = [LOC.ev(cp("vm_proxy.cpp"), "已取消"), LOC.ev(cp("vm_proxy.cpp"), "if (!testingNodes_)")]
    chk("E-03", "取消后作废在飞测速", ok, ev)
    chk("E-03", "回归覆盖取消测速", "取消节点测速" in reg,
        [LOC.ev(qp("Regression.qml"), "取消节点测速")])

    chk("E-04", "收藏按 albumId 释放",
        "pending_.remove(albumId)" in ctext("vm_comicactions.cpp"),
        [LOC.ev(cp("vm_comicactions.cpp"), "pending_.remove(albumId)")])

    comicmodel = ctext("comicmodel.cpp")
    ok = "emit dataChanged" in comicmodel and "beginRemoveRows" in comicmodel
    ev = [LOC.ev(cp("comicmodel.cpp"), "emit dataChanged"),
          LOC.ev(cp("comicmodel.cpp"), "beginRemoveRows")]
    chk("E-05", "列表增量刷新不重建", ok, ev)

    chk("E-05", "首页刷新保留内容",
        "保留旧内容作为刷新覆盖态" in ctext("vm_home.cpp"),
        [LOC.ev(cp("vm_home.cpp"), "保留旧内容作为刷新覆盖态")])

    ok, ev = both(qp("components/Pager.qml"), "_resync(force)",
                  qp("components/Pager.qml"), "_resync(true)")
    chk("E-06", "Pager 尺寸变化强制落位", ok, ev)

    chk("E-06", "路由过渡 resize 兜底",
        "onWidthChanged: if (busy && currentItem)" in app_shell,
        [LOC.ev(qp("AppShell.qml"), "onWidthChanged: if (busy && currentItem)")])

    chk("E-06", "回归覆盖运行时 resize", "运行时 resize 到窄屏" in reg,
        [LOC.ev(qp("Regression.qml"), "运行时 resize 到窄屏")])

    chk("E-07", "超分轮询随页面停止", "page.visible" in qtext("pages/PageSr.qml"),
        [LOC.ev(qp("pages/PageSr.qml"), "page.visible")])

    # ---- P1：环境适配 ----
    ok, ev = both(cp("theme.h"), "lowPerformance", cp("theme.h"), "shimmerEnabled")
    chk("V-03", "低性能档令牌", ok, ev)

    ok, ev = both(MAIN_CPP, "JM_LOW_PERF", MAIN_CPP, "QSG_RHI_BACKEND")
    chk("V-03", "低性能档检测", ok, ev)

    ok, ev = both(qp("Main.qml"), "FrameAnimation", qp("Main.qml"), "EnableLowPerformance")
    chk("V-03", "帧率自动降级", ok, ev)

    # motion 独有 3：--low-perf CLI 开关（anim 只查 JM_LOW_PERF/QSG_RHI_BACKEND）
    low_perf_cli = 'QStringLiteral("low-perf")' in main_cpp and "addOption(lowPerfOpt)" in main_cpp
    ev = [LOC.ev(MAIN_CPP, 'QStringLiteral("low-perf")'),
          LOC.ev(MAIN_CPP, "addOption(lowPerfOpt)")]
    chk("V-03", "--low-perf 命令行开关(独有)", low_perf_cli, ev)

    ok, ev = both(qp("Main.qml"), "themeVeil", qp("Main.qml"), "themeVeilFade")
    chk("V-04", "主题切换遮罩过渡", ok, ev)

    # ---- P1：可访问性 ----
    ok, ev = both(qp("AppShell.qml"), "rememberFocus", qp("AppShell.qml"), "restoreFocus")
    chk("A-01", "焦点记忆与恢复", ok, ev)

    chk("A-01", "回归断言焦点落点", "hasFocusWithin" in reg,
        [LOC.ev(qp("Regression.qml"), "hasFocusWithin")])

    ok = ("Accessible.role" in app_busy and "Accessible.name" in app_busy
          and "Accessible.announce" in app_busy)
    ev = [LOC.ev(qp("components/AppBusy.qml"), "Accessible.role"),
          LOC.ev(qp("components/AppBusy.qml"), "Accessible.announce")]
    chk("A-02", "加载态可播报", ok, ev)

    chk("A-02", "进度条可播报", "Accessible.role: Accessible.ProgressBar" in about,
        [LOC.ev(qp("pages/PageAbout.qml"), "Accessible.role: Accessible.ProgressBar")])

    ok, ev = both(MATRIX, "--no-anim", MATRIX, "JM_REDUCED_MOTION")
    chk("A-03", "无动效路径门禁", ok, ev)

    ok, ev = both(qp("Regression.qml"), "翻页动画正在运行",
                  qp("Regression.qml"), "主题过渡淡出完成")
    chk("A-05", "动效断言纳入回归", ok, ev)

    # motion 独有 4/5：Regression 中两个仅 motion 检查的用例名
    chk("A-05", "回归覆盖加载指示器淡出(独有)", "加载指示器淡出" in reg,
        [LOC.ev(qp("Regression.qml"), "加载指示器淡出")])
    chk("E-01", "回归覆盖 Home 超时收口(独有)", "Home 超时收口" in reg,
        [LOC.ev(qp("Regression.qml"), "Home 超时收口")])

    # 注意：原 anim A-05「静态动效门禁存在」只检查 test_desktop_motion_a11y.py 存在，
    # 属于自证项，合并时已删除（本文件与兼容入口共同存在由仓库结构保证）。

    # ---- P2 ----
    ok = "motionScale" in theme_h and "JM_MOTION_SCALE" in main_cpp and "motion-scale" in main_cpp
    ev = [LOC.ev(cp("theme.h"), "motionScale"),
          LOC.ev(MAIN_CPP, "JM_MOTION_SCALE"),
          LOC.ev(MAIN_CPP, "motion-scale")]
    chk("V-05", "时长倍率运行时调整", ok, ev)

    viewports = ["360x640", "400x800", "899x700", "900x700", "1280x800", "1920x1080"]
    chk("V-05", "六视口回归矩阵", all(s in matrix for s in viewports),
        [LOC.ev(MATRIX, '360x640'), LOC.ev(MATRIX, '1920x1080')])

    chk("V-06", "开关颜色与位移同步", app_switch.count("Theme.durationFast") >= 2,
        [LOC.ev(qp("components/AppSwitch.qml"), "Theme.durationFast")])

    chk("A-04", "工具条淡出期间禁用",
        "enabled: page.chrome" in qtext("pages/PageReader.qml"),
        [LOC.ev(qp("pages/PageReader.qml"), "enabled: page.chrome")])

    failed = [c for c in checks if not c[2]]
    print()
    print("SUMMARY:", "PASS" if not failed else "FAIL",
          "checks=%d failed=%d" % (len(checks), len(failed)))
    return 0 if not failed else 1


if __name__ == "__main__":
    sys.exit(main())
