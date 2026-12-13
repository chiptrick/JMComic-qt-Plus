// P1-12 全屏阅读（F11 / 菜单）的回归套件。
//
// 测试目标：
//   验证全屏切换的两种入口（F11 真实按键、菜单项调用的 toggleFullscreen()）都能
//   进入与退出全屏，且「已全屏时再切换必须回到窗口化」这条最容易写反的分支是对的；
//   同时验证全屏下页面仍然铺满、无越界，缩放 / 自动滚动等状态不因切换而丢失，
//   以及连续快速切换不会把窗口留在非法状态。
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
//   极端   FS-10 离开阅读器页时窗口仍保持全屏（当前实现不还原，记 SKIP）
//
// 前置条件：
//   * 以门禁方式启动（配置/数据目录已隔离、网络已阻断）：
//       cpp\shell\qmlui\build\jmcomic_qml.exe --regress
//       cpp\shell\qmlui\build\jmcomic_qml.exe --regress-suite reader-fullscreen
//   * 仓库根下存在 docs/testdata/http/*.png（Regress.seedReaderImages 生成夹具）。
//     夹具缺失时整套记 SKIP。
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

    function visibility() {
        return suite.item ? suite.item.Window.visibility : ctx.host.visibility
    }

    function legal(v) {
        return v === Window.Windowed || v === Window.FullScreen
            || v === Window.Maximized || v === Window.Minimized
            || v === Window.AutomaticVisibility || v === Window.Hidden
    }

    function build(ctx) {
        suite.ctx = ctx
        if (Qt.platform.os === "android") {
            Regress.skip("P1-12 全屏阅读套件", "Android 无桌面窗口化/全屏语义")
            return
        }
        suite.dir = Regress.tempDir("fullscreen-pages")
        suite.copied = Regress.seedReaderImages(suite.dir)
        if (suite.copied < 1) {
            Regress.skip("P1-12 全屏阅读套件",
                         "仓库测试图片缺失（docs/testdata/http），夹具无法生成")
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
            Regress.check(ctx.host.visibility === Window.Windowed,
                          "FS-01 初始为窗口化", "Windowed",
                          String(ctx.host.visibility))
            Regress.check(warn === "", "FS-01 打开阅读器无 QML 错误", "无", warn)
        }, 320)

        ctx.addStep("FS-02 F11 进入全屏", function() {
            suite.item.forceActiveFocus()
            Regress.sendKey(Qt.Key_F11, "")
        }, function() {
            Regress.check(suite.visibility() === Window.FullScreen
                          && ctx.host.visibility === Window.FullScreen,
                          "FS-02 F11 真实按键进入全屏", "FullScreen",
                          "page=" + suite.visibility() + " host="
                          + ctx.host.visibility)
        }, 500)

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
            Regress.check(suite.visibility() === Window.Windowed
                          && ctx.host.visibility === Window.Windowed,
                          "FS-04 F11 再按一次回到窗口化", "Windowed",
                          "page=" + suite.visibility() + " host="
                          + ctx.host.visibility)
        }, 500)

        ctx.addStep("FS-05 菜单路径进入全屏", function() {
            suite.item.toggleFullscreen()
        }, function() {
            Regress.check(suite.visibility() === Window.FullScreen,
                          "FS-05 toggleFullscreen() 进入全屏", "FullScreen",
                          String(suite.visibility()))
        }, 500)

        ctx.addStep("FS-05b 菜单路径退出全屏", function() {
            suite.item.toggleFullscreen()
        }, function() {
            Regress.check(suite.visibility() === Window.Windowed,
                          "FS-05b toggleFullscreen() 回到窗口化", "Windowed",
                          String(suite.visibility()))
        }, 500)

        ctx.addStep("FS-06 外部置为全屏", function() {
            ctx.host.visibility = Window.FullScreen
        }, function() {
            Regress.check(ctx.host.visibility === Window.FullScreen,
                          "FS-06 外部把窗口置为全屏", "FullScreen",
                          String(ctx.host.visibility))
        }, 500)

        ctx.addStep("FS-06b 已全屏时再切换回到窗口化", function() {
            suite.item.toggleFullscreen()
        }, function() {
            Regress.check(suite.visibility() === Window.Windowed,
                          "FS-06b 已全屏时切换必须回到窗口化（分支不写反）",
                          "Windowed", String(suite.visibility()))
        }, 500)

        ctx.addStep("FS-07 连续快速切换 20 次", function() {
            suite.beforeCurrent = suite.item.current
            for (var i = 0; i < 20; ++i)
                suite.item.toggleFullscreen()
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(suite.legal(suite.visibility())
                          && suite.legal(ctx.host.visibility),
                          "FS-07 快速切换 20 次后可见性仍是合法取值",
                          "Windowed / FullScreen / Maximized / Minimized 等",
                          "page=" + suite.visibility() + " host="
                          + ctx.host.visibility)
            Regress.check(suite.item.current === suite.beforeCurrent,
                          "FS-07 快速切换不改变当前页",
                          String(suite.beforeCurrent), String(suite.item.current))
            Regress.check(warn === "", "FS-07 快速切换无 QML 错误", "无", warn)
        }, 300)

        ctx.addStep("FS-07b 归一到窗口化", function() {
            ctx.host.visibility = Window.Windowed
        }, function() {
            Regress.check(ctx.host.visibility === Window.Windowed,
                          "FS-07b 显式归一回窗口化", "Windowed",
                          String(ctx.host.visibility))
        }, 500)

        ctx.addStep("FS-08 全屏 + 缩放 + 自动滚动组合", function() {
            suite.item.toggleFullscreen()
            Reader.zoom = 200
            suite.item.autoRunning = true
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(suite.visibility() === Window.FullScreen,
                          "FS-08 组合场景下进入全屏", "FullScreen",
                          String(suite.visibility()))
            Regress.check(Reader.zoom === 200 && suite.item.autoRunning === true
                          && suite.timer !== null && suite.timer.running === true,
                          "FS-08 缩放与自动滚动在切换后仍然生效",
                          "zoom=200 autoRunning=true timer.running=true",
                          "zoom=" + Reader.zoom + " autoRunning="
                          + suite.item.autoRunning + " timer="
                          + (suite.timer === null ? "null" : suite.timer.running))
            Regress.check(warn === "", "FS-08 组合场景无 QML 错误", "无", warn)
        }, 500)

        ctx.addStep("FS-08b 退出组合场景", function() {
            suite.item.autoRunning = false
            Reader.zoom = 100
            suite.item.toggleFullscreen()
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(suite.visibility() === Window.Windowed
                          && Reader.zoom === 100
                          && suite.item.autoRunning === false,
                          "FS-08b 组合场景能干净退出",
                          "Windowed zoom=100 autoRunning=false",
                          "vis=" + suite.visibility() + " zoom=" + Reader.zoom
                          + " autoRunning=" + suite.item.autoRunning)
            Regress.check(warn === "", "FS-08b 退出过程无 QML 错误", "无", warn)
        }, 500)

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
            Regress.check(ctx.host.visibility === Window.FullScreen,
                          "FS-10 离开前处于全屏", "FullScreen",
                          String(ctx.host.visibility))
        }, 500)

        ctx.addStep("FS-10b 离开阅读器页时的窗口可见性", function() {
            Nav.go("home", {})
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.note("离开阅读器页后窗口可见性实测 = " + ctx.host.visibility)
            // 当前实现不还原窗口可见性：这是已知的缺口，门禁不冒充通过。
            Regress.skip("离开阅读器页后自动退出全屏",
                         "实测窗口仍为 " + ctx.host.visibility
                         + "，当前实现不还原可见性（缺口，未验证）")
            ctx.host.visibility = Window.Windowed
            Regress.check(warn === "", "FS-10b 离开阅读器无 QML 错误", "无", warn)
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
            Regress.check(ctx.host.visibility === Window.Windowed,
                          "FS-11 套件结束时窗口已回到窗口化", "Windowed",
                          String(ctx.host.visibility))
            Regress.check(ctx.host.width === ctx.saved.windowW
                          && ctx.host.height === ctx.saved.windowH,
                          "FS-11 窗口尺寸已还原",
                          ctx.saved.windowW + "x" + ctx.saved.windowH,
                          ctx.host.width + "x" + ctx.host.height)
            Regress.check(Reader.zoom === ctx.saved.readerZoom,
                          "FS-11 阅读偏好已恢复原值",
                          String(ctx.saved.readerZoom), String(Reader.zoom))
            Regress.check(warn === "", "FS-11 套件全程无 QML 错误", "无", warn)
        }, 500)
    }
}
