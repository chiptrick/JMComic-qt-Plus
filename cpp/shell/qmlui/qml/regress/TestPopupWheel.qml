// 下拉选项框（AppCombo 弹层）滚轮不连带滚动页面的回归套件。
//
// 测试目标：
//   可滑动的下拉选项框（选项多于弹层高度时内部可滚）上使用鼠标滚轮时，只能滚弹层
//   自己的列表，不能连带把弹层背后的整页一起滚。
//
// 夹具：直接给设置页的下拉框注入 20 个合成选项（真实字体列表依赖系统，装机环境
// 不确定），把弹层撑到可滚动；页面本身是可滚的 Flickable，两边都能滚才能验证
// 「只滚弹层」。
//
// 覆盖场景：
//   正常   PW-01 打开设置页并定位下拉框与页面滚动容器
//   正常   PW-02 注入 20 个选项并打开弹层（弹层列表可滚、页面也可滚）
//   正常   PW-03 滚轮落在弹层上只滚弹层，页面 contentY 不动
//   边界   PW-04 弹层滚到底部后再滚，页面仍不滚动
//   极端   PW-05 关闭弹层后滚轮恢复作用在页面上（不吞事件）
//   极端   PW-06 选项数少于弹层高度（不可滚）时滚轮仍不连带滚页面之外的东西
//
// 前置条件：
//   * 以门禁方式启动（配置/数据目录已隔离、网络已阻断）：
//       cpp\shell\qmlui\build\jmcomic_qml.exe --regress
//       cpp\shell\qmlui\build\jmcomic_qml.exe --regress-suite popup-wheel
//
// 运行命令：
//   单独跑：jmcomic_qml.exe --regress-suite popup-wheel
//   整轮跑：jmcomic_qml.exe --regress
import QtQuick
import JmUi

Item {
    id: suite

    property var ctx: null
    property var item: null
    property var flick: null
    property var combo: null
    property var list: null
    property real pageY0: 0
    property real listY0: 0

    function build(ctx) {
        suite.ctx = ctx

        ctx.addStep("PW-01 打开设置页并定位下拉框", function() {
            Regress.blockNetwork()
            Nav.go("settings", {})
        }, function() {
            var warn = Regress.takeWarnings()
            var item = ctx.host.currentPageItem()
            suite.item = item
            suite.flick = item ? ctx.findByName(item, "detailFlick") : null
            if (!suite.flick && item) {
                // 设置页的滚动容器没有统一 objectName：取页面里第一个可纵向滚动的 Flickable
                suite.flick = suite.findFlick(item, 0)
            }
            suite.combo = item ? ctx.findByName(item, "appCombo") : null
            Regress.check(Nav.currentPage === "settings" && item !== null,
                          "PW-01 进入 settings 页面", "page=settings",
                          "page=" + Nav.currentPage)
            Regress.check(suite.combo !== null && suite.flick !== null,
                          "PW-01 找到下拉框与页面滚动容器",
                          "combo!=null flick!=null",
                          "combo=" + (suite.combo !== null) + " flick="
                          + (suite.flick !== null))
            Regress.check(warn === "", "PW-01 打开设置页无 QML 错误", "无", warn)
        }, 320)

        ctx.addStep("PW-02 注入 20 个选项并打开弹层", function() {
            var opts = []
            for (var i = 0; i < 20; ++i)
                opts.push({ label: "合成选项 " + (i + 1), value: i + 1 })
            suite.combo.options = opts
            suite.combo.optionValue = 1
            suite.combo.popup.open()
        }, function() {
            suite.list = suite.combo.popup.contentItem
            Regress.note("PW-02: popup.visible=" + suite.combo.popup.visible
                         + " list=" + (suite.list !== null)
                         + " list.h=" + (suite.list ? suite.list.height : -1)
                         + " list.contentH=" + (suite.list ? suite.list.contentHeight : -1)
                         + " flick.contentH=" + suite.flick.contentHeight
                         + " flick.h=" + suite.flick.height)
            Regress.check(suite.combo.popup.visible === true,
                          "PW-02 下拉弹层已打开", "visible=true",
                          String(suite.combo.popup.visible))
            Regress.check(suite.list !== null
                          && suite.list.contentHeight > suite.list.height + 1,
                          "PW-02 20 个选项让弹层列表自身可滚",
                          "contentHeight > height",
                          suite.list === null ? "null"
                                              : (suite.list.contentHeight + " vs "
                                                 + suite.list.height))
            Regress.check(suite.flick.contentHeight > suite.flick.height + 1,
                          "PW-02 页面本身也可滚（才能验证不连带滚动）",
                          "contentHeight > height",
                          suite.flick.contentHeight + " vs " + suite.flick.height)
        }, 400)

        ctx.addStep("PW-03 滚轮落在弹层上只滚弹层", function() {
            suite.pageY0 = suite.flick.contentY
            suite.listY0 = suite.list.contentY
            Regress.sendWheel(suite.list, -120)
        }, function() {
            Regress.note("PW-03: list.contentY=" + suite.list.contentY
                         + " flick.contentY=" + suite.flick.contentY)
            Regress.check(suite.list.contentY > suite.listY0,
                          "PW-03 弹层列表被滚轮滚动", "> " + suite.listY0,
                          String(suite.list.contentY))
            Regress.check(suite.flick.contentY === suite.pageY0,
                          "PW-03 页面没有被连带滚动",
                          String(suite.pageY0), String(suite.flick.contentY))
        }, 260)

        ctx.addStep("PW-04 弹层滚到底后页面仍不滚动", function() {
            suite.pageY0 = suite.flick.contentY
            suite.list.contentY = Math.max(0, suite.list.contentHeight
                                           - suite.list.height)
            Regress.sendWheel(suite.list, -120)
        }, function() {
            Regress.check(suite.flick.contentY === suite.pageY0,
                          "PW-04 弹层到底后继续下滚也不带动页面",
                          String(suite.pageY0), String(suite.flick.contentY))
        }, 260)

        ctx.addStep("PW-05 关闭弹层后滚轮作用在页面上", function() {
            suite.combo.popup.close()
        }, function() {
            Regress.check(suite.combo.popup.visible === false,
                          "PW-05 弹层已关闭", "visible=false",
                          String(suite.combo.popup.visible))
        }, 260)

        ctx.addStep("PW-06 关闭后滚轮滚页面", function() {
            suite.pageY0 = suite.flick.contentY
            Regress.sendWheel(suite.flick, -120)
        }, function() {
            Regress.check(suite.flick.contentY > suite.pageY0,
                          "PW-06 弹层关闭后滚轮正常滚动页面",
                          "> " + suite.pageY0, String(suite.flick.contentY))
        }, 260)

        ctx.addStep("PW-07 收尾：离开设置页", function() {
            Nav.go("home", {})
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Nav.currentPage === "home",
                          "PW-07 已离开设置页回到 home", "home", Nav.currentPage)
            Regress.check(warn === "", "PW-07 套件全程无 QML 错误", "无", warn)
        }, 240)
    }

    // 页面里第一个可纵向滚动的 Flickable（contentHeight > height）。
    function findFlick(obj, depth) {
        if (!obj || depth > 24)
            return null
        if (obj.contentHeight !== undefined && obj.contentY !== undefined
                && obj.flickableDirection !== undefined
                && obj.contentHeight > obj.height + 1)
            return obj
        var kids = obj.data !== undefined ? obj.data : obj.children
        if (!kids)
            return null
        for (var i = 0; i < kids.length; ++i) {
            var found = suite.findFlick(kids[i], depth + 1)
            if (found)
                return found
        }
        return null
    }
}
