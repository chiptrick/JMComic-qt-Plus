// P3 #44 详情页扩展信息 + P3 #38 窄屏单列布局 的回归套件。
//
// 测试目标：
//   1. /album 的点赞 / 浏览 / 评论数 / 价格 / 已购 经真实解析与信号链路
//      （ParseAlbumPayload → JmApi::AlbumReady → DetailVm::HandleAlbumReady）
//      写回并在页面上渲染（不再用 setter 测试缝自证）；
//   2. 清缓存返回删除文件数（没有缓存时返回 0，不假装成功）；
//   3. 窄屏（<600dp）下详情页切单列，且不产生左右溢出。
//
// 运行：jmcomic_qml.exe --regress-suite detail-extras
import QtQuick
import JmUi

Item {
    id: suite

    property var ctx: null

    // /album 明文 JSON 夹具：字段名与真实接口一致（likes / total_views /
    // comment_total / price / purchased / series / liked / series_id）。
    readonly property string albumPayload: '{"id":"deq-album","name":"扩展信息作品","author":"回归测试作者","description":"扩展信息 JSON 夹具","tags":["回归","扩展"],"series":[{"id":"deq-album-ch1","name":"","sort":"1"},{"id":"deq-album-ch2","name":"","sort":"2"},{"id":"deq-album-ch3","name":"","sort":"3"}],"total_photos":24,"likes":12,"total_views":3456,"comment_total":78,"price":20,"purchased":false,"liked":false,"series_id":"0"}'

    function collectTextItems(item, depth, out) {
        if (!item || depth > 16)
            return
        if (typeof item.text === "string" && item.text.length > 0)
            out.push(item)
        var kids = item.children
        if (kids) {
            for (var i = 0; i < kids.length; ++i)
                collectTextItems(kids[i], depth + 1, out)
        }
    }

    function findText(items, predicate) {
        for (var i = 0; i < items.length; ++i) {
            if (predicate(items[i].text))
                return items[i]
        }
        return null
    }

    function hasNumber(text, n) {
        var re = new RegExp("(^|[^0-9])" + n + "([^0-9]|$)")
        return re.test(text)
    }

    function build(ctx) {
        suite.ctx = ctx

        ctx.addStep("DEQ-01 注入扩展信息", function() {
            Regress.blockNetwork()
            Detail.openForFixtureTest("deq-album")
            // 真实链路：JSON 夹具 → JmApi::ParseAlbumPayload → AlbumReady 信号 →
            // DetailVm::Wire → HandleAlbumReady 写回全部字段。
            suite.delivered = Regress.deliverAlbumPayloadForTest(true, "deq-album",
                                                                 suite.albumPayload, "")
        }, function() {
            Regress.check(suite.delivered === true,
                          "DEQ-01 通过 JmApi::AlbumReady 信号投递夹具",
                          "true", String(suite.delivered))
            Regress.check(Detail.albumId === "deq-album" && Detail.title === "扩展信息作品"
                          && Detail.author === "回归测试作者"
                          && Detail.chapters.length === 3,
                          "DEQ-01 真实解析后基础字段写回",
                          "id=deq-album title=扩展信息作品 author=回归测试作者 chapters=3",
                          "id=" + Detail.albumId + " title=" + Detail.title
                          + " author=" + Detail.author
                          + " chapters=" + Detail.chapters.length)
            Regress.check(Detail.likes === 12 && Detail.views === 3456
                          && Detail.commentTotal === 78 && Detail.price === 20
                          && Detail.purchased === false && Detail.liked === false
                          && Detail.loading === false && Detail.error === "",
                          "DEQ-01 扩展信息经 HandleAlbumReady 写回",
                          "likes=12 views=3456 comments=78 price=20 purchased=false loading=false error=''",
                          "likes=" + Detail.likes + " views=" + Detail.views
                          + " comments=" + Detail.commentTotal + " price=" + Detail.price
                          + " purchased=" + Detail.purchased + " liked=" + Detail.liked
                          + " loading=" + Detail.loading + " error='" + Detail.error + "'")
        }, 240)

        ctx.addStep("DEQ-02 详情页渲染扩展信息", function() {
            // 不带 id 进入详情页：PageDetail 的 Component.onCompleted 只在 params.id
            // 非空时重新 open() 清空状态；这里要断言页面把 DEQ-01 经真实信号写回的
            // Detail 状态渲染出来。
            Nav.go("detail", {})
        }, function() {
            var warn = Regress.takeWarnings()
            var item = ctx.host.currentPageItem()
            Regress.check(item !== null && item.pageId === "detail",
                          "DEQ-02 进入详情页", "page=detail",
                          item === null ? "页面为空" : item.pageId)
            // 页面渲染断言：标题/作者来自 JSON 夹具，扩展信息区块可见且四个数字
            // 真的出现在页面文本项里（locale 无关，只看数字与可见性）。
            var texts = []
            suite.collectTextItems(item, 0, texts)
            var title = suite.findText(texts, function(t) { return t === "扩展信息作品" })
            var author = suite.findText(texts, function(t) { return t === "回归测试作者" })
            Regress.check(title !== null && author !== null,
                          "DEQ-02 页面渲染标题与作者", "扩展信息作品 / 回归测试作者",
                          (title ? title.text : "null") + " / "
                          + (author ? author.text : "null"))
            var viewsText = suite.findText(texts, function(t) {
                return suite.hasNumber(t, 3456)
            })
            var flow = viewsText ? viewsText.parent : null
            var siblings = flow && flow.children ? flow.children : []
            var visibleKids = 0
            for (var si = 0; si < siblings.length; ++si) {
                if (siblings[si] && siblings[si].visible === true)
                    visibleKids += 1
            }
            var likesText = suite.findText(siblings, function(t) {
                return suite.hasNumber(t, 12)
            })
            var commentsText = suite.findText(siblings, function(t) {
                return suite.hasNumber(t, 78)
            })
            var priceText = suite.findText(siblings, function(t) {
                return suite.hasNumber(t, 20)
            })
            Regress.check(viewsText !== null && flow !== null && flow.visible === true
                          && siblings.length === 6 && visibleKids === 4
                          && likesText !== null && commentsText !== null && priceText !== null,
                          "DEQ-02 扩展信息区可见并渲染 12/3456/78/20（未购/未赞隐藏）",
                          "扩展区可见 4 项（已购买/已赞隐藏）",
                          "views=" + (viewsText ? viewsText.text : "null")
                          + " flowVisible=" + (flow ? flow.visible : false)
                          + " siblings=" + siblings.length + " visibleKids=" + visibleKids
                          + " likes=" + (likesText ? likesText.text : "null")
                          + " comments=" + (commentsText ? commentsText.text : "null")
                          + " price=" + (priceText ? priceText.text : "null"))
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

    property bool delivered: false
    property int cleared: -1
    property int savedW: 0
    property int savedH: 0
}
