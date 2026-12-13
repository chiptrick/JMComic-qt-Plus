#!/usr/bin/env python3
"""P1 motion/accessibility static gate: QML wiring must stay present."""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
QML = ROOT / "cpp" / "shell" / "qmlui" / "qml"
checks = []


def read(rel):
    p = QML / rel
    return p.read_text(encoding="utf-8", errors="replace") if p.exists() else ""


def chk(name, cond, detail):
    checks.append(bool(cond))
    print(("PASS" if cond else "FAIL"), "|", name, "|", detail)


app_busy = read("components/AppBusy.qml")
chk("AppBusy fades out", "Behavior on opacity" in app_busy, "Behavior on opacity")
chk("AppBusy accessible", "Accessible.role" in app_busy and "Accessible.name" in app_busy,
    "role/name")
chk("AppBusy low-perf static", "Theme.lowPerformance" in app_busy, "lowPerformance")

skeleton = read("components/Skeleton.qml")
chk("Skeleton uses shimmer token", "Theme.shimmerEnabled" in skeleton, "shimmerEnabled")

about = read("pages/PageAbout.qml")
chk("About indeterminate loop", "SequentialAnimation on x" in about, "SequentialAnimation")
chk("About progress accessible", "Accessible.role" in about, "Accessible.role")

popup_files = [
    "components/ConfirmDialog.qml", "components/AppCombo.qml",
    "pages/PageHome.qml", "pages/PageSearch.qml", "pages/PageReader.qml",
    "pages/PageDetail.qml", "pages/PageLibrary.qml", "pages/PageNas.qml",
]
for rel in popup_files:
    s = read(rel)
    chk("popup transition " + rel,
        "AppPopupEnter" in s and "AppPopupExit" in s,
        "enter/exit")

toasts = read("Toasts.qml")
toast_host = read("components/ToastHost.qml")
chk("Toast uses ListModel", "ListModel" in toasts and "append" in toasts and "remove" in toasts,
    "ListModel append/remove")
chk("Toast enter/exit", "ParallelAnimation" in toast_host and "enterAnim" in toast_host
    and "exitAnim" in toast_host, "enterAnim/exitAnim")

for rel in ["components/AppButton.qml", "components/AppIconButton.qml",
            "components/ComicCard.qml", "components/AppChip.qml",
            "components/AppListRow.qml"]:
    s = read(rel)
    chk("hover/press " + rel, "hoverEnabled" in s and "Behavior on" in s, "hover+behavior")

for rel in ["pages/PageHome.qml", "pages/PageSearch.qml", "pages/PageLibrary.qml",
            "pages/PageComments.qml", "pages/PageDetail.qml", "pages/PageReader.qml",
            "pages/PageCategory.qml"]:
    s = read(rel)
    chk("state fade " + rel, "Behavior on opacity" in s and "Theme.durationFast" in s,
        "opacity behavior")

theme_h = (ROOT / "cpp" / "shell" / "qmlui" / "core" / "theme.h").read_text(
    encoding="utf-8", errors="replace")
main_cpp = (ROOT / "cpp" / "shell" / "qmlui" / "main.cpp").read_text(
    encoding="utf-8", errors="replace")
chk("low-performance tier", "lowPerformance" in theme_h and "shimmerEnabled" in theme_h,
    "Theme.lowPerformance")
chk("low-performance detection", "JM_LOW_PERF" in main_cpp and "QSG_RHI_BACKEND" in main_cpp,
    "JM_LOW_PERF/QSG_RHI_BACKEND")

app_shell = read("AppShell.qml")
nav = read("Nav.qml")
chk("route busy guard", "stack.busy" in app_shell and "pendingSwitch" in app_shell
    and "property bool busy" in nav, "busy/pendingSwitch")
chk("focus management", "rememberFocus" in app_shell and "restoreFocus" in app_shell,
    "remember/restore")

main_qml = read("Main.qml")
chk("theme veil", "themeVeil" in main_qml and "themeVeilFade" in main_qml, "themeVeil")

reg = read("Regression.qml")
for token in ["加载指示器淡出", "Toast 到期独立", "Home 超时收口",
              "Detail 迟到响应被丢弃", "Category 迟到响应被丢弃",
              "取消节点测速", "快速连点导航", "hasFocusWithin"]:
    chk("regression " + token, token in reg, token)

# ---- P2 wiring ----
s04 = {
    "pages/PageDownloads.qml": "Behavior on width",
    "pages/PageBatchSr.qml": "Behavior on width",
    "pages/PageNas.qml": "Behavior on value",
    "pages/PageSr.qml": "Behavior on value",
}
for rel, token in s04.items():
    chk("progress interpolation " + rel, token in read(rel), token)

skeleton = read("components/Skeleton.qml")
chk("Skeleton duration token", "Theme.durationSlow" in skeleton, "Theme.durationSlow")
chk("Skeleton hidden stop", "root.visible" in skeleton, "root.visible")
skeleton_users = sum("SkeletonList" in read(rel) for rel in [
    "pages/PageHome.qml", "pages/PageSearch.qml", "pages/PageLibrary.qml",
    "pages/PageComments.qml", "pages/PageDetail.qml", "pages/PageReader.qml",
    "pages/PageCategory.qml", "pages/PageSr.qml"])
chk("SkeletonList coverage", skeleton_users >= 5, f"pages={skeleton_users}")

app_switch = read("components/AppSwitch.qml")
chk("switch disabled guard", "control.enabled && Theme.motionEnabled" in app_switch,
    "enabled guard")
chk("switch color/position sync", app_switch.count("Theme.durationFast") >= 2,
    "two durationFast")

for rel in ["components/AppText.qml", "components/AppIcon.qml",
            "components/SectionStrip.qml", "AppShell.qml"]:
    s = read(rel)
    chk("selection transition " + rel, "Behavior on" in s, "Behavior on")

app_shell = read("AppShell.qml")
chk("shell width/height transition",
    "Behavior on width" in app_shell and "Behavior on height" in app_shell,
    "width/height behaviors")
chk("section strip scroll animation", "stripScroll" in read("components/SectionStrip.qml"),
    "stripScroll")
chk("batch bar transition", "page.selecting ? 1 : 0" in read("pages/PageDetail.qml"),
    "batch bar opacity")

scrollbar = read("components/AppScrollBar.qml")
chk("scrollbar component", "moving" in scrollbar and "flicking" in scrollbar
    and "visibleArea" in scrollbar, "moving/flicking/visibleArea")
scrollbar_users = sum("AppScrollBar" in read(rel) for rel in [
    "pages/PageReader.qml", "pages/PageComments.qml", "pages/PageLibrary.qml",
    "pages/PageNas.qml", "pages/PageSr.qml", "pages/PageDetail.qml",
    "pages/PageDownloads.qml", "pages/PageBatchSr.qml"])
chk("scrollbar coverage", scrollbar_users >= 8, f"pages={scrollbar_users}")

comicactions = (ROOT / "cpp/shell/qmlui/core/vm_comicactions.cpp").read_text(
    encoding="utf-8", errors="replace")
chk("favorite pending per album", "pending_.remove(albumId)" in comicactions,
    "pending_.remove(albumId)")

comicmodel = (ROOT / "cpp/shell/qmlui/core/comicmodel.cpp").read_text(
    encoding="utf-8", errors="replace")
chk("list incremental update", "emit dataChanged" in comicmodel
    and "beginRemoveRows" in comicmodel, "dataChanged/beginRemoveRows")
vm_home = (ROOT / "cpp/shell/qmlui/core/vm_home.cpp").read_text(
    encoding="utf-8", errors="replace")
chk("home refresh keeps content", "保留旧内容作为刷新覆盖态" in vm_home,
    "refresh overlay")

pager = read("components/Pager.qml")
chk("pager resize fallback", "_resync(force)" in pager and "_resync(true)" in pager,
    "force resync")
chk("stack resize fallback", "onWidthChanged: if (busy && currentItem)" in app_shell,
    "stack width fallback")
chk("page hidden timers", "page.visible" in read("pages/PageSr.qml"),
    "PageSr timer visible")

theme_h = (ROOT / "cpp/shell/qmlui/core/theme.h").read_text(
    encoding="utf-8", errors="replace")
chk("motion scale", "motionScale" in theme_h and "simulateTimeoutForTest" not in theme_h,
    "Theme.motionScale")
chk("motion scale env", "JM_MOTION_SCALE" in main_cpp, "JM_MOTION_SCALE")
chk("motion scale cli", "motion-scale" in main_cpp, "motion-scale")
chk("low-perf cli", "low-perf" in main_cpp, "low-perf")
chk("fps auto degrade", "FrameAnimation" in main_qml
    and "EnableLowPerformance" in main_qml, "FrameAnimation/EnableLowPerformance")

reader_qml = read("pages/PageReader.qml")
chk("toolbar disabled while fading", "enabled: page.chrome" in reader_qml,
    "enabled: page.chrome")
chk("focus ring fade", "opacity: control.visualFocus ? 1 : 0" in read("components/AppButton.qml"),
    "focus ring opacity")

chk("runtime resize regression", "运行时 resize 到窄屏" in reg, "runtime resize")

print("SUMMARY:", "PASS" if all(checks) else "FAIL", f"checks={len(checks)}")
sys.exit(0 if all(checks) else 1)
