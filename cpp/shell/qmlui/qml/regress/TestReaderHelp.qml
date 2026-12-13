// P1-18 首次进入阅读器的帮助浮层 的回归套件。
//
// 测试目标：
//   1. 首次进入阅读器（Reader.helpShown 为 false）必须弹出帮助浮层；
//   2. 「知道了」只关闭本次浮层，**不落盘**——下次进入还会再提示；
//   3. 「不再提示」关闭浮层并把 reader/helpShown 写进 ui.ini，之后进入不再弹；
//   4. 浮层打开时不能把页面的越界 / QML 错误带进来。
//
// 夹具：Reader.helpShown 是落盘偏好，套件自己显式置 false / true 来构造两种状态，
// 结束时恢复成 true（门禁里其余阅读器套件不想要这个浮层挡住点击）。
//
// 覆盖场景：
//   正常   HP-01 helpShown=false 时进入阅读器 → 浮层可见、两个按钮都在
//   正常   HP-02 点「知道了」→ 浮层关闭且未落盘
//   正常   HP-03 重新进入 → 浮层再次出现
//   正常   HP-04 点「不再提示」→ 浮层关闭且已落盘
//   正常   HP-05 落盘后重新进入 → 浮层不再出现
//   边界   HP-06 浮层打开时浮层自身不越出页面
//   极端   HP-07 连续切换 helpShown 10 次并反复进出阅读器：不崩、无 QML 错误
//
// 前置条件：
//   * 以门禁方式启动（配置/数据目录已隔离、网络已阻断）：
//       cpp\shell\qmlui\build\jmcomic_qml.exe --regress
//       cpp\shell\qmlui\build\jmcomic_qml.exe --regress-suite reader-help
//
// 运行命令：
//   单独跑：jmcomic_qml.exe --regress-suite reader-help
//   整轮跑：jmcomic_qml.exe --regress
import QtQuick
import JmUi

Item {
    id: suite

    property var ctx: null
    property var item: null
    property var overlay: null
    property var okBtn: null
    property var neverBtn: null

    function grab() {
        var item = ctx.host.currentPageItem()
        suite.item = item
        suite.overlay = item ? ctx.findByName(item, "readerHelpOverlay") : null
        suite.okBtn = item ? ctx.findByName(item, "readerHelpOk") : null
        suite.neverBtn = item ? ctx.findByName(item, "readerHelpNever") : null
    }

    function build(ctx) {
        suite.ctx = ctx

        ctx.addStep("HP-01 首次进入弹出帮助浮层", function() {
            Regress.blockNetwork()
            Reader.helpShown = false
            Nav.go("home", {})
            Nav.go("reader", {})
        }, function() {
            var warn = Regress.takeWarnings()
            suite.grab()
            Regress.check(Nav.currentPage === "reader" && suite.item !== null
                          && suite.item.pageId === "reader",
                          "HP-01 进入 reader 页面", "page=reader",
                          "page=" + Nav.currentPage)
            Regress.check(suite.overlay !== null && suite.overlay.visible === true,
                          "HP-01 首次进入时帮助浮层可见", "visible=true",
                          suite.overlay === null ? "找不到浮层"
                                                  : ("visible=" + suite.overlay.visible))
            Regress.check(suite.okBtn !== null && suite.neverBtn !== null,
                          "HP-01 浮层带「知道了」与「不再提示」两个按钮",
                          "两个按钮都存在",
                          "ok=" + (suite.okBtn !== null) + " never="
                          + (suite.neverBtn !== null))
            Regress.check(warn === "", "HP-01 打开浮层无 QML 错误", "无", warn)
        }, 320)

        ctx.addStep("HP-02 点「知道了」只关闭本次", function() {
            suite.grab()
            if (suite.okBtn)
                suite.okBtn.clicked()
        }, function() {
            suite.grab()
            Regress.check(suite.overlay !== null && suite.overlay.visible === false,
                          "HP-02 点「知道了」后浮层关闭", "visible=false",
                          suite.overlay === null ? "null"
                                                  : ("visible=" + suite.overlay.visible))
            Regress.check(Reader.helpShown === false
                          && Regress.iniValue("reader/helpShown") !== "true",
                          "HP-02 「知道了」不落盘（下次还会提示）",
                          "helpShown=false 且 ini 不是 true",
                          "helpShown=" + Reader.helpShown + " ini="
                          + Regress.iniValue("reader/helpShown"))
        }, 200)

        ctx.addStep("HP-03 重新进入再次弹出", function() {
            Nav.go("home", {})
            Nav.go("reader", {})
        }, function() {
            suite.grab()
            Regress.check(suite.overlay !== null && suite.overlay.visible === true,
                          "HP-03 未落盘时重新进入会再次弹出", "visible=true",
                          suite.overlay === null ? "null"
                                                  : ("visible=" + suite.overlay.visible))
        }, 320)

        ctx.addStep("HP-04 点「不再提示」并落盘", function() {
            suite.grab()
            if (suite.neverBtn)
                suite.neverBtn.clicked()
        }, function() {
            suite.grab()
            Regress.check(suite.overlay !== null && suite.overlay.visible === false,
                          "HP-04 点「不再提示」后浮层关闭", "visible=false",
                          suite.overlay === null ? "null"
                                                  : ("visible=" + suite.overlay.visible))
            Regress.check(Reader.helpShown === true,
                          "HP-04 偏好立即生效", "helpShown=true",
                          String(Reader.helpShown))
            Regress.check(Regress.iniValue("reader/helpShown") === "true",
                          "HP-04 落盘到 ui.ini 的 reader/helpShown", "true",
                          Regress.iniValue("reader/helpShown"))
        }, 200)

        ctx.addStep("HP-05 落盘后不再弹出", function() {
            Nav.go("home", {})
            Nav.go("reader", {})
        }, function() {
            var warn = Regress.takeWarnings()
            suite.grab()
            Regress.check(suite.overlay !== null && suite.overlay.visible === false,
                          "HP-05 已选择「不再提示」后进入不再弹浮层", "visible=false",
                          suite.overlay === null ? "null"
                                                  : ("visible=" + suite.overlay.visible))
            Regress.check(warn === "", "HP-05 无 QML 错误", "无", warn)
        }, 320)

        ctx.addStep("HP-06 浮层打开时浮层自身不越界", function() {
            Reader.helpShown = false
            Nav.go("home", {})
            Nav.go("reader", {})
        }, function() {
            suite.grab()
            // 只查浮层子树：整轮门禁里阅读器可能还留着上一套件放大的页图
            // （zoom > 100% 时图片本来就会超出页面），那不是浮层的问题。
            var b = suite.overlay ? Regress.boundsViolations(suite.overlay, 24)
                                  : ({ left: [], right: [], bottom: [] })
            Regress.check(suite.overlay !== null && suite.overlay.visible === true,
                          "HP-06 浮层重新打开", "visible=true",
                          suite.overlay === null ? "null"
                                                  : ("visible=" + suite.overlay.visible))
            Regress.check(b.left.length === 0 && b.right.length === 0
                          && b.bottom.length === 0,
                          "HP-06 浮层及其内容不越出页面",
                          "left/right/bottom 均为空",
                          "left=" + b.left.join(";") + " right=" + b.right.join(";")
                          + " bottom=" + b.bottom.join(";"))
        }, 320)

        ctx.addStep("HP-07 反复切换与进出", function() {
            for (var i = 0; i < 10; ++i) {
                Reader.helpShown = (i % 2 === 0)
                Nav.go("home", {})
                Nav.go("reader", {})
            }
            Reader.helpShown = false
            Nav.go("home", {})
            Nav.go("reader", {})
        }, function() {
            var warn = Regress.takeWarnings()
            suite.grab()
            Regress.check(Nav.currentPage === "reader" && suite.overlay !== null,
                          "HP-07 反复进出后仍在阅读器且浮层对象存在",
                          "page=reader overlay!=null",
                          "page=" + Nav.currentPage + " overlay="
                          + (suite.overlay !== null))
            Regress.check(suite.overlay !== null && suite.overlay.visible === true,
                          "HP-07 最后一次置 false 后浮层可见", "visible=true",
                          suite.overlay === null ? "null"
                                                  : ("visible=" + suite.overlay.visible))
            Regress.check(warn === "", "HP-07 全程无 QML 错误", "无", warn)
        }, 400)

        ctx.addStep("HP-08 收尾：恢复为不再提示", function() {
            Reader.helpShown = true
            Nav.go("home", {})
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Reader.helpShown === true && Nav.currentPage === "home",
                          "HP-08 收尾后 helpShown=true 且回到 home",
                          "helpShown=true page=home",
                          "helpShown=" + Reader.helpShown + " page=" + Nav.currentPage)
            Regress.check(warn === "", "HP-08 套件全程无 QML 错误", "无", warn)
        }, 240)
    }
}
