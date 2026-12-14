#!/usr/bin/env python3
"""动画全场景覆盖静态门禁：按 docs/anim_scene_coverage_audit_2026-12-12.md
的 32 个编号（P0 3 / P1 16 / P2 13）逐项校验落点仍在代码里。

只做静态取证（源码里的开关、令牌、组件接线与回归用例名），运行时行为由
`jmcomic_qml.exe --regress` 与 tools/regress_matrix.ps1 覆盖。
"""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
QML_DIR = ROOT / "cpp" / "shell" / "qmlui" / "qml"
CORE = ROOT / "cpp" / "shell" / "qmlui" / "core"
MAIN_CPP = ROOT / "cpp" / "shell" / "qmlui" / "main.cpp"
JM_API = ROOT / "cpp" / "shell" / "jm_api.cpp"
MATRIX = ROOT / "tools" / "regress_matrix.ps1"

checks = []


def text(path):
    p = Path(path)
    return p.read_text(encoding="utf-8", errors="replace") if p.exists() else ""


def qml(rel):
    return text(QML_DIR / rel)


def core(name):
    return text(CORE / name)


def chk(item, name, cond, detail):
    checks.append((item, name, bool(cond)))
    print(("PASS" if cond else "FAIL"), "|", item, name, "|", detail)


reg = qml("Regression.qml")
theme_h = core("theme.h")
theme_cpp = core("theme.cpp")
main_cpp = text(MAIN_CPP)
matrix = text(MATRIX)

# ---- P0 ----
pager = qml("components/Pager.qml")
chk("I-01", "Pager 唯一翻页入口带过渡", "function goTo(index, animate)" in pager
    and "anim.restart()" in pager and "Theme.durationSlow" in pager, "goTo/anim/duration")
chk("I-01", "外部 currentIndex 也走位移", "onCurrentIndexChanged" in pager
    and "easing.type: Easing.OutCubic" in pager, "onCurrentIndexChanged")
chk("I-01", "回归断言翻页动画运行", "翻页动画正在运行" in reg
    and "jumpTo 路径也播放位移动画" in reg, "animating 断言")

chk("V-01", "系统减少动效三平台接入", "ANIMATOR_DURATION_SCALE" in theme_cpp
    and "JM_REDUCED_MOTION" in theme_cpp, "Android/环境变量")
chk("V-01", "减少动效参与最终开关", "!systemReducedMotion_" in theme_cpp
    or "systemReducedMotion()" in theme_cpp, "motionEnabled 合成")
chk("V-01", "回归覆盖减少动效模式", "JM_REDUCED_MOTION" in matrix, "matrix reduced")

chk("V-02", "Theme 动效开关可运行时求值", "Q_PROPERTY(bool motionEnabled" in theme_h
    and "int durationFast() const" in theme_h, "motionEnabled/duration")
chk("V-02", "--no-anim 命令行开关", "no-anim" in main_cpp and "noAnimOpt" in main_cpp,
    "no-anim")
chk("V-02", "设置项持久化动效开关", "motionEnabled" in core("vm_settings.h")
    and "systemReducedMotion" in core("vm_settings.h"), "vm_settings")
chk("V-02", "回归覆盖 no-anim 模式", "--no-anim" in matrix and "动效开关" in reg,
    "matrix no-anim")

# ---- P1：页面/组件状态 ----
for rel in ["pages/PageHome.qml", "pages/PageSearch.qml", "pages/PageLibrary.qml",
            "pages/PageComments.qml", "pages/PageDetail.qml", "pages/PageReader.qml",
            "pages/PageCategory.qml"]:
    s = qml(rel)
    chk("S-01", "四态淡入淡出 " + rel, "Behavior on opacity" in s
        and "Theme.durationFast" in s, "opacity behavior")

app_busy = qml("components/AppBusy.qml")
chk("S-02", "AppBusy 停止后淡出", "Behavior on opacity" in app_busy
    and "visible: opacity > 0" in app_busy, "opacity/visible")
chk("S-02", "AppBusy 静态回退", "Theme.lowPerformance" in app_busy
    and "Theme.motionEnabled" in app_busy, "静态圆环")

about = qml("pages/PageAbout.qml")
chk("S-03", "更新不确定进度条运动", "SequentialAnimation on x" in about
    and "indeterminate" in about and "Theme.shimmerEnabled" in about, "循环条")

for rel, token in {
    "pages/PageDownloads.qml": "Behavior on width",
    "pages/PageBatchSr.qml": "Behavior on width",
    "pages/PageNas.qml": "Behavior on value",
    "pages/PageSr.qml": "Behavior on value",
}.items():
    chk("S-04", "进度补间 " + rel, token in qml(rel), token)

skeleton = qml("components/Skeleton.qml")
chk("S-05", "骨架屏走 Theme 令牌", "Theme.durationSlow" in skeleton
    and "Theme.shimmerEnabled" in skeleton, "durationSlow/shimmer")
chk("S-05", "骨架屏隐藏即停", "root.visible" in skeleton, "root.visible")
skeleton_pages = sum("SkeletonList" in qml(rel) for rel in [
    "pages/PageHome.qml", "pages/PageSearch.qml", "pages/PageLibrary.qml",
    "pages/PageComments.qml", "pages/PageDetail.qml", "pages/PageReader.qml",
    "pages/PageCategory.qml", "pages/PageSr.qml"])
chk("S-05", "骨架屏多页覆盖", skeleton_pages >= 5, "pages=" + str(skeleton_pages))

app_switch = qml("components/AppSwitch.qml")
chk("S-06", "禁用开关不播放滑块", "control.enabled && Theme.motionEnabled" in app_switch,
    "enabled guard")
chk("S-06", "焦点环有淡入", "opacity: control.visualFocus ? 1 : 0" in qml("components/AppButton.qml"),
    "focus ring opacity")

# ---- P1：交互 ----
chk("I-02", "卡片按下缩放反馈", "scale: mouse.down ? 0.975 : 1" in qml("components/ComicCard.qml")
    and "Behavior on scale" in qml("components/ComicCard.qml"), "press scale")
chk("I-02", "按钮悬停/按下过渡", "hoverEnabled" in qml("components/AppButton.qml")
    and "Behavior on" in qml("components/AppButton.qml"), "hover+behavior")
chk("I-02", "列表行按下过渡", "hoverEnabled" in qml("components/AppListRow.qml")
    and "Behavior on" in qml("components/AppListRow.qml"), "AppListRow")

for rel in ["components/ConfirmDialog.qml", "components/AppCombo.qml",
            "pages/PageHome.qml", "pages/PageSearch.qml", "pages/PageReader.qml",
            "pages/PageDetail.qml", "pages/PageLibrary.qml", "pages/PageNas.qml"]:
    s = qml(rel)
    chk("I-03", "弹层进出场 " + rel, "AppPopupEnter" in s and "AppPopupExit" in s,
        "enter/exit")

toasts = qml("Toasts.qml")
toast_host = qml("components/ToastHost.qml")
chk("I-04", "Toast 改 ListModel 增量", "ListModel" in toasts and "append" in toasts
    and "remove" in toasts, "ListModel")
chk("I-04", "Toast 进出场动画", "enterAnim" in toast_host and "exitAnim" in toast_host
    and "ParallelAnimation" in toast_host, "enter/exit")
chk("I-04", "回归验证计时不重置", "Toast 到期独立" in reg, "toast lifetime")

app_shell = qml("AppShell.qml")
chk("I-05", "路由切换忙碌守卫", "stack.busy" in app_shell and "pendingSwitch" in app_shell
    and "property bool busy" in qml("Nav.qml"), "busy/pendingSwitch")
chk("I-05", "回归覆盖连点导航", "快速连点导航" in reg, "nav debounce")

for rel in ["components/AppText.qml", "components/AppIcon.qml",
            "components/SectionStrip.qml", "AppShell.qml"]:
    chk("I-06", "选中态过渡 " + rel, "Behavior on" in qml(rel), "Behavior on")

chk("I-07", "批量条展开过渡", "page.selecting ? 1 : 0" in qml("pages/PageDetail.qml"),
    "batch bar")
chk("I-07", "侧栏/底栏尺寸过渡", "Behavior on width" in app_shell
    and "Behavior on height" in app_shell, "shell width/height")
chk("I-07", "分区栏自动滚动", "stripScroll" in qml("components/SectionStrip.qml"),
    "stripScroll")

scrollbar = qml("components/AppScrollBar.qml")
chk("I-08", "滚动条组件条件完整", "moving" in scrollbar and "flicking" in scrollbar
    and "visibleArea" in scrollbar, "moving/flicking")
scrollbar_pages = sum("AppScrollBar" in qml(rel) for rel in [
    "pages/PageReader.qml", "pages/PageComments.qml", "pages/PageLibrary.qml",
    "pages/PageNas.qml", "pages/PageSr.qml", "pages/PageDetail.qml",
    "pages/PageDownloads.qml", "pages/PageBatchSr.qml"])
chk("I-08", "滚动条覆盖 8 页", scrollbar_pages >= 8, "pages=" + str(scrollbar_pages))

# ---- P1：异常与边界 ----
chk("E-01", "内核请求 15s 超时", "timeoutMs = 15000" in text(JM_API), "jm_api timeout")
chk("E-01", "首页看门狗 15s", "setInterval(15000)" in core("vm_home.cpp"), "Home timeout")
chk("E-01", "会话过期复位 busy", "SessionExpired" in core("vm_app.cpp")
    and "busy_ = false" in core("vm_app.cpp"), "busy reset")

chk("E-02", "详情迟到响应丢弃", "album.id != albumId_" in core("vm_detail.cpp"), "albumId")
chk("E-02", "分类迟到响应丢弃", "day != day_" in core("vm_category.cpp"), "day")
chk("E-02", "回归注入迟到响应", "Detail 迟到响应被丢弃" in reg
    and "Category 迟到响应被丢弃" in reg, "late response")

chk("E-03", "取消后作废在飞测速", "已取消" in core("vm_proxy.cpp")
    and "if (!testingNodes_)" in core("vm_proxy.cpp"), "cancel token")
chk("E-03", "回归覆盖取消测速", "取消节点测速" in reg, "cancel regression")

chk("E-04", "收藏按 albumId 释放", "pending_.remove(albumId)" in core("vm_comicactions.cpp"),
    "pending per album")

chk("E-05", "列表增量刷新不重建", "emit dataChanged" in core("comicmodel.cpp")
    and "beginRemoveRows" in core("comicmodel.cpp"), "dataChanged/removeRows")
chk("E-05", "首页刷新保留内容", "保留旧内容作为刷新覆盖态" in core("vm_home.cpp"),
    "refresh overlay")

chk("E-06", "Pager 尺寸变化强制落位", "_resync(force)" in pager
    and "_resync(true)" in pager, "force resync")
chk("E-06", "路由过渡 resize 兜底", "onWidthChanged: if (busy && currentItem)" in app_shell,
    "stack fallback")
chk("E-06", "回归覆盖运行时 resize", "运行时 resize 到窄屏" in reg, "runtime resize")

chk("E-07", "超分轮询随页面停止", "page.visible" in qml("pages/PageSr.qml"),
    "PageSr timer")

# ---- P1：环境适配 ----
chk("V-03", "低性能档令牌", "lowPerformance" in theme_h and "shimmerEnabled" in theme_h,
    "Theme.lowPerformance")
chk("V-03", "低性能档检测", "JM_LOW_PERF" in main_cpp and "QSG_RHI_BACKEND" in main_cpp,
    "JM_LOW_PERF")
chk("V-03", "帧率自动降级", "FrameAnimation" in qml("Main.qml")
    and "EnableLowPerformance" in qml("Main.qml"), "FrameAnimation")

chk("V-04", "主题切换遮罩过渡", "themeVeil" in qml("Main.qml")
    and "themeVeilFade" in qml("Main.qml"), "themeVeil")

# ---- P1：可访问性 ----
chk("A-01", "焦点记忆与恢复", "rememberFocus" in app_shell and "restoreFocus" in app_shell,
    "remember/restore")
chk("A-01", "回归断言焦点落点", "hasFocusWithin" in reg, "focus assertion")

chk("A-02", "加载态可播报", "Accessible.role" in app_busy and "Accessible.name" in app_busy
    and "Accessible.announce" in app_busy, "role/name/announce")
chk("A-02", "进度条可播报", "Accessible.role: Accessible.ProgressBar" in about,
    "progress role")

chk("A-03", "无动效路径门禁", "--no-anim" in matrix and "JM_REDUCED_MOTION" in matrix,
    "matrix four modes")

chk("A-05", "动效断言纳入回归", "翻页动画正在运行" in reg
    and "主题过渡 180ms 内淡出完成" in reg, "regression motion")
chk("A-05", "静态动效门禁存在", (ROOT / "tests" / "desktop" / "test_desktop_motion_a11y.py").exists(),
    "test_desktop_motion_a11y.py")

# ---- P2 ----
chk("V-05", "时长倍率运行时调整", "motionScale" in theme_h and "JM_MOTION_SCALE" in main_cpp
    and "motion-scale" in main_cpp, "motionScale")
chk("V-05", "六视口回归矩阵", all(s in matrix for s in ["360x640", "400x800", "899x700",
                                                  "900x700", "1280x800", "1920x1080"]),
    "6 viewports")

chk("V-06", "开关颜色与位移同步", app_switch.count("Theme.durationFast") >= 2,
    "two durationFast")

chk("A-04", "工具条淡出期间禁用", "enabled: page.chrome" in qml("pages/PageReader.qml"),
    "enabled chrome")

failed = [c for c in checks if not c[2]]
print()
print("SUMMARY:", "PASS" if not failed else "FAIL",
      "checks=%d failed=%d" % (len(checks), len(failed)))
sys.exit(0 if not failed else 1)
