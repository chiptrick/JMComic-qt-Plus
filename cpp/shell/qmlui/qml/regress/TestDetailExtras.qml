// P3 #44 详情页扩展信息 + P3 #38 窄屏单列布局 的回归套件。
//
// 测试目标：
//   1. /album 的点赞 / 浏览 / 评论数 / 价格 / 已购 能读回并在页面上生效；
//   2. 清缓存返回删除文件数（没有缓存时返回 0，不假装成功）；
//   3. 窄屏（<600dp）下详情页切单列，且不产生左右溢出。
//
// 运行：jmcomic_qml.exe --regress-suite detail-extras
import QtQuick
import JmUi

Item {
    id: suite

    property var ctx: null

    function build(ctx) {
        suite.ctx = ctx

        ctx.addStep("DEQ-01 注入扩展信息", function() {
            Regress.blockNetwork()
            Detail.open("deq-album")
            Detail.simulateAlbumChaptersForTest("deq-album", "扩展信息作品", 3)
            Detail.simulateAlbumExtrasForTest(12, 3456, 78, 20, false)
        }, function() {
            Regress.check(Detail.likes === 12 && Detail.views === 3456
                          && Detail.commentTotal === 78 && Detail.price === 20
                          && Detail.purchased === false,
                          "DEQ-01 扩展信息写回",
                          "likes=12 views=3456 comments=78 price=20 purchased=false",
                          "likes=" + Detail.likes + " views=" + Detail.views
                          + " comments=" + Detail.commentTotal + " price=" + Detail.price
                          + " purchased=" + Detail.purchased)
        }, 240)

        ctx.addStep("DEQ-02 详情页渲染扩展信息", function() {
            Nav.go("detail", { id: "deq-album" })
        }, function() {
            var warn = Regress.takeWarnings()
            var item = ctx.host.currentPageItem()
            Regress.check(item !== null && item.pageId === "detail",
                          "DEQ-02 进入详情页", "page=detail",
                          item === null ? "页面为空" : item.pageId)
            Regress.check(warn === "", "DEQ-02 详情页无 QML 错误", "无", warn)
        }, 320)

        ctx.addStep("DEQ-03 清缓存", function() {
            suite.cleared = Detail.clearCache()
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(suite.cleared >= 0, "DEQ-03 清缓存返回删除文件数", ">=0",
                          String(suite.cleared))
            Regress.check(warn === "", "DEQ-03 无 QML 错误", "无", warn)
        }, 240)

        ctx.addStep("DEQ-04 窄屏单列布局", function() {
            suite.savedW = ctx.host.width
            suite.savedH = ctx.host.height
            ctx.host.width = 400
            ctx.host.height = 800
        }, function() {
            var item = ctx.host.currentPageItem()
            var b = item ? Regress.boundsViolations(item, 24)
                         : ({ left: [], right: [], bottom: [] })
            var warn = Regress.takeWarnings()
            Regress.check(item !== null && item.narrow === true,
                          "DEQ-04 400dp 下详情页判定为窄屏", "narrow=true",
                          item === null ? "页面为空" : ("narrow=" + item.narrow))
            Regress.check(b.left.length === 0 && b.right.length === 0,
                          "DEQ-04 窄屏下无左右溢出", "left/right 均为空",
                          "left=" + b.left.join(";") + " right=" + b.right.join(";"))
            Regress.check(warn === "", "DEQ-04 无 QML 错误", "无", warn)
        }, 500)

        ctx.addStep("DEQ-05 收尾恢复窗口", function() {
            ctx.host.width = suite.savedW
            ctx.host.height = suite.savedH
            Nav.go("home", {})
        }, function() {
            var warn = Regress.takeWarnings()
            // 系统可能按屏幕工作区/最小窗口尺寸夹紧，允许 32dp 误差。
            Regress.check(Math.abs(ctx.host.width - suite.savedW) <= 32,
                          "DEQ-05 窗口尺寸已恢复", String(suite.savedW),
                          String(ctx.host.width))
            Regress.check(warn === "", "DEQ-05 套件全程无 QML 错误", "无", warn)
        }, 320)
    }

    property int cleared: -1
    property int savedW: 0
    property int savedH: 0
}
