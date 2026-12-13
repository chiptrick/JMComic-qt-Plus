// P3 #38 返回键层级 的回归套件。
//
// 测试目标：
//   1. 有弹层时按返回键：只关弹层，不退页面；
//   2. 无弹层且可返回时：退一级；
//   3. 根页按一次返回键：不退出应用（提示「再按一次返回键退出」）。
//
// 根页只按一次：第二次（2 秒内）会真的退出进程，套件不能自杀。
//
// 运行：jmcomic_qml.exe --regress-suite back-key
import QtQuick
import JmUi

Item {
    id: suite

    property var ctx: null
    property var shellObj: null
    property var dialog: null

    function findShell(obj, depth) {
        if (!obj || depth > 10)
            return null
        if (obj.handleBack !== undefined && obj.openDialogs !== undefined)
            return obj
        var kids = obj.children !== undefined ? obj.children : obj.data
        for (var i = 0; kids && i < kids.length; ++i) {
            var found = suite.findShell(kids[i], depth + 1)
            if (found)
                return found
        }
        return null
    }

    function build(ctx) {
        suite.ctx = ctx

        ctx.addStep("BK-01 定位外壳", function() {
            Regress.blockNetwork()
            Nav.go("settings", {})
            suite.shellObj = suite.findShell(ctx.host, 0)
        }, function() {
            Regress.check(suite.shellObj !== null, "BK-01 找到 AppShell（带 handleBack）",
                          "shellObj!=null", suite.shellObj === null ? "null" : "ok")
            Regress.check(Nav.currentPage === "settings", "BK-01 停在设置页", "settings",
                          Nav.currentPage)
        }, 260)

        ctx.addStep("BK-02 弹层优先关闭", function() {
            var item = ctx.host.currentPageItem()
            var dlgs = ctx.collectDialogs(item, 0)
            suite.dialog = null
            for (var i = 0; i < dlgs.length; ++i) {
                if (dlgs[i].danger) {
                    suite.dialog = dlgs[i]
                    break
                }
            }
            if (suite.dialog)
                suite.dialog.open()
            Regress.check(suite.dialog !== null && suite.dialog.visible === true,
                          "BK-02 危险确认框已打开", "visible=true",
                          suite.dialog === null ? "没找到确认框"
                                                : ("visible=" + suite.dialog.visible))
            suite.openCount = suite.shellObj
                              ? suite.shellObj.openDialogs(item, 0).length
                              : -1
            Regress.check(suite.openCount >= 1,
                          "BK-02 外壳能枚举到打开的弹层", ">=1",
                          String(suite.openCount))
            // 打开后立刻按返回键：弹层必须先关，页面不能动
            if (suite.shellObj)
                suite.shellObj.handleBack()
        }, function() {
            var after = suite.shellObj
                        ? suite.shellObj.openDialogs(ctx.host.currentPageItem(), 0)
                        : []
            var names = []
            for (var k = 0; k < after.length; ++k)
                names.push(String(after[k].title !== undefined ? after[k].title : "?"))
            Regress.check(suite.dialog !== null && suite.dialog.visible === false,
                          "BK-02 返回键先关弹层", "visible=false",
                          suite.dialog === null ? "null"
                                                : ("visible=" + suite.dialog.visible
                                                   + " 仍打开=" + names.join("/")))
            Regress.check(Nav.currentPage === "settings" && Nav.depth === 0,
                          "BK-02 关弹层不退页面", "page=settings depth=0",
                          "page=" + Nav.currentPage + " depth=" + Nav.depth)
        }, 420)

        ctx.addStep("BK-03 无弹层时退一级", function() {
            Nav.push("detail", {})
        }, function() {
            Regress.check(Nav.depth === 1, "BK-03 已压栈", "depth=1",
                          String(Nav.depth))
            if (suite.shellObj)
                suite.shellObj.handleBack()
            Regress.check(Nav.depth === 0 && Nav.currentPage === "settings",
                          "BK-03 返回键退一级", "depth=0 page=settings",
                          "depth=" + Nav.depth + " page=" + Nav.currentPage)
        }, 300)

        ctx.addStep("BK-04 根页按一次不退出", function() {
            suite.lastBack = suite.shellObj ? suite.shellObj.lastBackAt : -1
            if (suite.shellObj)
                suite.shellObj.handleBack()
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Nav.depth === 0 && Nav.currentPage === "settings",
                          "BK-04 根页返回键不退页面", "depth=0 page=settings",
                          "depth=" + Nav.depth + " page=" + Nav.currentPage)
            Regress.check(suite.shellObj !== null
                          && suite.shellObj.lastBackAt > suite.lastBack,
                          "BK-04 记下「再按一次退出」的时间戳", "lastBackAt 已更新",
                          suite.shellObj === null ? "null"
                                               : ("before=" + suite.lastBack
                                                  + " after=" + suite.shellObj.lastBackAt))
            Regress.check(warn === "", "BK-04 无 QML 错误", "无", warn)
        }, 320)

        ctx.addStep("BK-05 收尾", function() {
            if (suite.shellObj)
                suite.shellObj.lastBackAt = 0
            Nav.go("home", {})
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Nav.currentPage === "home", "BK-05 回到首页", "home",
                          Nav.currentPage)
            Regress.check(warn === "", "BK-05 套件全程无 QML 错误", "无", warn)
        }, 260)
    }

    property double lastBack: -1
    property int openCount: -1
}
