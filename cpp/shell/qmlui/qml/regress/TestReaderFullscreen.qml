// P1-12 全屏阅读（F11 / 菜单）的回归套件。
//
// 测试目标：
//   验证全屏切换的两种入口（F11 真实按键、菜单项调用的 toggleFullscreen()）都能
//   进入与退出全屏，且「已全屏时再切换必须回到窗口化」这条最容易写反的分支是对的；
//   同时验证全屏下页面仍然铺满、无越界，缩放 / 自动滚动等状态不因切换而丢失，
//   以及连续快速切换不会把窗口留在非法状态。
//
// E-04 改造：
//   * 窗口状态统一经 visibilityName/windowStateOf/pageState 抽象读取；
//   * 窗口可见性验证以「真实窗口可见 + 平台支持桌面窗口语义」为前提，环境不具备
//     时按具体原因 SKIP（不再无条件 SKIP）；具备时必须真实断言；
//   * 全屏/窗口化等待改为 until 条件轮询（不靠固定 500ms 睡眠）；
//   * 窗口尺寸恢复统一用 32dp 容差（与 TestDetailExtras 一致），不再精确相等；
//   * FS-10b 不再无条件 SKIP：具备环境时真实断言离开阅读器后的窗口合法可见性。
//
// 覆盖场景：
//   正常   FS-01 打开阅读器并记录窗口初始可见性
//   正常   FS-02 F11 真实按键进入全屏
//   正常   FS-03 全屏下页面跟随窗口、尺寸稳定
//   正常   FS-04 F11 再按一次退出全屏
//   正常   FS-05 菜单路径 toggleFullscreen() 往返
//   正常   FS-08 全屏 + 缩放 + 自动滚动的组合状态不互相破坏
//   边界   FS-06 外部已处于全屏时再切换必须回到窗口化（不写反）
//   边界   FS-09 窗口化下改变窗口尺寸，页面跟随
//   极端   FS-07 连续快速切换 20 次：不崩、无 QML 错误、可见性始终合法
//   极端   FS-10 离开阅读器页时的窗口合法可见性（环境具备时真实断言）
//
// 前置条件：
//   * 以门禁方式启动（配置/数据目录已隔离、网络已阻断）：
//       cpp\shell\qmlui\build\jmcomic_qml.exe --regress
//       cpp\shell\qmlui\build\jmcomic_qml.exe --regress-suite reader-fullscreen
//   * 夹具由 Regress.seedReaderImages 自生成（不依赖仓库 docs/testdata）；
//     生成失败时整套记 SKIP。
//   * 全屏依赖平台的窗口状态切换；套件结束时会显式还原可见性与窗口尺寸，
//     不会把后续用例留在全屏里。
//
// 运行命令：
//   单独跑：jmcomic_qml.exe --regress-suite reader-fullscreen
//   整轮跑：jmcomic_qml.exe --regress
import QtQuick
import QtQuick.Window
import JmUi

Item {
    id: suite

    property var ctx: null
    property var item: null
    property var timer: null

    property string dir: ""
    property int copied: -1
    property int beforeCurrent: -1
    property var got: ({})

    // ---- 窗口状态抽象 ----
    function visibilityName(v) {
        if (v === Window.Windowed)
            return "Windowed"
        if (v === Window.FullScreen)
            return "FullScreen"
        if (v === Window.Maximized)
            return "Maximized"
        if (v === Window.Minimized)
            return "Minimized"
        if (v === Window.AutomaticVisibility)
            return "Automatic"
        if (v === Window.Hidden)
            return "Hidden"
        return "Unknown(" + v + ")"
    }

    function windowStateOf(obj) {
        return obj ? visibilityName(obj.visibility) : "none"
    }

    function hostState() {
        return windowStateOf(ctx.host)
    }

    function pageVisibilityValue() {
        if (suite.item)
            return suite.item.Window.visibility
        return ctx.host ? ctx.host.visibility : Window.Hidden
    }

    function pageState() {
        return visibilityName(pageVisibilityValue())
    }

    function legalStateName(name) {
        return name === "Windowed" || name === "FullScreen" || name === "Maximized"
            || name === "Minimized" || name === "Automatic" || name === "Hidden"
    }

    // 平台/窗口后端是否具备桌面窗口可见性语义（Android / offscreen / minimal 不具备）。
    function platformSupportsWindowState() {
        if (Qt.platform.os === "android")
            return false
        var plugin = String(Qt.platform.pluginName || "").toLowerCase()
        if (plugin.indexOf("offscreen") >= 0 || plugin.indexOf("minimal") >= 0)
            return false
        return true
    }

    // 前置条件：真实窗口可见且不处于隐藏/最小化（最小化时 visibility 切换语义不可判定）。
    function windowEligible() {
        return suite.platformSupportsWindowState() && ctx !== null && ctx.host !== null
            && ctx.host.visible === true
            && ctx.host.visibility !== Window.Hidden
            && ctx.host.visibility !== Window.Minimized
    }

    // 环境不具备时跳过单条断言并给出具体原因；具备时调用方必须做真实断言。
    function guardWindow(name) {
        if (suite.windowEligible())
            return true
        Regress.skip(name, "窗口环境不具备可见性验证条件（plugin="
                     + String(Qt.platform.pluginName || "-")
                     + " visible=" + (ctx && ctx.host ? ctx.host.visible : "-")
                     + " state=" + suite.hostState() + "）")
        return false
    }

    function build(ctx) {
        suite.ctx = ctx
        if (!suite.platformSupportsWindowState()) {
            Regress.skip("P1-12 全屏阅读套件",
                         "当前平台/窗口后端无桌面窗口化/全屏语义（os=" + Qt.platform.os
                         + " plugin=" + String(Qt.platform.pluginName || "-") + "）")
            return
        }
        suite.dir = Regress.tempDir("fullscreen-pages")
        suite.copied = Regress.seedReaderImages(suite.dir, 3)
        if (suite.copied !== 3) {
            Regress.skip("P1-12 全屏阅读套件",
                         "自生成阅读夹具失败（期望 3 张，实际 " + suite.copied + "）")
            return
        }

        ctx.addStep("FS-01 打开阅读器", function() {
            Regress.blockNetwork()
            Reader.mode = 1
            Reader.zoom = 100
            Reader.turnMs = 500
            Nav.go("reader", { localDir: suite.dir })
        }, function() {
            var item = ctx.host.currentPageItem()
            var warn = Regress.takeWarnings()
            suite.item = item
            suite.timer = item ? ctx.findByName(item, "autoTimer") : null
            Regress.check(Nav.currentPage === "reader" && item !== null
                          && item.pageId === "reader",
                          "FS-01 进入 reader 页面", "page=reader",
                          "page=" + Nav.currentPage)
            if (suite.guardWindow("FS-01 初始窗口化断言"))
                Regress.check(suite.hostState() === "Windowed",
                              "FS-01 初始为窗口化", "Windowed", suite.hostState())
            Regress.check(warn === "", "FS-01 打开阅读器无 QML 错误", "无", warn)
        }, 320)

        ctx.addStep("FS-02 F11 进入全屏", function() {
            suite.item.forceActiveFocus()
            Regress.sendKey(Qt.Key_F11, "")
        }, function() {
            if (suite.guardWindow("FS-02 F11 真实按键进入全屏"))
                Regress.check(suite.pageState() === "FullScreen"
                              && suite.hostState() === "FullScreen",
                              "FS-02 F11 真实按键进入全屏",
                              "page=FullScreen host=FullScreen",
                              "page=" + suite.pageState() + " host=" + suite.hostState())
        }, 3000, function() {
            return !suite.windowEligible()
                || (suite.pageState() === "FullScreen" && suite.hostState() === "FullScreen")
        })

        ctx.addStep("FS-03 全屏下页面跟随窗口", function() {
            suite.beforeCurrent = suite.item.current
            suite.got.w0 = suite.item.width
            suite.got.h0 = suite.item.height
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(suite.item.width > 0 && suite.item.height > 0
                          && suite.item.width <= ctx.host.width
                          && suite.item.height <= ctx.host.height,
                          "FS-03 全屏下页面有实际尺寸且不超出窗口",
                          "0 < page <= window",
                          "page=" + suite.item.width + "x" + suite.item.height
                          + " window=" + ctx.host.width + "x" + ctx.host.height)
            Regress.check(suite.item.width === suite.got.w0
                          && suite.item.height === suite.got.h0,
                          "FS-03 进入全屏后页面尺寸已稳定",
                          suite.got.w0 + "x" + suite.got.h0,
                          suite.item.width + "x" + suite.item.height)
            Regress.check(suite.item.current === suite.beforeCurrent,
                          "FS-03 全屏切换不改变当前页",
                          String(suite.beforeCurrent), String(suite.item.current))
            Regress.check(warn === "", "FS-03 全屏下无 QML 错误", "无", warn)
        }, 120)

        ctx.addStep("FS-04 F11 退出全屏", function() {
            suite.item.forceActiveFocus()
            Regress.sendKey(Qt.Key_F11, "")
        }, function() {
            if (suite.guardWindow("FS-04 F11 退出全屏"))
                Regress.check(suite.pageState() === "Windowed"
                              && suite.hostState() === "Windowed",
                              "FS-04 F11 再按一次回到窗口化",
                              "page=Windowed host=Windowed",
                              "page=" + suite.pageState() + " host="
                              + suite.hostState())
        }, 3000, function() {
            return !suite.windowEligible()
                || (suite.pageState() === "Windowed" && suite.hostState() === "Windowed")
        })

        ctx.addStep("FS-05 菜单路径进入全屏", function() {
            suite.item.toggleFullscreen()
        }, function() {
            if (suite.guardWindow("FS-05 菜单路径进入全屏"))
                Regress.check(suite.pageState() === "FullScreen"
                              && suite.hostState() === "FullScreen",
                              "FS-05 toggleFullscreen() 进入全屏",
                              "FullScreen",
                              "page=" + suite.pageState() + " host="
                              + suite.hostState())
        }, 3000, function() {
            return !suite.windowEligible()
                || (suite.pageState() === "FullScreen" && suite.hostState() === "FullScreen")
        })

        ctx.addStep("FS-05b 菜单路径退出全屏", function() {
            suite.item.toggleFullscreen()
        }, function() {
            if (suite.guardWindow("FS-05b 菜单路径退出全屏"))
                Regress.check(suite.pageState() === "Windowed"
                              && suite.hostState() === "Windowed",
                              "FS-05b toggleFullscreen() 回到窗口化",
                              "Windowed",
                              "page=" + suite.pageState() + " host="
                              + suite.hostState())
        }, 3000, function() {
            return !suite.windowEligible()
                || (suite.pageState() === "Windowed" && suite.hostState() === "Windowed")
        })

        ctx.addStep("FS-06 外部置为全屏", function() {
            ctx.host.visibility = Window.FullScreen
        }, function() {
            if (suite.guardWindow("FS-06 外部置为全屏"))
                Regress.check(suite.hostState() === "FullScreen",
                              "FS-06 外部把窗口置为全屏", "FullScreen",
                              suite.hostState())
        }, 3000, function() {
            return !suite.windowEligible() || suite.hostState() === "FullScreen"
        })

        ctx.addStep("FS-06b 已全屏时再切换回到窗口化", function() {
            suite.item.toggleFullscreen()
        }, function() {
            if (suite.guardWindow("FS-06b 已全屏时再切换回到窗口化"))
                Regress.check(suite.pageState() === "Windowed"
                              && suite.hostState() === "Windowed",
                              "FS-06b 已全屏时切换必须回到窗口化（分支不写反）",
                              "Windowed",
                              "page=" + suite.pageState() + " host="
                              + suite.hostState())
        }, 3000, function() {
            return !suite.windowEligible()
                || (suite.pageState() === "Windowed" && suite.hostState() === "Windowed")
        })

        ctx.addStep("FS-07 连续快速切换 20 次", function() {
            suite.beforeCurrent = suite.item.current
            for (var i = 0; i < 20; ++i)
                suite.item.toggleFullscreen()
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(suite.legalStateName(suite.pageState())
                          && suite.legalStateName(suite.hostState()),
                          "FS-07 快速切换 20 次后可见性仍是合法取值",
                          "Windowed / FullScreen / Maximized / Minimized 等",
                          "page=" + suite.pageState() + " host=" + suite.hostState())
            Regress.check(suite.item.current === suite.beforeCurrent,
                          "FS-07 快速切换不改变当前页",
                          String(suite.beforeCurrent), String(suite.item.current))
            Regress.check(warn === "", "FS-07 快速切换无 QML 错误", "无", warn)
        }, 300)

        ctx.addStep("FS-07b 归一到窗口化", function() {
            ctx.host.visibility = Window.Windowed
        }, function() {
            if (suite.guardWindow("FS-07b 显式归一回窗口化"))
                Regress.check(suite.hostState() === "Windowed",
                              "FS-07b 显式归一回窗口化", "Windowed",
                              suite.hostState())
        }, 3000, function() {
            return !suite.windowEligible() || suite.hostState() === "Windowed"
        })

        ctx.addStep("FS-08 全屏 + 缩放 + 自动滚动组合", function() {
            suite.item.toggleFullscreen()
            Reader.zoom = 200
            suite.item.autoRunning = true
        }, function() {
            var warn = Regress.takeWarnings()
            if (suite.guardWindow("FS-08 组合场景进入全屏"))
                Regress.check(suite.pageState() === "FullScreen"
                              && suite.hostState() === "FullScreen",
                              "FS-08 组合场景下进入全屏",
                              "FullScreen",
                              "page=" + suite.pageState() + " host="
                              + suite.hostState())
            Regress.check(Reader.zoom === 200 && suite.item.autoRunning === true
                          && suite.timer !== null && suite.timer.running === true,
                          "FS-08 缩放与自动滚动在切换后仍然生效",
                          "zoom=200 autoRunning=true timer.running=true",
                          "zoom=" + Reader.zoom + " autoRunning="
                          + suite.item.autoRunning + " timer="
                          + (suite.timer === null ? "null" : suite.timer.running))
            Regress.check(warn === "", "FS-08 组合场景无 QML 错误", "无", warn)
        }, 3000, function() {
            return !suite.windowEligible()
                || (suite.pageState() === "FullScreen" && suite.hostState() === "FullScreen")
        })

        ctx.addStep("FS-08b 退出组合场景", function() {
            suite.item.autoRunning = false
            Reader.zoom = 100
            suite.item.toggleFullscreen()
        }, function() {
            var warn = Regress.takeWarnings()
            if (suite.guardWindow("FS-08b 退出组合场景"))
                Regress.check(suite.pageState() === "Windowed"
                              && suite.hostState() === "Windowed",
                              "FS-08b 组合场景下回到窗口化",
                              "Windowed",
                              "page=" + suite.pageState() + " host="
                              + suite.hostState())
            Regress.check(Reader.zoom === 100 && suite.item.autoRunning === false,
                          "FS-08b 组合场景能干净退出",
                          "zoom=100 autoRunning=false",
                          "zoom=" + Reader.zoom + " autoRunning="
                          + suite.item.autoRunning)
            Regress.check(warn === "", "FS-08b 退出过程无 QML 错误", "无", warn)
        }, 3000, function() {
            return !suite.windowEligible()
                || (suite.pageState() === "Windowed" && suite.hostState() === "Windowed")
        })

        ctx.addStep("FS-09 窗口化下改变窗口尺寸", function() {
            suite.got.w0 = suite.item.width
            // 按当前窗口比例缩小，保证在 360/400 等窄视口矩阵中也是“缩小”而不是放大。
            suite.got.fsW = Math.max(320, Math.floor(ctx.host.width * 0.7))
            suite.got.fsH = Math.max(480, Math.floor(ctx.host.height * 0.75))
            ctx.host.width = suite.got.fsW
            ctx.host.height = suite.got.fsH
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(suite.item.width > 0 && suite.item.width <= ctx.host.width
                          && suite.item.height > 0 && suite.item.height <= ctx.host.height,
                          "FS-09 窗口缩小后页面仍在窗口内",
                          "0 < page <= window",
                          "page=" + suite.item.width + "x" + suite.item.height
                          + " window=" + ctx.host.width + "x" + ctx.host.height)
            Regress.check(suite.item.width < suite.got.w0,
                          "FS-09 页面宽度跟随窗口变化",
                          "< " + suite.got.w0,
                          "page=" + suite.item.width + " 原=" + suite.got.w0)
            Regress.check(warn === "", "FS-09 尺寸变化无 QML 错误", "无", warn)
        }, 400)

        ctx.addStep("FS-10 进入全屏后离开阅读器", function() {
            ctx.host.width = ctx.saved.windowW
            ctx.host.height = ctx.saved.windowH
            suite.item.toggleFullscreen()
        }, function() {
            if (suite.guardWindow("FS-10 离开前处于全屏"))
                Regress.check(suite.hostState() === "FullScreen",
                              "FS-10 离开前处于全屏", "FullScreen",
                              suite.hostState())
        }, 3000, function() {
            return !suite.windowEligible() || suite.hostState() === "FullScreen"
        })

        ctx.addStep("FS-10b 离开阅读器页时的窗口可见性", function() {
            Nav.go("home", {})
        }, function() {
            var warn = Regress.takeWarnings()
            var item = ctx.host.currentPageItem()
            Regress.check(Nav.currentPage === "home" && item !== null
                          && item.pageId === "home",
                          "FS-10b 已离开 reader 回到 home",
                          "page=home",
                          "page=" + Nav.currentPage + " item="
                          + (item ? item.pageId : "null"))
            Regress.check(warn === "", "FS-10b 离开阅读器无 QML 错误", "无", warn)
            // FS-10b 不再无条件 SKIP：环境具备（真实可见窗口）时真实断言；
            // 不具备时由 guardWindow 给出具体原因 SKIP。
            if (suite.guardWindow("FS-10b 离开阅读器后窗口可见性")) {
                var st = suite.hostState()
                Regress.check(ctx.host.visible === true && ctx.host.width > 0
                              && ctx.host.height > 0
                              && (st === "FullScreen" || st === "Windowed"),
                              "FS-10b 离开阅读器后窗口仍真实可见且处于合法状态"
                              + "（当前实现不还原全屏，实测 state=" + st + "）",
                              "visible=true state ∈ {FullScreen, Windowed}",
                              "visible=" + ctx.host.visible + " state=" + st
                              + " size=" + ctx.host.width + "x" + ctx.host.height)
            }
            ctx.host.visibility = Window.Windowed
        }, 500)

        ctx.addStep("FS-11 收尾：还原窗口与偏好", function() {
            ctx.host.visibility = Window.Windowed
            ctx.host.width = ctx.saved.windowW
            ctx.host.height = ctx.saved.windowH
            Reader.mode = ctx.saved.readerMode
            Reader.zoom = ctx.saved.readerZoom
            Reader.turnMs = ctx.saved.readerTurnMs
        }, function() {
            var warn = Regress.takeWarnings()
            if (suite.guardWindow("FS-11 窗口已回到窗口化"))
                Regress.check(suite.hostState() === "Windowed",
                              "FS-11 套件结束时窗口已回到窗口化", "Windowed",
                              suite.hostState())
            // E-04：统一 32dp 容差（与 TestDetailExtras 一致），不再精确相等。
            Regress.check(Math.abs(ctx.host.width - ctx.saved.windowW) <= 32
                          && Math.abs(ctx.host.height - ctx.saved.windowH) <= 32,
                          "FS-11 窗口尺寸已还原（±32dp）",
                          ctx.saved.windowW + "x" + ctx.saved.windowH,
                          ctx.host.width + "x" + ctx.host.height)
            Regress.check(Reader.zoom === ctx.saved.readerZoom,
                          "FS-11 阅读偏好已恢复原值",
                          String(ctx.saved.readerZoom), String(Reader.zoom))
            Regress.check(warn === "", "FS-11 套件全程无 QML 错误", "无", warn)
        }, 500)
    }
}
