// P1-10 滚轮翻页 / 双指缩放 / 双击缩放 的回归套件。
//
// 测试目标：
//   验证三条输入通路都真的接上了：滚轮（WheelHandler）、双指（PinchHandler）、
//   双击（TapHandler.onDoubleTapped），以及键盘 +/-/0 的缩放路径。
//   滚轮 / 双击 / 按键用真实事件注入（Regress.sendWheel / sendTap / sendKey 直接把
//   事件发给 QQuickWindow，走与真实设备完全相同的命中测试与派发链），因此覆盖的是
//   「handler 有没有接上」这一层，而不只是被抽出来的函数。
//
//   双指是例外：QQuickWindow 覆写了 key / mouse / wheel 入口，但没有覆写 touchEvent，
//   合成触摸事件进不了派发链——本机实测窗口确实收到了 TouchBegin（handled=true、
//   2 个点），但 PinchHandler 始终没有激活。真实触摸点也无法产生 scale=0 / 负数 /
//   NaN 这类取值。所以双指分两层验证：
//     * 接线：PinchHandler 存在、target=null（不改滚动），并直接调用它的
//       onScaleChanged 处理函数，确认它确实接到 applyPinch；
//     * 数值：pinchBegin() + applyPinch() 覆盖正常 / 边界 / 极端取值——这两个函数
//       就是 PinchHandler 的 onActiveChanged / onScaleChanged 调用的那一组。
//
// 覆盖场景：
//   正常   ZM-01 翻页模式打开，滚轮/双指/点击 handler 接线正确
//   正常   ZM-02 滚轮向下翻到下一页（真实滚轮事件）
//   正常   ZM-03 滚轮向上翻回上一页
//   正常   ZM-09 双指放大 1.5 倍并落盘、图片按比例跟随（分步推进，模拟真实手势）
//   正常   ZM-09b PinchHandler.onScaleChanged 确实接到 applyPinch
//   正常   ZM-12 缩放基准是手势起点而非中途结果
//   正常   ZM-14 单击只切工具条、不改缩放（真实点击）
//   正常   ZM-14b 真实双击在 100% 时放大到 200%
//   正常   ZM-15 再双击回到双击前的倍数
//   正常   ZM-18 键盘 + / - / 0 缩放（真实按键）
//   边界   ZM-04 首页向上滚不越界
//   边界   ZM-05 末页向下滚不越界
//   边界   ZM-06 angleDelta.y=0 不接管、不翻页
//   边界   ZM-10 双指夹紧到上限 500%
//   边界   ZM-11 双指夹紧到下限 20%
//   极端   ZM-07 超大 delta 一次事件仍只翻一页（不按 delta 连翻）
//   极端   ZM-08 滚动模式下滚轮 handler 关闭、不翻页
//   极端   ZM-13 scale 为 0 / 负数 / NaN / 1e9 / 1e-9 时结果仍落在 20%~500%
//   极端   ZM-16 手势基准被污染（0 / 9999）时双击还原仍被夹紧
//   极端   ZM-17 同一 scale 重复应用幂等
//
// 前置条件：
//   * 以门禁方式启动（配置/数据目录已隔离、网络已阻断）：
//       cpp\shell\qmlui\build\jmcomic_qml.exe --regress
//       cpp\shell\qmlui\build\jmcomic_qml.exe --regress-suite reader-zoom
//   * 仓库根下存在 docs/testdata/http/*.png（Regress.seedReaderImages 生成夹具）。
//     夹具缺失时整套记 SKIP。
//
// 运行命令：
//   单独跑：jmcomic_qml.exe --regress-suite reader-zoom
//   整轮跑：jmcomic_qml.exe --regress
import QtQuick
import JmUi

Item {
    id: suite

    property var ctx: null
    property var item: null
    property var wheel: null
    property var pinch: null
    property var tapPage: null
    property var tapScroll: null
    property var img: null

    property string dir: ""
    property int copied: -1
    property int before: -1
    property var got: ({})

    // 双击的第二次点击：与第一次相隔 120ms，落在双击判定窗口内。
    Timer {
        id: secondTap
        interval: 120
        repeat: false
        onTriggered: {
            if (suite.item)
                Regress.sendTap(suite.item, 0.5, 0.5)
        }
    }

    function build(ctx) {
        suite.ctx = ctx
        suite.dir = Regress.tempDir("zoom-pages")
        suite.copied = Regress.seedReaderImages(suite.dir)
        if (suite.copied < 1) {
            Regress.skip("P1-10 滚轮 / 双指 / 双击缩放套件",
                         "仓库测试图片缺失（docs/testdata/http），夹具无法生成")
            return
        }

        ctx.addStep("ZM-01 打开阅读器并检查 handler 接线", function() {
            Regress.blockNetwork()
            Reader.mode = 1
            Reader.zoom = 100
            Nav.go("reader", { localDir: suite.dir })
        }, function() {
            var item = ctx.host.currentPageItem()
            var warn = Regress.takeWarnings()
            suite.item = item
            suite.wheel = item ? ctx.findByName(item, "wheelHandler") : null
            suite.pinch = item ? ctx.findByName(item, "pinchHandler") : null
            suite.tapPage = item ? ctx.findByName(item, "tapHandlerPage") : null
            suite.tapScroll = item ? ctx.findByName(item, "tapHandlerScroll") : null
            suite.img = item ? ctx.findByName(item, "readerImage") : null
            Regress.check(Nav.currentPage === "reader" && item !== null
                          && item.pageId === "reader",
                          "ZM-01 进入 reader 页面", "page=reader",
                          "page=" + Nav.currentPage)
            Regress.check(Reader.pages.length === suite.copied && item.scrollMode === false,
                          "ZM-01 翻页模式且页数与夹具一致",
                          suite.copied + " / scrollMode=false",
                          Reader.pages.length + " / scrollMode=" + item.scrollMode)
            Regress.check(suite.wheel !== null && suite.wheel.enabled === true
                          && suite.wheel.target === null,
                          "ZM-01 翻页模式下滚轮 handler 启用且不接管滚动",
                          "enabled=true target=null",
                          suite.wheel === null ? "null"
                                               : ("enabled=" + suite.wheel.enabled
                                                  + " target=" + suite.wheel.target))
            Regress.check(suite.pinch !== null && suite.pinch.target === null,
                          "ZM-01 双指 handler 存在且只改缩放（target=null）",
                          "target=null",
                          suite.pinch === null ? "null" : String(suite.pinch.target))
            Regress.check(suite.tapPage !== null && suite.tapPage.enabled === true
                          && suite.tapScroll !== null && suite.tapScroll.enabled === false,
                          "ZM-01 点击分区 handler 按模式二选一",
                          "page=true scroll=false",
                          "page=" + (suite.tapPage ? suite.tapPage.enabled : "null")
                          + " scroll=" + (suite.tapScroll ? suite.tapScroll.enabled : "null"))
            Regress.check(suite.img !== null && Math.abs(suite.img.width
                                                         - suite.img.parent.width) < 1,
                          "ZM-01 100% 时图片与容器等宽",
                          String(suite.img === null ? "-" : suite.img.parent.width),
                          String(suite.img === null ? "-" : suite.img.width))
            Regress.check(warn === "", "ZM-01 打开阅读器无 QML 错误", "无", warn)
        }, 320)

        ctx.addStep("ZM-02 滚轮向下翻到下一页", function() {
            suite.item.current = 0
            suite.before = suite.item.current
            Regress.sendWheel(suite.item, -120)
        }, function() {
            Regress.check(suite.item.current === 1,
                          "ZM-02 滚轮向下（angleDelta.y<0）翻到下一页", "1",
                          String(suite.item.current))
        }, 120)

        ctx.addStep("ZM-03 滚轮向上翻回上一页", function() {
            Regress.sendWheel(suite.item, 120)
        }, function() {
            Regress.check(suite.item.current === 0,
                          "ZM-03 滚轮向上（angleDelta.y>0）翻回上一页", "0",
                          String(suite.item.current))
        }, 120)

        ctx.addStep("ZM-04 首页向上滚不越界", function() {
            Regress.sendWheel(suite.item, 120)
        }, function() {
            Regress.check(suite.item.current === 0,
                          "ZM-04 首页继续向上滚不越界", "0",
                          String(suite.item.current))
        }, 120)

        ctx.addStep("ZM-05 末页向下滚不越界", function() {
            suite.item.current = Reader.pages.length - 1
            suite.before = suite.item.current
            Regress.sendWheel(suite.item, -120)
        }, function() {
            Regress.check(suite.item.current === suite.before,
                          "ZM-05 末页继续向下滚不越界",
                          String(suite.before), String(suite.item.current))
        }, 160)

        ctx.addStep("ZM-06 angleDelta.y=0 不翻页", function() {
            suite.item.current = 1
            Regress.sendWheel(suite.item, 0)
        }, function() {
            Regress.check(suite.item.current === 1,
                          "ZM-06 纵向增量为 0 时不接管也不翻页", "1",
                          String(suite.item.current))
        }, 120)

        ctx.addStep("ZM-07 超大增量一次事件只翻一页", function() {
            suite.item.current = 0
            Regress.sendWheel(suite.item, -999999)
        }, function() {
            Regress.check(suite.item.current === 1,
                          "ZM-07 一次滚轮事件只翻一页（不按增量连翻）", "1",
                          String(suite.item.current))
        }, 120)

        ctx.addStep("ZM-08 滚动模式下滚轮不接管", function() {
            suite.item.current = 0
            Reader.mode = 0
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(suite.wheel.enabled === false,
                          "ZM-08 滚动模式下滚轮 handler 关闭（交给 ListView）",
                          "enabled=false", String(suite.wheel.enabled))
            Regress.check(suite.item.current === 0,
                          "ZM-08 切到滚动模式不翻页", "0",
                          String(suite.item.current))
            Regress.check(warn === "", "ZM-08 模式切换无 QML 错误", "无", warn)
        }, 160)

        ctx.addStep("ZM-09 双指放大 1.5 倍", function() {
            Reader.mode = 1
            Reader.zoom = 100
            suite.item.current = 0
            suite.item.pinchBegin()
            suite.item.applyPinch(1.1)
            suite.item.applyPinch(1.3)
            suite.item.applyPinch(1.5)
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Reader.zoom === 150,
                          "ZM-09 手势分步推进后落在 150%", "150",
                          String(Reader.zoom))
            Regress.check(Regress.iniValue("reader/zoom") === "150",
                          "ZM-09 缩放落盘到 ui.ini", "150",
                          Regress.iniValue("reader/zoom"))
            Regress.check(suite.img !== null && Math.abs(suite.img.width
                                                         - suite.img.parent.width * 1.5) < 1,
                          "ZM-09 图片按比例跟随缩放",
                          suite.img === null ? "-" : String(suite.img.parent.width * 1.5),
                          suite.img === null ? "-" : String(suite.img.width))
            Regress.check(warn === "", "ZM-09 捏合过程无 QML 错误", "无", warn)
        }, 200)

        ctx.addStep("ZM-09b PinchHandler 接到 applyPinch", function() {
            Reader.zoom = 137
            suite.item.pinchBegin()
            // 把当前倍数改掉：只有处理函数真的调用 applyPinch，才会按手势基准重算。
            Reader.zoom = 50
            suite.got.emitted = Regress.emitScaleSignal(suite.pinch, 0)
            suite.got.afterHandler = Reader.zoom
            suite.got.handlerScale = suite.pinch.scale
        }, function() {
            Regress.check(suite.got.emitted === true,
                          "ZM-09b scaleChanged 信号能触发 QML 处理函数", "true",
                          String(suite.got.emitted))
            Regress.check(suite.got.afterHandler === 137,
                          "ZM-09b 处理函数确实按手势基准（137% × scale）重算倍数",
                          "137",
                          "zoom=" + suite.got.afterHandler + " handler.scale="
                          + suite.got.handlerScale)
        }, 120)

        ctx.addStep("ZM-10 双指夹紧到上限", function() {
            Reader.zoom = 100
            suite.item.pinchBegin()
            suite.item.applyPinch(10)
        }, function() {
            Regress.check(Reader.zoom === 500,
                          "ZM-10 捏合到 10 倍被夹紧到 500%", "500",
                          String(Reader.zoom))
            Regress.check(Regress.iniValue("reader/zoom") === "500",
                          "ZM-10 夹紧后的值落盘", "500",
                          Regress.iniValue("reader/zoom"))
        }, 160)

        ctx.addStep("ZM-11 双指夹紧到下限", function() {
            Reader.zoom = 100
            suite.item.pinchBegin()
            suite.item.applyPinch(0.1)
        }, function() {
            Regress.check(Reader.zoom === 20,
                          "ZM-11 捏合到 0.1 倍被夹紧到 20%", "20",
                          String(Reader.zoom))
        }, 160)

        ctx.addStep("ZM-12 缩放基准是手势起点", function() {
            Reader.zoom = 200
            suite.item.pinchBegin()
            suite.item.applyPinch(1.5)
        }, function() {
            Regress.check(Reader.zoom === 300,
                          "ZM-12 手势起点 200% × 1.5 = 300%（不是从中途结果累乘）",
                          "300", String(Reader.zoom))
        }, 160)

        ctx.addStep("ZM-13 极端 scale 仍落在合法区间", function() {
            Reader.zoom = 100
            suite.item.pinchBegin()
            suite.item.applyPinch(0)
            suite.got.zero = Reader.zoom

            Reader.zoom = 100
            suite.item.pinchBegin()
            suite.item.applyPinch(-1)
            suite.got.negative = Reader.zoom

            Reader.zoom = 100
            suite.item.pinchBegin()
            suite.item.applyPinch(1e9)
            suite.got.huge = Reader.zoom

            Reader.zoom = 100
            suite.item.pinchBegin()
            suite.item.applyPinch(1e-9)
            suite.got.tiny = Reader.zoom

            Reader.zoom = 100
            suite.item.pinchBegin()
            suite.item.applyPinch(NaN)
            suite.got.nan = Reader.zoom
        }, function() {
            var g = suite.got
            var warn = Regress.takeWarnings()
            Regress.check(g.zero === 20 && g.negative === 20 && g.tiny === 20,
                          "ZM-13 scale 为 0 / 负数 / 极小值时夹紧到 20%",
                          "20 / 20 / 20",
                          g.zero + " / " + g.negative + " / " + g.tiny)
            Regress.check(g.huge === 500,
                          "ZM-13 scale 为 1e9 时夹紧到 500%", "500", String(g.huge))
            Regress.check(!isNaN(g.nan) && g.nan >= 20 && g.nan <= 500,
                          "ZM-13 scale 为 NaN 时不产生非法倍数",
                          "20..500 的整数",
                          "zoom=" + g.nan + " isNaN=" + isNaN(g.nan))
            Regress.check(warn === "", "ZM-13 极端取值无 QML 错误", "无", warn)
        }, 120)

        ctx.addStep("ZM-14 单击只切工具条", function() {
            Reader.zoom = 100
            suite.item.zoomBeforeDoubleTap = 100
            suite.item.chrome = true
            Regress.sendTap(suite.item, 0.5, 0.5)
        }, function() {
            Regress.check(Reader.zoom === 100,
                          "ZM-14 单击不改变缩放倍数", "100",
                          String(Reader.zoom))
            Regress.check(suite.item.chrome === false,
                          "ZM-14 单击中间分区切换工具条显隐", "chrome=false",
                          String(suite.item.chrome))
        }, 700)

        ctx.addStep("ZM-14b 真实双击放大", function() {
            Regress.sendTap(suite.item, 0.5, 0.5)
            secondTap.restart()
        }, function() {
            Regress.check(Reader.zoom === 200,
                          "ZM-14b 双击在 100% 时放大到 200%", "200",
                          String(Reader.zoom))
        }, 700)

        ctx.addStep("ZM-15 再双击还原", function() {
            Regress.sendTap(suite.item, 0.5, 0.5)
            secondTap.restart()
        }, function() {
            Regress.check(Reader.zoom === 100,
                          "ZM-15 再双击回到双击前的倍数", "100",
                          String(Reader.zoom))
        }, 700)

        ctx.addStep("ZM-16 手势基准被污染时还原仍被夹紧", function() {
            suite.item.zoomBeforeDoubleTap = 0
            Reader.zoom = 200
            suite.item.toggleDoubleTapZoom()
            suite.got.low = Reader.zoom

            suite.item.zoomBeforeDoubleTap = 9999
            Reader.zoom = 200
            suite.item.toggleDoubleTapZoom()
            suite.got.high = Reader.zoom

            suite.item.zoomBeforeDoubleTap = 100
            Reader.zoom = 100
            suite.item.toggleDoubleTapZoom()
            suite.got.fresh = Reader.zoom
        }, function() {
            var g = suite.got
            Regress.check(g.low === 20,
                          "ZM-16 基准为 0 时还原被夹紧到 20%", "20", String(g.low))
            Regress.check(g.high === 500,
                          "ZM-16 基准为 9999 时还原被夹紧到 500%", "500", String(g.high))
            Regress.check(g.fresh === 200,
                          "ZM-16 倍数为 100% 时双击是「放大」而不是「还原」", "200",
                          String(g.fresh))
        }, 120)

        ctx.addStep("ZM-17 同一 scale 重复应用幂等", function() {
            Reader.zoom = 100
            suite.item.pinchBegin()
            suite.item.applyPinch(1.5)
            suite.item.applyPinch(1.5)
            suite.item.applyPinch(1.5)
        }, function() {
            Regress.check(Reader.zoom === 150,
                          "ZM-17 同一 scale 重复应用仍以手势起点为基准", "150",
                          String(Reader.zoom))
        }, 120)

        ctx.addStep("ZM-18 键盘缩放", function() {
            suite.item.forceActiveFocus()
            Reader.zoom = 100
            Regress.sendKey(Qt.Key_Plus, "+")
            suite.got.plus = Reader.zoom
            Regress.sendKey(Qt.Key_Minus, "-")
            suite.got.minus = Reader.zoom
            Reader.zoom = 500
            Regress.sendKey(Qt.Key_Plus, "+")
            suite.got.plusMax = Reader.zoom
            Reader.zoom = 20
            Regress.sendKey(Qt.Key_Minus, "-")
            suite.got.minusMin = Reader.zoom
            Regress.sendKey(Qt.Key_0, "0")
            suite.got.zero = Reader.zoom
        }, function() {
            var g = suite.got
            Regress.check(g.plus === 125 && g.minus === 100,
                          "ZM-18 + / - 各走 25%", "125 / 100",
                          g.plus + " / " + g.minus)
            Regress.check(g.plusMax === 500 && g.minusMin === 20,
                          "ZM-18 键盘缩放同样夹紧在 20%~500%", "500 / 20",
                          g.plusMax + " / " + g.minusMin)
            Regress.check(g.zero === 100,
                          "ZM-18 按 0 恢复原尺寸", "100", String(g.zero))
        }, 120)

        ctx.addStep("ZM-19 缩放落盘与读回一致", function() {
            Reader.zoom = 137
        }, function() {
            Regress.check(Regress.iniValue("reader/zoom") === "137"
                          && Reader.zoom === 137,
                          "ZM-19 缩放写入 ui.ini 且能读回", "137",
                          "ini=" + Regress.iniValue("reader/zoom")
                          + " zoom=" + Reader.zoom)
        }, 80)

        ctx.addStep("ZM-20 收尾：离开阅读器并恢复偏好", function() {
            Reader.close()
            Nav.go("home", {})
            Reader.mode = ctx.saved.readerMode
            Reader.zoom = ctx.saved.readerZoom
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Nav.currentPage === "home",
                          "ZM-20 已离开阅读器回到 home", "home", Nav.currentPage)
            Regress.check(Reader.zoom === ctx.saved.readerZoom,
                          "ZM-20 缩放已恢复原值",
                          String(ctx.saved.readerZoom), String(Reader.zoom))
            Regress.check(warn === "", "ZM-20 套件全程无 QML 错误", "无", warn)
        }, 200)
    }
}
