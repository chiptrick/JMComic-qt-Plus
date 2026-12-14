// 详情页多章节：布局不覆盖 + 滚轮不连带滚页面 的回归套件。
//
// 测试目标：
//   1. 多章节作品的章节网格必须排在简介 / 章节标题之后，操作按钮必须排在网格之后，
//      任何一项都不能盖在另一项上面（回归缺陷：章节网格盖住详情正文与操作按钮）。
//   2. 鼠标滚轮落在可滑动的章节网格上时，只能滚网格，不能连带滚动整页
//      （回归缺陷：滚轮滚二级选项框时整页跟着滚）。
//   3. 章节数量的边界（0 / 1 / 超多）下布局仍然成立。
//
// 夹具：Detail.simulateAlbumChaptersForTest() 直接注入合成作品，不发任何网络请求
// （open() 会发请求，离线失败的响应会把注入的数据盖掉，所以详情页用无参打开）。
//
// 覆盖场景：
//   正常   DT-01 打开详情页并注入 120 话
//   正常   DT-02 网格在简介与章节标题之后、按钮在网格之后（互不覆盖）
//   正常   DT-03 网格高度封顶且内部可滚
//   正常   DT-04 滚轮落在网格上只滚网格，页面 contentY 不动
//   边界   DT-05 0 话：网格高度为 0、不占位、不报错
//   边界   DT-06 1 话：网格只占一行高度
//   极端   DT-07 300 话：高度仍封顶、布局仍不覆盖、滚轮仍只滚网格
//   极端   DT-08 网格滚到顶部 / 底部边界时页面仍不被连带滚动
//   正常   CT-01 接口 name 为空（最常见形态）：卡片显示「第 N 话」，不再空白
//   正常   CT-02 接口 name 有值：显示「第 N 话 名称」
//   边界   CT-03 name 自带「第N话」：不重复拼接成「第 1 话 第1话」
//   极端   CT-04 name 只有空白字符：按空处理
//   正常   CT-05 卡片文字与 Detail.chapters[i].title 同源（VM 与 UI 不各拼各的）
//
// 前置条件：
//   * 以门禁方式启动（配置/数据目录已隔离、网络已阻断）：
//       cpp\shell\qmlui\build\jmcomic_qml.exe --regress
//       cpp\shell\qmlui\build\jmcomic_qml.exe --regress-suite detail-chapters
//
// 运行命令：
//   单独跑：jmcomic_qml.exe --regress-suite detail-chapters
//   整轮跑：jmcomic_qml.exe --regress
import QtQuick
import JmUi

Item {
    id: suite

    property var ctx: null
    property var item: null
    property var flick: null
    property var body: null
    property var desc: null
    property var header: null
    property var grid: null
    property var actions: null

    property real pageY0: 0
    property real gridY0: 0

    function grab() {
        var item = ctx.host.currentPageItem()
        suite.item = item
        suite.flick = item ? ctx.findByName(item, "detailFlick") : null
        suite.body = item ? ctx.findByName(item, "detailBody") : null
        suite.desc = item ? ctx.findByName(item, "detailDescription") : null
        suite.header = item ? ctx.findByName(item, "detailChapterHeader") : null
        suite.grid = item ? ctx.findByName(item, "chapterGrid") : null
        suite.actions = item ? ctx.findByName(item, "detailActions") : null
    }

    // 章节网格被包在一个普通 Item 里（滚动条用了 anchors.fill，不能直接放进
    // Column），所以它的 y 是相对包装盒的；统一换算到 Column 坐标系再比较。
    function yIn(node) {
        return node && suite.body ? node.mapToItem(suite.body, 0, 0).y : -1
    }

    function bottomIn(node) {
        return node && suite.body ? suite.yIn(node) + node.height : -1
    }

    function layoutOk() {
        if (!suite.grid || !suite.actions || !suite.header || !suite.desc)
            return false
        return suite.yIn(suite.grid) >= suite.bottomIn(suite.header) - 0.5
            && suite.yIn(suite.actions) >= suite.bottomIn(suite.grid) - 0.5
            && suite.yIn(suite.grid) >= suite.bottomIn(suite.desc) - 0.5
    }

    function dump(tag) {
        if (!suite.grid || !suite.actions || !suite.header || !suite.desc)
            return tag + ": 对象缺失"
        return tag + ": desc.y=" + suite.yIn(suite.desc).toFixed(1)
            + " desc.h=" + suite.desc.height.toFixed(1)
            + " header.y=" + suite.yIn(suite.header).toFixed(1)
            + " header.h=" + suite.header.height.toFixed(1)
            + " grid.y=" + suite.yIn(suite.grid).toFixed(1)
            + " grid.h=" + suite.grid.height.toFixed(1)
            + " grid.contentH=" + suite.grid.contentHeight.toFixed(1)
            + " actions.y=" + suite.yIn(suite.actions).toFixed(1)
            + " body.implicitH=" + suite.body.implicitHeight.toFixed(1)
            + " flick.contentH=" + suite.flick.contentHeight.toFixed(1)
    }

    // 把页面滚到章节网格进入视口的位置（网格在简介之后，默认在屏幕外）。
    function revealGrid() {
        var top = suite.yIn(suite.grid)
        suite.flick.contentY = Math.max(0, Math.min(top - 40,
                                                   suite.flick.contentHeight
                                                   - suite.flick.height))
    }

    // 章节卡片上真正渲染出来的文字（delegate 里的 AppText）。
    function cardTexts() {
        var out = []
        if (!suite.grid)
            return out
        var all = ctx.findAllByName(suite.grid, "chapterTitle", 0)
        for (var i = 0; i < all.length; ++i)
            out.push(String(all[i].text))
        return out
    }

    function build(ctx) {
        suite.ctx = ctx

        ctx.addStep("DT-01 打开详情页并注入 120 话", function() {
            Regress.blockNetwork()
            Nav.go("detail", {})
        }, function() {
            var warn = Regress.takeWarnings()
            suite.grab()
            Detail.simulateAlbumChaptersForTest("regress-multi", "多章节回归作品", 120)
            Regress.check(Nav.currentPage === "detail" && suite.item !== null
                          && suite.item.pageId === "detail",
                          "DT-01 进入 detail 页面", "page=detail",
                          "page=" + Nav.currentPage)
            Regress.check(suite.grid !== null && suite.actions !== null
                          && suite.header !== null && suite.desc !== null
                          && suite.flick !== null,
                          "DT-01 详情页关键节点都能定位",
                          "flick/body/desc/header/grid/actions 全部非空",
                          "grid=" + (suite.grid !== null) + " actions="
                          + (suite.actions !== null))
            Regress.check(warn === "", "DT-01 打开详情页无 QML 错误", "无", warn)
        }, 320)

        ctx.addStep("DT-02 多章节布局互不覆盖", function() {
            suite.grab()
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.note(suite.dump("DT-02"))
            Regress.check(Detail.chapters.length === 120,
                          "DT-02 注入 120 话生效", "120",
                          String(Detail.chapters.length))
            Regress.check(suite.yIn(suite.grid) >= suite.bottomIn(suite.header) - 0.5,
                          "DT-02 章节网格排在章节标题之后（不盖住标题）",
                          "grid.y >= header 底",
                          "grid.y=" + suite.yIn(suite.grid).toFixed(1) + " header 底="
                          + suite.bottomIn(suite.header).toFixed(1))
            Regress.check(suite.yIn(suite.actions) >= suite.bottomIn(suite.grid) - 0.5,
                          "DT-02 操作按钮排在章节网格之后（不被网格盖住）",
                          "actions.y >= grid 底",
                          "actions.y=" + suite.yIn(suite.actions).toFixed(1)
                          + " grid 底=" + suite.bottomIn(suite.grid).toFixed(1))
            Regress.check(suite.yIn(suite.grid) >= suite.bottomIn(suite.desc) - 0.5,
                          "DT-02 章节网格不盖住简介正文",
                          "grid.y >= desc 底",
                          "grid.y=" + suite.yIn(suite.grid).toFixed(1) + " desc 底="
                          + suite.bottomIn(suite.desc).toFixed(1))
            Regress.check(warn === "", "DT-02 布局无 QML 错误", "无", warn)
        }, 400)

        ctx.addStep("DT-03 网格高度封顶且内外都可滚", function() {
            suite.grab()
        }, function() {
            Regress.check(suite.grid.height > 0 && suite.grid.height <= 420.5,
                          "DT-03 网格高度封顶 420", "0 < h <= 420",
                          String(suite.grid.height))
            Regress.check(suite.grid.contentHeight > suite.grid.height + 1,
                          "DT-03 120 话的内容高于网格（网格自身可滚）",
                          "contentHeight > height",
                          suite.grid.contentHeight.toFixed(1) + " vs "
                          + suite.grid.height.toFixed(1))
            Regress.check(suite.flick.contentHeight > suite.flick.height + 1,
                          "DT-03 整页内容高于视口（页面自身可滚）",
                          "contentHeight > height",
                          suite.flick.contentHeight.toFixed(1) + " vs "
                          + suite.flick.height.toFixed(1))
            Regress.check(suite.flick.contentHeight >= suite.body.implicitHeight,
                          "DT-03 页面可滚高度覆盖整列内容",
                          "flick.contentHeight >= body.implicitHeight",
                          suite.flick.contentHeight.toFixed(1) + " vs "
                          + suite.body.implicitHeight.toFixed(1))
        }, 200)

        ctx.addStep("DT-04 滚轮落在网格上只滚网格", function() {
            suite.grab()
            suite.revealGrid()
            suite.pageY0 = suite.flick.contentY
            suite.gridY0 = suite.grid.contentY
            Regress.sendWheel(suite.grid, -120)
        }, function() {
            Regress.note(suite.dump("DT-04"))
            Regress.check(suite.grid.contentY > suite.gridY0,
                          "DT-04 网格自身被滚轮滚动", "> " + suite.gridY0,
                          String(suite.grid.contentY))
            Regress.check(suite.flick.contentY === suite.pageY0,
                          "DT-04 页面没有被连带滚动",
                          String(suite.pageY0), String(suite.flick.contentY))
        }, 260)

        ctx.addStep("DT-05 0 话：网格不占位", function() {
            Detail.simulateAlbumChaptersForTest("regress-empty", "空作品", 0)
        }, function() {
            var warn = Regress.takeWarnings()
            suite.grab()
            Regress.check(Detail.chapters.length === 0 && Detail.error === "",
                          "DT-05 0 话注入成功且无错误", "0 / ''",
                          Detail.chapters.length + " / '" + Detail.error + "'")
            Regress.check(suite.grid.height === 0,
                          "DT-05 0 话时网格高度为 0（不占位）", "0",
                          String(suite.grid.height))
            Regress.check(suite.layoutOk(),
                          "DT-05 0 话时布局仍然不覆盖", "布局成立",
                          suite.dump("DT-05"))
            Regress.check(warn === "", "DT-05 无 QML 错误", "无", warn)
        }, 320)

        ctx.addStep("DT-06 1 话：网格只占一行", function() {
            Detail.simulateAlbumChaptersForTest("regress-one", "单话作品", 1)
        }, function() {
            suite.grab()
            Regress.check(Detail.chapters.length === 1 && suite.grid.height > 0
                          && suite.grid.height <= suite.grid.cellHeight + 1,
                          "DT-06 1 话时网格高度只有一行",
                          "0 < h <= cellHeight",
                          "h=" + suite.grid.height + " cellHeight="
                          + suite.grid.cellHeight)
            Regress.check(suite.layoutOk(),
                          "DT-06 1 话时布局仍然不覆盖", "布局成立",
                          suite.dump("DT-06"))
        }, 320)

        ctx.addStep("DT-07 300 话：封顶且不覆盖", function() {
            Detail.simulateAlbumChaptersForTest("regress-many", "超多章节作品", 300)
        }, function() {
            var warn = Regress.takeWarnings()
            suite.grab()
            Regress.check(Detail.chapters.length === 300,
                          "DT-07 注入 300 话生效", "300",
                          String(Detail.chapters.length))
            Regress.check(suite.grid.height > 0 && suite.grid.height <= 420.5,
                          "DT-07 300 话时网格高度仍然封顶 420",
                          "0 < h <= 420", String(suite.grid.height))
            Regress.check(suite.layoutOk(),
                          "DT-07 300 话时布局仍然不覆盖", "布局成立",
                          suite.dump("DT-07"))
            Regress.check(warn === "", "DT-07 无 QML 错误", "无", warn)
        }, 400)

        ctx.addStep("DT-08 网格滚到底 / 顶时页面仍不连带滚动", function() {
            suite.grab()
            suite.revealGrid()
            suite.pageY0 = suite.flick.contentY
            suite.grid.contentY = Math.max(0, suite.grid.contentHeight
                                           - suite.grid.height)
            Regress.sendWheel(suite.grid, -120)
        }, function() {
            Regress.check(suite.flick.contentY === suite.pageY0,
                          "DT-08 网格已在底部时滚轮也不带动页面",
                          String(suite.pageY0), String(suite.flick.contentY))
        }, 260)

        ctx.addStep("CT-01 接口 name 为空：卡片显示「第 N 话」", function() {
            Detail.simulateAlbumChaptersForTest("regress-noname", "无名章节作品", 6, "")
        }, function() {
            suite.grab()
            suite.revealGrid()
            var texts = suite.cardTexts()
            Regress.check(texts.length === 6,
                          "CT-01 6 个章节卡片都渲染出了文字节点", "6",
                          String(texts.length))
            Regress.check(texts.length === 6 && texts[0] === "第 1 话"
                          && texts[5] === "第 6 话",
                          "CT-01 name 为空时按序号补出章节号", "第 1 话 / 第 6 话",
                          texts.join(" | "))
            Regress.check(texts.length > 0 && texts.every(function(t) {
                return t !== ""
            }), "CT-01 没有空白卡片（回归缺陷：直接渲染 name）", "全部非空",
                texts.join(" | "))
        }, 320)

        ctx.addStep("CT-02 接口 name 有值：章节号 + 名称", function() {
            Detail.simulateAlbumChaptersForTest("regress-named", "有名章节作品", 6, "番外")
        }, function() {
            suite.grab()
            suite.revealGrid()
            var texts = suite.cardTexts()
            Regress.check(texts.length === 6 && texts[0] === "第 1 话 番外"
                          && texts[5] === "第 6 话 番外",
                          "CT-02 有 name 时显示「第 N 话 名称」",
                          "第 1 话 番外 / 第 6 话 番外", texts.join(" | "))
        }, 320)

        ctx.addStep("CT-03 name 已是「第N话」：不重复拼接", function() {
            Detail.simulateAlbumChaptersForTest("regress-numbered", "自带序号作品", 6,
                                                "第%1话")
        }, function() {
            suite.grab()
            suite.revealGrid()
            var texts = suite.cardTexts()
            Regress.check(texts.length === 6 && texts[0] === "第1话"
                          && texts[5] === "第6话",
                          "CT-03 name 自带序号时不重复拼成「第 1 话 第1话」",
                          "第1话 / 第6话", texts.join(" | "))
        }, 320)

        ctx.addStep("CT-04 name 只有空白：按空处理", function() {
            Detail.simulateAlbumChaptersForTest("regress-blank", "空白名作品", 6, "   ")
        }, function() {
            suite.grab()
            suite.revealGrid()
            var texts = suite.cardTexts()
            Regress.check(texts.length === 6 && texts[0] === "第 1 话",
                          "CT-04 只有空白的 name 按空处理", "第 1 话",
                          texts.join(" | "))
        }, 320)

        ctx.addStep("CT-05 VM 的 title 与卡片文字同源", function() {
            Detail.simulateAlbumChaptersForTest("regress-sync", "同源校验作品", 6, "")
        }, function() {
            suite.grab()
            suite.revealGrid()
            var texts = suite.cardTexts()
            var same = texts.length === 6
            for (var i = 0; i < texts.length && same; ++i)
                same = texts[i] === Detail.chapters[i].title
            Regress.check(same,
                          "CT-05 卡片文字与 Detail.chapters[i].title 完全一致",
                          "6 条全部一致",
                          "cards=" + texts.join(" | ") + " vm="
                          + JSON.stringify(Detail.chapters.map(function(c) {
                              return c.title
                          })))
        }, 320)

        ctx.addStep("DT-09 收尾：离开详情页", function() {
            Nav.go("home", {})
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Nav.currentPage === "home",
                          "DT-09 已离开详情页回到 home", "home", Nav.currentPage)
            Regress.check(warn === "", "DT-09 套件全程无 QML 错误", "无", warn)
        }, 240)
    }
}
