// 冷启动首屏 的回归套件（正常启动路径，不依赖 --page）。
//
// 回归对象：AppShell 曾用 `property var map: ({})` + `Component.onCompleted: map = {...}`，
// 而 StackView.initialItem 在组件 completed 之前求值。initialItem 拿到 undefined，
// 且 var 属性赋值不会重新求值绑定 —— 结果正常启动（无 --page）时 stack.depth=0、
// 没有任何页面，首页永远不加载，直到用户点了某个页签或返回。
// 旧门禁/冒烟每次都会主动 openPage/Nav，把这条路径挡住了。
//
// 本套件在 Regression.start() 的最前面运行：此时还没有任何主动导航，断言的是
// "启动后、无操作时首页自己已经在了，并且首页请求已经入队（离线阻断下由队列日志验证）"。
//
// 运行：jmcomic_qml.exe --regress-suite startup-home
import QtQuick
import JmUi

Item {
    id: suite

    property var ctx: null
    property int loadsBefore: 0
    property int loadsAfter: 0
    property var startupTrace: []

    function findShell(obj, depth) {
        if (!obj || depth > 12)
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

    function findStack(obj, depth) {
        if (!obj || depth > 14)
            return null
        if (obj.depth !== undefined && obj.currentItem !== undefined
                && obj.push !== undefined && obj.pop !== undefined)
            return obj
        var kids = obj.children
        for (var i = 0; kids && i < kids.length; ++i) {
            var found = suite.findStack(kids[i], depth + 1)
            if (found)
                return found
        }
        return null
    }

    function build(ctx) {
        suite.ctx = ctx

        // 因为套件在 Regression.start() 最前面跑，此时 QML 的初始加载与
        // 首个事件循环已经过去：首页若正常，应在首轮就创建好并有 loadCount。
        ctx.addStep("START-01 启动后无操作：页面栈非空", function() {}, function() {
            var item = ctx.host.currentPageItem()
            var shell = suite.findShell(ctx.host, 0)
            var stack = shell ? suite.findStack(shell, 0) : null
            Regress.check(item !== null,
                          "START-01 正常启动后栈顶已有当前页（不需要用户先点页签）",
                          "currentItem!=null", item === null ? "null" : ("pageId=" + item.pageId))
            Regress.check(stack !== null && stack.depth > 0,
                          "START-01 启动后 StackView.depth > 0",
                          "depth>=1", stack === null ? "no stack" : ("depth=" + stack.depth))
            Regress.check(Nav.currentPage === "home",
                          "START-01 启动后当前页是首页（Nav.currentPage=home）",
                          "home", Nav.currentPage)
            Regress.check(Nav.activeTab === "home" && Nav.depth === 0,
                          "START-01 顶层高亮与返回深度正确",
                          "activeTab=home depth=0",
                          "activeTab=" + Nav.activeTab + " depth=" + Nav.depth)
        }, 40)

        ctx.addStep("START-02 启动后无操作：首页自动加载已受理", function() {}, function() {
            var item = ctx.host.currentPageItem()
            suite.loadsAfter = Home.loadCount
            Regress.check(Home.loadCount >= 1,
                          "START-02 Home.loadCount >= 1（PageHome.onCompleted 的 Home.load() 被受理）",
                          ">=1", String(Home.loadCount))
            Regress.check(item !== null && item.pageId === "home",
                          "START-02 当前页实例为 PageHome",
                          "item.pageId=home", item === null ? "null" : ("item.pageId=" + item.pageId))
        }, 40)

        // 预热 /setting 必须排在首页首屏请求之后，且最多排一次：单通道队列里
        // 一个无关的 /setting 请求如果抢在 /promote + /latest 之前，弱网下首页
        // 会长时间停在骨架屏（"不操作就不往下走"的另一个来源）。
        // 这里断言的是真实启动路径：QML 加载后 Main.qml 的 Qt.callLater 自动排入
        // 一次 /setting（不需要测试手动调用），且入队序列里 /promote、/latest 在前。
        ctx.addStep("START-03 预热 /setting 延后且幂等（真实入队序列）", function() {
            suite.loadsBefore = Home.loadCount
            // 取走启动阶段已经发生的入队记录（先不调用 startupWarmup）。
            suite.startupTrace = Regress.takeRequestQueueTrace()
            App.startupWarmup()
            App.startupWarmup()
        }, function() {
            var trace = suite.startupTrace
            var iPromote = trace.indexOf("/promote/")
            var iLatest = trace.indexOf("/latest/")
            var iSetting = trace.indexOf("/setting")
            var settingCount = 0
            for (var i = 0; i < trace.length; ++i) {
                if (trace[i] === "/setting")
                    settingCount += 1
            }
            Regress.check(iPromote >= 0 && iLatest >= 0 && iSetting > iPromote
                          && iSetting > iLatest,
                          "START-03 启动后首屏请求先入队，/setting 预热自动排在其后",
                          "/promote/、/latest/ 先于 /setting（不手动调用）",
                          "启动入队顺序=[" + trace.join(" -> ") + "]")
            Regress.check(settingCount === 1 && App.startupWarmupQueued === true,
                          "START-03 启动预热自动排入且只排一次",
                          "settingCount=1 queued=true",
                          "settingCount=" + settingCount
                          + " queued=" + App.startupWarmupQueued)
            var after = Regress.takeRequestQueueTrace()
            Regress.check(after.length === 0,
                          "START-03 重复调用 startupWarmup() 幂等：不重复入队 /setting",
                          "新入队 0 条", "新入队 [" + after.join(",") + "]")
            Regress.check(Home.loadCount === suite.loadsBefore,
                          "START-03 重复 startupWarmup() 不重复触发首页请求",
                          String(suite.loadsBefore), String(Home.loadCount))
        }, 40)

        // 导航之后仍能回到首页：回归旧的"从别的页签点回首页"路径没被破坏。
        ctx.addStep("START-04 切走再回首页", function() {
            Nav.go("me", {})
        }, function() {
            Regress.check(Nav.currentPage === "me",
                          "START-04 顶层切换可用", "me", Nav.currentPage)
        }, 220)

        ctx.addStep("START-05 回首页", function() {
            Nav.go("home", {})
        }, function() {
            var item = ctx.host.currentPageItem()
            Regress.check(Nav.currentPage === "home" && item !== null && item.pageId === "home",
                          "START-05 点首页后回到 home",
                          "page=home item.pageId=home",
                          "page=" + Nav.currentPage + " item="
                          + (item ? item.pageId : "null"))
        }, 260)
    }
}
