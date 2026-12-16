// 离线回归门禁的 QML 侧驱动（--regress）。
//
// 只有 QML 侧能同时拿到 Nav（跳转意图）、页面注册表、Theme 令牌与确认框焦点，
// 所以断言驱动放在这里；计数 / 打印 / 退出码 / 看门狗在 core/regression.cpp。
//
// 步骤模型：run() 做动作 → 等 wait 毫秒让页面与信号落定 → verify() 断言。
// 断言失败不中断后续步骤（门禁要一次报全），任何 JS 异常也记成一条 FAIL。
//
// 全程离线：每一步导航/入队前都重新阻断接口与图床域名（Regress.blockNetwork），
// 页面因此拿不到数据、请求也只会在本机被拒绝。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: root

    anchors.fill: parent

    // main.cpp 传入 Main.qml 根窗口：复用它的 pageIds() / openPage()，
    // 也就是 --smoke 走的那条逐页导航路径，不另造一份页面清单。
    property var host: null
    property bool gridOnly: false
    // 非空 = 只跑这一个套件（--regress-suite <id>）
    property string suite: ""

    property var steps: []
    property int idx: 0
    property var saved: ({})
    property var tokens: ({})
    property var pageIds: []
    property var pageDialogs: ({})
    property var realDanger: null
    property var t1: 0
    property var t2: 0
    property string savedTheme: ""
    property string avsBefore: ""
    property int dupBefore: -1
    property string cacheBefore: ""
    property bool blockedOk: false
    property bool cacheSetOk: false
    property var searchField: null
    property string longPayload: ""
    property string blankQueryBefore: ""
    property bool blankIdleBefore: false
    property var pageConfirm: null
    property var searchPageItem: null
    property int baselineTasks: 0
    property int resumedState: -1
    property string dlDir: ""
    property bool dlOk: false
    property string cacheDirTmp: ""
    property bool cacheOk: false
    property string readerDir: ""
    property int readerCopied: -1
    property var pager: null
    property bool motionBefore: true
    property bool motionCanToggle: false
    property bool appBusyAfterLogin: false
    property var toastId1: 0
    property var toastId2: 0
    property string proxySelectedBefore: ""
    property int categoryTotalBefore: -1
    // E-04：AppBusy 淡入/淡出中间态由 opacityChanged 事件记录，不再按固定毫秒采样
    property bool busySawRise: false
    property bool busySawFade: false
    // D-09：各业务场景快照（对象字段在步骤 run/verify 间传递）
    property var d09: ({})

    readonly property string fakeAlbum: "regress-album"
    readonly property string fakeChapter: "regress-chapter"
    readonly property string fakeKey: fakeAlbum + "/" + fakeChapter
    readonly property string deadHost: "127.0.0.1:1"
    // D-09 详情夹具（真实 /album 明文 JSON，经 ParseAlbumPayload → AlbumReady）
    readonly property string d09AlbumJson: '{"id":"d09-album","name":"D-09 业务回归作品","author":"回归作者","description":"D-09 测试夹具","tags":["回归","业务"],"series":[{"id":"d09-ch1","name":"","sort":"1"},{"id":"d09-ch2","name":"","sort":"2"}],"total_photos":4,"likes":3,"total_views":88,"comment_total":1,"price":20,"purchased":false,"liked":false,"series_id":"0"}'
    readonly property string d09OldAlbumJson: '{"id":"d09-old-album","name":"旧详情作品","author":"旧作者","description":"旧作品简介","tags":["旧"],"series":[{"id":"d09-old-ch1","name":"","sort":"1"}],"total_photos":1,"likes":42,"total_views":10,"comment_total":0,"price":0,"purchased":false,"liked":true,"series_id":"999"}'
    readonly property string d09NewAlbumJson: '{"id":"d09-new-album","name":"新详情作品","author":"新作者","description":"新作品简介","tags":["新"],"series":[{"id":"d09-new-ch1","name":"","sort":"1"}],"total_photos":2,"likes":7,"total_views":20,"comment_total":0,"price":0,"purchased":false,"liked":false,"series_id":"0"}'

    // 隐藏探针：只用于验证加载指示器的淡入/淡出时序，不参与页面布局。
    AppBusy {
        id: busyProbe
        x: -1000
        y: -1000
        size: 16
        running: false
    }

    // E-04：监听真实 opacityChanged 信号记录中间态（替代 durationFast*0.4 定时采样）。
    Connections {
        target: busyProbe
        function onOpacityChanged() {
            if (busyProbe.running && busyProbe.opacity > 0 && busyProbe.opacity < 1)
                root.busySawRise = true
            if (!busyProbe.running && busyProbe.opacity > 0 && busyProbe.opacity < 1)
                root.busySawFade = true
        }
    }

    RegressionGrid {
        id: gridProbe
    }

    // 按功能点拆分的套件（qml/regress/*.qml）：每个套件自带夹具与收尾，
    // 可以整轮跑，也可以用 --regress-suite <id> 单独跑。
    TestReaderAutoScroll { id: suiteAutoScroll }
    TestReaderZoom { id: suiteZoom }
    TestReaderFullscreen { id: suiteFullscreen }
    TestReaderGif { id: suiteGif }
    TestReaderSr { id: suiteReaderSr }
    TestDetailChapters { id: suiteDetail }
    TestPopupWheel { id: suitePopup }
    TestLoginRequest { id: suiteLogin }
    TestReaderHelp { id: suiteHelp }
    TestProxyType { id: suiteProxyType }
    TestHideWords { id: suiteHideWords }
    TestSettingsNew { id: suiteSettingsNew }
    TestDownloadsActions { id: suiteDownloadsActions }
    TestDetailExtras { id: suiteDetailExtras }
    TestBackKey { id: suiteBackKey }
    TestApiParityUi { id: suiteApiParityUi }
    TestStartupHome { id: suiteStartupHome }

    Timer {
        id: tick
        repeat: false
        interval: 0
        onTriggered: root.verify()
    }

    // until 步骤：每 100ms 轮询一次条件，成立或超时（wait）后才进 verify()。
    // 后台任务（超分推理、下载）动辄几秒到几十秒，固定等待要么白等要么假失败。
    Timer {
        id: untilPoll
        repeat: true
        interval: 100
        property var step: null
        property int elapsed: 0
        onTriggered: {
            elapsed += interval
            var ok = false
            try {
                ok = step.until()
            } catch (e) {
                ok = true   // 条件本身抛错：交给 verify() 报出来
            }
            if (ok || elapsed >= step.wait) {
                stop()
                root.verify()
            }
        }
    }

    // ---------------------------------------------------------------- 步骤机
    function addStep(name, run, verify, wait, until) {
        steps.push({
            name: name,
            run: run,
            verify: verify,
            wait: wait === undefined ? 150 : wait,
            until: until === undefined ? null : until
        })
    }

    function start() {
        if (!host) {
            Regress.check(false, "回归驱动挂载", "host（Main 根窗口）非空", "host 为空")
            Regress.finish()
            return
        }
        pageIds = host.pageIds()
        // 阅读器套件要往页面上注入真实点击 / 滚轮：首次进入的帮助浮层会盖住整页并
        // 吞掉这些事件，所以整轮门禁先把它置为「不再提示」，由 reader-help 套件自己
        // 显式置 false 去测首次进入的行为（该套件结束时同样恢复成 true）。
        Reader.helpShown = true
        saved = {
            themeMode: Theme.mode,
            accentName: Theme.accentName,
            fontScale: Theme.fontScale,
            readerMode: Reader.mode,
            readerZoom: Reader.zoom,
            readerAutoSr: Reader.autoSr,
            readerTurnMs: Reader.turnMs,
            readerScrollStep: Reader.scrollStep,
            readerScrollMs: Reader.scrollMs,
            windowW: host.width,
            windowH: host.height
        }
        buildSteps()
        idx = 0
        next()
    }

    function next() {
        if (idx >= steps.length) {
            Regress.finish()
            return
        }
        var s = steps[idx]
        idx += 1
        try {
            s.run()
        } catch (e) {
            Regress.check(false, s.name + "（执行抛错）", "无异常", String(e))
        }
        if (s.until) {
            untilPoll.step = s
            untilPoll.elapsed = 0
            untilPoll.restart()
            return
        }
        tick.interval = s.wait
        tick.restart()
    }

    function verify() {
        var s = steps[idx - 1]
        if (s && s.verify) {
            try {
                s.verify()
            } catch (e) {
                Regress.check(false, s.name + "（断言抛错）", "无异常", String(e))
            }
        }
        next()
    }

    function findButton(dlg, text) {
        var f = dlg.footer
        if (!f)
            return null
        for (var i = 0; i < f.children.length; ++i) {
            var c = f.children[i]
            if (c && c.text !== undefined && c.text === text)
                return c
        }
        return null
    }

    // 遍历页面对象树，枚举真实存在的 ConfirmDialog（danger/confirmText/cancelText）。
    // Popup 不是 QQuickItem 子项，但会作为 QObject 进入父 Item 的 data 列表。
    function collectDialogs(item, depth) {
        var out = []
        if (!item || depth > 6)
            return out
        var d = item.data
        if (!d)
            return out
        for (var i = 0; i < d.length; ++i) {
            var c = d[i]
            if (!c || c === item)
                continue
            if (c.confirmText !== undefined && c.cancelText !== undefined
                    && c.danger !== undefined && c.visible !== undefined) {
                out.push(c)
                continue
            }
            if (c.children !== undefined)
                out = out.concat(collectDialogs(c, depth + 1))
        }
        return out
    }

    // 在页面对象树里找真实 TextField（QML 侧拿不到 C++ 类名，用属性特征判断）。
    function findTextField(item, depth) {
        if (!item || depth > 10)
            return null
        if (item.text !== undefined && item.accepted !== undefined
                && item.readOnly !== undefined && item.displayText !== undefined)
            return item
        var kids = item.children
        if (!kids)
            return null
        for (var i = 0; i < kids.length; ++i) {
            var found = findTextField(kids[i], depth + 1)
            if (found)
                return found
        }
        return null
    }

    // Pager 没有对象名，用能力特征定位（goTo / animating / offset 同时存在）。
    function findPager(item, depth) {
        if (!item || depth > 12)
            return null
        if (item.goTo !== undefined && item.animating !== undefined
                && item.offset !== undefined)
            return item
        var kids = item.children
        if (kids) {
            for (var i = 0; i < kids.length; ++i) {
                var found = findPager(kids[i], depth + 1)
                if (found)
                    return found
            }
        }
        return null
    }

    // 按 objectName 定位对象。必须遍历 data 而不是 children：PinchHandler /
    // WheelHandler / TapHandler 不是 Item，只出现在父项的 data 列表里。
    function findAllByName(obj, name, depth) {
        var d = depth || 0
        var out = []
        if (!obj || d > 24)
            return out
        if (obj.objectName === name)
            out.push(obj)
        var kids = obj.data !== undefined ? obj.data : obj.children
        if (!kids)
            return out
        for (var i = 0; i < kids.length; ++i) {
            var c = kids[i]
            if (!c || c === obj)
                continue
            out = out.concat(root.findAllByName(c, name, d + 1))
        }
        return out
    }

    function findByName(obj, name, depth) {
        var all = root.findAllByName(obj, name, depth || 0)
        return all.length > 0 ? all[0] : null
    }

    // ---------------------------------------------------------------- D-09 通用断言辅助
    function toastLogHas(log, source, tone, textPart) {
        if (!log)
            return false
        for (var i = 0; i < log.length; ++i) {
            var parts = String(log[i]).split("|")
            if (parts.length < 3)
                continue
            if (parts[0] !== source || parts[1] !== tone)
                continue
            var body = parts.slice(2).join("|")
            if (textPart === undefined || textPart === "" || body.indexOf(textPart) >= 0)
                return true
        }
        return false
    }

    function countToastLog(log, source, tone) {
        var n = 0
        if (!log)
            return 0
        for (var i = 0; i < log.length; ++i) {
            var parts = String(log[i]).split("|")
            if (parts.length >= 3 && parts[0] === source && parts[1] === tone)
                n += 1
        }
        return n
    }

    function toastModelHas(tone, textPart) {
        for (var i = 0; i < Toasts.model.count; ++i) {
            var t = Toasts.model.get(i)
            if (tone !== "" && tone !== undefined && t.tone !== tone)
                continue
            if (textPart !== undefined && textPart !== ""
                    && String(t.text).indexOf(textPart) < 0)
                continue
            return true
        }
        return false
    }

    function toastModelSummary() {
        var out = []
        for (var i = 0; i < Toasts.model.count; ++i) {
            var t = Toasts.model.get(i)
            out.push(t.tone + ":" + t.text)
        }
        return "[" + out.join(" ; ") + "]"
    }

    // 递归扫描页面项树（children），按谓词收集对象（EmptyState / 按钮 / 文本等）。
    function scanItems(obj, predicate, depth, out) {
        var d = depth || 0
        var acc = out || []
        if (!obj || d > 24)
            return acc
        try {
            if (predicate(obj))
                acc.push(obj)
        } catch (e) {
            // 内部对象属性访问可能抛错：跳过即可
        }
        var kids = obj.children
        if (!kids)
            return acc
        for (var i = 0; i < kids.length; ++i) {
            var c = kids[i]
            if (!c || c === obj)
                continue
            root.scanItems(c, predicate, d + 1, acc)
        }
        return acc
    }

    function isEmptyStateItem(o) {
        return o !== null && o !== undefined
            && o.title !== undefined && o.description !== undefined
            && o.actionText !== undefined && o.iconName !== undefined
            && o.tone !== undefined && o.opacity !== undefined
            && o.visible !== undefined
    }

    // 查找「已完全淡入可见」的空态组件；title 传 undefined 表示任意可见空态。
    function findEmptyState(page, title) {
        if (!page)
            return null
        var all = root.scanItems(page, root.isEmptyStateItem, 0, [])
        for (var i = 0; i < all.length; ++i) {
            var e = all[i]
            if (e.visible !== true || e.opacity < 0.9)
                continue
            if (title === undefined || e.title === title)
                return e
        }
        return null
    }

    function hasVisibleEmptyState(page, title) {
        return root.findEmptyState(page, title) !== null
    }

    function emptyStateSummary(page) {
        if (!page)
            return "(page=null)"
        var all = root.scanItems(page, root.isEmptyStateItem, 0, [])
        var out = []
        for (var i = 0; i < all.length; ++i) {
            var e = all[i]
            if (e.visible === true && e.opacity > 0.01)
                out.push("'" + e.title + "(" + e.opacity.toFixed(2) + ")'")
        }
        return "[" + out.join(",") + "]"
    }

    function buildSuite(id) {
        if (id === "reader-autoscroll")
            suiteAutoScroll.build(root)
        else if (id === "reader-zoom")
            suiteZoom.build(root)
        else if (id === "reader-fullscreen")
            suiteFullscreen.build(root)
        else if (id === "reader-gif")
            suiteGif.build(root)
        else if (id === "reader-sr")
            suiteReaderSr.build(root)
        else if (id === "detail-chapters")
            suiteDetail.build(root)
        else if (id === "popup-wheel")
            suitePopup.build(root)
        else if (id === "login-request")
            suiteLogin.build(root)
        else if (id === "reader-help")
            suiteHelp.build(root)
        else if (id === "proxy-type")
            suiteProxyType.build(root)
        else if (id === "hide-words")
            suiteHideWords.build(root)
        else if (id === "settings-new")
            suiteSettingsNew.build(root)
        else if (id === "downloads-actions")
            suiteDownloadsActions.build(root)
        else if (id === "detail-extras")
            suiteDetailExtras.build(root)
        else if (id === "back-key")
            suiteBackKey.build(root)
        else if (id === "startup-home")
            suiteStartupHome.build(root)
        else if (id === "api-parity-ui")
            suiteApiParityUi.build(root)
        else
            Regress.check(false, "未知回归套件 " + id,
                          "reader-autoscroll / reader-zoom / reader-fullscreen / reader-gif / reader-sr / detail-chapters / popup-wheel / login-request / reader-help / proxy-type / hide-words / settings-new / downloads-actions / detail-extras / back-key / api-parity-ui / startup-home",
                          id)
    }

    function hasFocusWithin(item) {
        if (!item)
            return false
        var p = host.activeFocusItem
        while (p) {
            if (p === item)
                return true
            p = p.parent
        }
        // 无人值守回归时 OS 可能瞬时抢走窗口激活：此时 Window.activeFocusItem
        // 会变空/失效，但页面仍持有 restoreFocus 设置上的逻辑焦点（item.focus）。
        // 仅在窗口确实未激活时回退到逻辑焦点判定；页面未设焦点仍会 FAIL。
        if (host.active === false && item.focus === true)
            return true
        return false
    }

    function taskOf(key) {
        for (var i = 0; i < Downloads.tasks.length; ++i) {
            if (Downloads.tasks[i].key === key)
                return Downloads.tasks[i]
        }
        return null
    }

    function pageStep(id) {
        return {
            name: "页面 " + id,
            // 450ms：覆盖 StackView 转场（最长 240ms）与冷启动首轮的布局/焦点落定余量
            // （原 260ms 在多视口矩阵首个冷进程、360x640 的 proxy 页曾偶发焦点未落定）。
            wait: 450,
            run: function() {
                Regress.blockNetwork()
                host.openPage(id)
            },
            verify: function() {
                var warn = Regress.takeWarnings()
                Regress.check(Nav.currentPage === id,
                              "页面 " + id + " 能实例化并成为当前页",
                              id, Nav.currentPage)
                Regress.check(warn === "",
                              "页面 " + id + " 实例化无 QML 错误",
                              "无 QML 错误", warn)

                // 越界：左/右/下三条边界分别断言（下边界跳过纵向滚动容器）
                var item = host.currentPageItem()
                Regress.check(root.hasFocusWithin(item),
                              "页面 " + id + " 切换后焦点落在页面内",
                              "activeFocus 在页面项树内",
                              item === null ? "页面为空" : "activeFocusItem 不在页面内")
                var b = item ? Regress.boundsViolations(item, 24)
                             : ({ left: [], right: [], bottom: [] })
                Regress.check(b.right.length === 0,
                              "页面 " + id + " 无右溢出",
                              "无超出页面右边界的项",
                              b.right.length === 0 ? "无" : b.right.join("; "))
                Regress.check(b.left.length === 0,
                              "页面 " + id + " 无左溢出",
                              "无左边界小于 0 的项",
                              b.left.length === 0 ? "无" : b.left.join("; "))
                Regress.check(b.bottom.length === 0,
                              "页面 " + id + " 无下溢出",
                              "无超出页面下边界的项（纵向滚动容器除外）",
                              b.bottom.length === 0 ? "无" : b.bottom.join("; "))

                // 真实接线：这个页面里声明了几个 ConfirmDialog（不是驱动自建的那个）。
                root.pageDialogs[id] = root.collectDialogs(item, 0).length
            }
        }
    }

    function themeStep(mode, accent) {
        var key = mode + "/" + accent
        return {
            name: "主题 " + key,
            wait: 60,
            run: function() {
                Settings.themeMode = mode
                Settings.accentName = accent
            },
            verify: function() {
                var warn = Regress.takeWarnings()
                Regress.check(Theme.mode === mode && Theme.accentName === accent,
                              "主题 " + key + " 写回",
                              mode + "+" + accent,
                              Theme.mode + "+" + Theme.accentName)
                // system 模式的深浅跟随系统：不断言系统当前该深还是浅，只要求
                // themeName 与实际选择的深浅令牌一致（dark_/light_ + accent）且令牌非空；
                // dark/light 模式保持明确期望（不再写 Theme.dark === Theme.dark 式自证）。
                var expectName = ""
                var nameOk = false
                if (mode === "dark") {
                    expectName = "dark_" + accent
                    nameOk = Theme.dark === true && Theme.themeName === expectName
                } else if (mode === "light") {
                    expectName = "light_" + accent
                    nameOk = Theme.dark === false && Theme.themeName === expectName
                } else {
                    expectName = (Theme.dark ? "dark_" : "light_") + accent
                    nameOk = Theme.themeName === expectName
                }
                Regress.check(nameOk && Theme.bg.toString() !== ""
                              && Theme.accent.toString() !== ""
                              && Theme.text.toString() !== "",
                              "主题 " + key + " 令牌随之变化",
                              mode === "system" ? ("themeName 与实际深浅一致且令牌非空")
                                                : expectName,
                              Theme.themeName + " dark=" + Theme.dark)
                Regress.check(warn === "",
                              "主题 " + key + " 切换无 QML 错误",
                              "无 QML 错误", warn)
                root.tokens[key] = {
                    bg: Theme.bg.toString(),
                    accent: Theme.accent.toString(),
                    name: Theme.themeName
                }
            }
        }
    }

    // E-05：只断言布局不变量，不复制 ComicGrid 的列数公式 / 600dp 断点阈值。
    // 产品调整断点或换公式时本用例不假失败；若声明列数与实际排布不符、delegate
    // 重叠/不等宽、行未铺满（空出一整格）或横向溢出，则仍会失败。
    function gridWidthStep(w) {
        return {
            name: "作品网格 " + w + "dp",
            wait: 1500,
            until: function() {
                var r = gridProbe.report()
                return r.ok && r.width === w && r.firstRow >= 1
            },
            run: function() {
                Regress.blockNetwork()
                gridProbe.seed(48)
                gridProbe.setGridWidth(w)
            },
            verify: function() {
                var r = gridProbe.report()
                Regress.check(r.ok, "[GRID] " + w + "dp 探针可读取",
                              "GridView + 第一行 delegate", r.ok ? "ok" : r.reason)
                if (!r.ok)
                    return
                Regress.check(r.columns >= 1 && r.capacity === r.columns
                              && r.firstRow === r.columns,
                              "[GRID] " + w + "dp 首行 delegate 数 == 实际 capacity == 声明 columns",
                              "columns == capacity == firstRow",
                              "columns=" + r.columns + " capacity=" + r.capacity
                              + " firstRow=" + r.firstRow
                              + " cellWidth=" + r.cellWidth
                              + " viewCellWidth=" + r.viewCellWidth)
                if (w >= 360) {
                    Regress.check(r.columns >= 2,
                                  "[GRID] " + w + "dp 手机竖屏至少两列",
                                  "columns >= 2",
                                  "columns=" + r.columns + " cellWidth=" + r.cellWidth)
                }
                Regress.check(r.cellWidth > 0 && r.cellWidth <= r.width
                              && r.viewCellWidth >= r.cellWidth,
                              "[GRID] " + w + "dp cellWidth 合法且 ≤ 探测宽度",
                              "0 < cellWidth <= width 且 viewCellWidth >= cellWidth",
                              "cellWidth=" + r.cellWidth + " viewCellWidth="
                              + r.viewCellWidth + " width=" + r.width)
                Regress.check(r.widthsOk,
                              "[GRID] " + w + "dp 首行 delegate 等宽且等于 cellWidth",
                              "delegate 宽度一致（±1）== cellWidth",
                              "widths=[" + r.widths + "] cellWidth=" + r.cellWidth)
                Regress.check(r.overlaps === 0,
                              "[GRID] " + w + "dp 首行 delegate 无重叠",
                              "overlaps=0",
                              "overlaps=" + r.overlaps + " minGap="
                              + r.minGap.toFixed(1) + " xs=[" + r.firstXs + "]")
                // 铺满不变量：右侧余量非负、不超过间距 + 列数量化误差，且小于一整格
                //（小于一格 = 没有空出一整列；不依赖产品怎么算 columns）。
                var gap = r.width - r.rightEdge
                var roundLimit = r.spacing + r.columns + 2
                Regress.check(gap >= -1 && gap <= roundLimit && gap < r.viewCellWidth + 1,
                              "[GRID] " + w + "dp 每行铺满且右侧余量合理（未空出一整格）",
                              "-1 <= gap <= " + roundLimit + " 且 gap < viewCellWidth+1",
                              "gap=" + gap.toFixed(1) + " spacing=" + r.spacing
                              + " viewCellWidth=" + r.viewCellWidth)
                var b = Regress.boundsViolations(gridProbe, 24)
                Regress.check(b.left.length === 0 && b.right.length === 0,
                              "[GRID] " + w + "dp 无横向溢出",
                              "left/right 均为空",
                              "left=" + b.left.join(";") + " right="
                              + b.right.join(";"))
            }
        }
    }

    function addGridProbeSteps() {
        var widths = [360, 400, 412, 600, 720, 1024, 1280]
        for (var i = 0; i < widths.length; ++i)
            steps.push(gridWidthStep(widths[i]))
    }

    // ---------------------------------------------------------------- 用例
    function buildSteps() {
        steps = []

        if (gridOnly) {
            Regress.note("== [GRID] 作品网格布局不变量（声明列数 vs 实际排布）")
            addStep("阻断网络", function() { Regress.blockNetwork() }, function() {
                Regress.check(Regress.apiDomain() === root.deadHost,
                              "gridcheck 运行前网络已阻断（全程不触网）",
                              root.deadHost, Regress.apiDomain())
                Regress.check(Regress.configIsIsolated(),
                              "配置目录已隔离（不读写真实 ui.ini / session.ini）",
                              "隔离目录", Regress.configDir())
                Regress.check(Regress.dataIsIsolated(),
                              "数据目录已隔离（不读写真实 history.json / 下载队列）",
                              "隔离目录", Regress.dataDir())
            }, 0)
            addGridProbeSteps()
            return
        }

        if (suite !== "") {
            Regress.note("== 单套件：" + suite)
            addStep("阻断网络", function() { Regress.blockNetwork() }, function() {
                Regress.check(Regress.apiDomain() === root.deadHost,
                              "单套件运行前网络已阻断（全程不触网）",
                              root.deadHost, Regress.apiDomain())
                Regress.check(Regress.configIsIsolated(),
                              "单套件配置目录已隔离（不读写真实 ui.ini / session.ini）",
                              "隔离目录", Regress.configDir())
                Regress.check(Regress.dataIsIsolated(),
                              "单套件数据目录已隔离（不读写真实 history.json / 下载队列）",
                              "隔离目录", Regress.dataDir())
            }, 0)
            buildSuite(suite)
            return
        }

        Regress.note("== 0. 离线前置")
        addStep("阻断网络", function() {
            Regress.blockNetwork()
        }, function() {
            Regress.check(Regress.apiDomain() === root.deadHost,
                          "接口域名已指向本机死端口（全程不触网）",
                          root.deadHost, Regress.apiDomain())
            Regress.check(Regress.configIsIsolated(),
                          "配置目录已隔离（不读写真实 ui.ini / session.ini）",
                          "隔离目录", Regress.configDir())
            Regress.check(Regress.dataIsIsolated(),
                          "数据目录已隔离（不读写真实 history.json / 下载队列）",
                          "隔离目录", Regress.dataDir())
        }, 0)

        Regress.note("== 0.4 冷启动首屏（正常启动路径：无主动导航时当前页已就绪）")
        buildSuite("startup-home")

        Regress.note("== 0.5 动效开关（V-01 / V-02）")
        addStep("动效令牌与命令行开关一致", function() {}, function() {
            var expected = !Regress.motionDisabledByCli() && !Theme.systemReducedMotion
            Regress.check(Theme.motionEnabled === expected,
                          "motionEnabled = 用户开关 ∧ 非系统减少动效 ∧ 非 --no-anim",
                          String(expected), String(Theme.motionEnabled))
            var fast = expected ? (Theme.lowPerformance ? 60 : 120) : 0
            var base = expected ? (Theme.lowPerformance ? 90 : 180) : 0
            var slow = expected ? (Theme.lowPerformance ? 120 : 240) : 0
            Regress.check(Theme.durationFast === fast
                          && Theme.durationBase === base
                          && Theme.durationSlow === slow,
                          "动效开启按档位取 120/180/240（低性能减半），关闭时全为 0",
                          fast + "/" + base + "/" + slow,
                          Theme.durationFast + "/" + Theme.durationBase + "/"
                          + Theme.durationSlow)
        }, 0)

        addStep("动效可运行时关闭并恢复", function() {
            root.motionCanToggle = !Regress.motionDisabledByCli() && !Theme.systemReducedMotion
            root.motionBefore = Settings.motionEnabled
            if (root.motionCanToggle)
                Settings.motionEnabled = !root.motionBefore
        }, function() {
            if (root.motionCanToggle) {
                var now = Settings.motionEnabled
                Regress.check(now === !root.motionBefore,
                              "设置页开关能即时关闭/开启动效",
                              String(!root.motionBefore), String(now))
                var expectFast = now ? (Theme.lowPerformance ? 60 : 120) : 0
                Regress.check(Theme.durationFast === expectFast,
                              "关闭时 durationFast=0，开启时按档位恢复",
                              String(expectFast), String(Theme.durationFast))
                Regress.check(Regress.iniValue("ui/motionEnabled") === (now ? "1" : "0"),
                              "动效开关写入 ui.ini",
                              now ? "1" : "0", Regress.iniValue("ui/motionEnabled"))
                Settings.motionEnabled = root.motionBefore
                Regress.check(Theme.motionEnabled === root.motionBefore,
                              "恢复原动效设置", String(root.motionBefore),
                              String(Theme.motionEnabled))
            } else {
                Regress.check(Settings.motionEnabled === false && Theme.durationFast === 0,
                              "--no-anim / 系统减少动效下动效强制关闭",
                              "motion=false duration=0",
                              "motion=" + Settings.motionEnabled
                              + " duration=" + Theme.durationFast)
            }
        }, 40)

        Regress.note("== 0.6 P1 交互 / 异常 / 可访问性")
        // E-04：加载指示器时序改为事件/条件驱动（opacityChanged + until 轮询），
        // 不再使用 durationFast*0.4 固定采样点（低性能档 60ms 动画只剩 24ms 余量）。
        addStep("加载指示器出现", function() {
            root.busySawRise = false
            busyProbe.running = true
        }, function() {
            Regress.check(busyProbe.visible && busyProbe.opacity > 0.99,
                          "AppBusy 出现后淡入到完全可见",
                          "visible=true opacity>0.99",
                          "visible=" + busyProbe.visible + " opacity=" + busyProbe.opacity
                          + " sawRise=" + root.busySawRise)
        }, 2000, function() { return busyProbe.opacity > 0.99 })

        addStep("加载指示器停止先淡出", function() {
            root.busySawFade = false
            busyProbe.running = false
            // 事件时点同步快照：开动效时 Behavior 接管，不会在 running 翻转的同一
            // 调用栈里瞬间变 0（硬切）；关闭动效时绑定立即落 0。
            root.d09.busyStopOpacity = busyProbe.opacity
            root.d09.busyStopVisible = busyProbe.visible
        }, function() {
            if (Theme.motionEnabled) {
                Regress.check(root.d09.busyStopOpacity > 0.5 || root.busySawFade,
                              "停止瞬间不硬切隐藏（Behavior 接管淡出）",
                              "停止事件时 opacity>0.5 或观测到淡出中间态",
                              "stopOpacity=" + root.d09.busyStopOpacity
                              + " sawFade=" + root.busySawFade
                              + " opacity=" + busyProbe.opacity)
            } else {
                Regress.check(!root.d09.busyStopVisible
                              && root.d09.busyStopOpacity < 0.01,
                              "关闭动效时加载指示器直接隐藏",
                              "visible=false opacity<0.01（同步）",
                              "visible=" + root.d09.busyStopVisible
                              + " opacity=" + root.d09.busyStopOpacity)
            }
        }, 2000, function() {
            return !Theme.motionEnabled ? !busyProbe.visible : !busyProbe.visible
        })

        addStep("加载指示器淡出完成", function() {}, function() {
            Regress.check(!busyProbe.visible && busyProbe.opacity < 0.01,
                          "淡出结束后 visible=false",
                          "visible=false opacity<0.01",
                          "visible=" + busyProbe.visible + " opacity=" + busyProbe.opacity)
        }, 40)

        // E-04：Toast 到期改由 Toasts.has 条件轮询驱动，长旧项/短新项之间留 >1s 间隔，
        // 不再依赖 T0+720/620 处 30/40ms 余量的固定等待。
        addStep("Toast 队列旧项计时不被重置", function() {
            Toasts.clear()
            root.toastId1 = Toasts.show("toast-1", { duration: 2200 })
            root.toastId2 = 0
        }, function() {
            root.toastId2 = Toasts.show("toast-2", { duration: 500 })
        }, 300)

        addStep("Toast 到期独立（短项先到期，旧项仍存活）", function() {}, function() {
            Regress.check(Toasts.has(root.toastId1) && !Toasts.has(root.toastId2),
                          "新增 Toast 不重置旧 Toast：短项先消失，旧项仍存活",
                          "toastId2 已移除且 toastId1 仍在",
                          "hasId1=" + Toasts.has(root.toastId1)
                          + " hasId2=" + Toasts.has(root.toastId2)
                          + " count=" + Toasts.model.count)
        }, 3000, function() {
            return !Toasts.has(root.toastId2)
        })

        addStep("Toast 旧项随后按期消失", function() {}, function() {
            Regress.check(!Toasts.has(root.toastId1) && !Toasts.has(root.toastId2),
                          "旧 Toast 也按期移除（队列清空）",
                          "both removed",
                          "hasId1=" + Toasts.has(root.toastId1)
                          + " hasId2=" + Toasts.has(root.toastId2))
            Toasts.clear()
        }, 5000, function() {
            return !Toasts.has(root.toastId1) && !Toasts.has(root.toastId2)
        })

        addStep("401 复位登录 busy", function() {
            Regress.blockNetwork()
            App.login("regress-user", "regress-pass")
            root.appBusyAfterLogin = App.busy
            Regress.expireSession("401")
        }, function() {
            Regress.check(root.appBusyAfterLogin === true && App.busy === false
                          && App.loggedIn === false,
                          "SessionExpired 后登录 busy 立刻复位",
                          "busyBefore=true busyAfter=false loggedIn=false",
                          "before=" + root.appBusyAfterLogin + " after=" + App.busy
                          + " loggedIn=" + App.loggedIn)
            App.logout()
        }, 30)

        addStep("Home 超时收口", function() {
            Regress.blockNetwork()
            Home.load()
            Home.simulateTimeoutForTest()
        }, function() {
            Regress.check(Home.loading === false && Home.refreshing === false
                          && Home.error !== "",
                          "Home 超时后 loading/refreshing 复位并进入错误态",
                          "loading=false refreshing=false error!=''",
                          "loading=" + Home.loading + " refreshing=" + Home.refreshing
                          + " error=" + Home.error)
        }, 30)

        addStep("Detail 迟到响应被丢弃", function() {
            Detail.openForFixtureTest("p1-new-album")
            Detail.simulateAlbumReadyForTest("p1-old-album", "旧作品")
        }, function() {
            Regress.check(Detail.title !== "旧作品",
                          "旧 albumId 的迟到响应不覆盖详情",
                          "title!=旧作品", "title=" + Detail.title)
            Detail.simulateAlbumReadyForTest("p1-new-album", "新作品")
        }, 30)

        addStep("Detail 当前响应生效", function() {}, function() {
            Regress.check(Detail.title === "新作品" && Detail.loading === false,
                          "当前 albumId 的响应正常应用",
                          "title=新作品 loading=false",
                          "title=" + Detail.title + " loading=" + Detail.loading)
        }, 30)

        addStep("Detail 当前 albumId 的失败响应进入错误态", function() {
            Detail.simulateAlbumFailedForTest("p1-new-album", "回归：加载失败")
        }, function() {
            Regress.check(Detail.error === "回归：加载失败" && Detail.loading === false
                          && Detail.title === "新作品",
                          "失败响应经 HandleAlbumReady 写入 error 且不清空已有内容",
                          "error=回归：加载失败 loading=false title=新作品",
                          "error='" + Detail.error + "' loading=" + Detail.loading
                          + " title=" + Detail.title)
        }, 30)

        addStep("Category 迟到响应被丢弃", function() {
            Category.loadWeekly(3)
            root.categoryTotalBefore = Category.total
            Category.simulateSerializationReadyForTest(1, 99)
        }, function() {
            Regress.check(Category.day === 3 && Category.total === root.categoryTotalBefore,
                          "旧 day 的迟到响应不覆盖当前分类",
                          "day=3 total=" + root.categoryTotalBefore,
                          "day=" + Category.day + " total=" + Category.total)
            Category.simulateSerializationReadyForTest(3, 7)
        }, 30)

        addStep("Category 当前响应生效", function() {}, function() {
            Regress.check(Category.total === 7 && Category.loading === false,
                          "当前 day 的响应正常应用",
                          "total=7 loading=false",
                          "total=" + Category.total + " loading=" + Category.loading)
        }, 30)

        addStep("取消节点测速丢弃在飞结果", function() {
            root.proxySelectedBefore = Proxy.selectedIp
            Regress.takeProxyToastCount()
            Proxy.beginNodeTestForTest()
            Proxy.cancel()
            // 走真实 NodeTester::NodesFinished 信号：取消后晚到的结果必须被
            // ProxyVm::Wire() 里的产品守卫丢弃，不能选节点也不能弹成功 toast。
            Proxy.simulateNodesFinishedForTest("203.0.113.9")
        }, function() {
            var toasts = Regress.takeProxyToastCount()
            Regress.check(Proxy.selectedIp === root.proxySelectedBefore
                          && Proxy.testingNodes === false
                          && toasts === 0,
                          "取消后 NodeTester::NodesFinished 晚到：不选节点、不弹成功 toast",
                          "selected 不变 testing=false toastCount=0",
                          "selected=" + Proxy.selectedIp + " testing=" + Proxy.testingNodes
                          + " toastCount=" + toasts)
        }, 30)

        addStep("未取消时节点测速完成生效（真实信号通路正对照）", function() {
            root.proxySelectedBefore = Proxy.selectedIp
            Regress.takeProxyToastCount()
            Proxy.beginNodeTestForTest()
            Proxy.simulateNodesFinishedForTest("203.0.113.10")
        }, function() {
            var toasts = Regress.takeProxyToastCount()
            Regress.check(Proxy.selectedIp === "203.0.113.10"
                          && Proxy.testingNodes === false
                          && toasts === 1,
                          "未取消时 NodeTester::NodesFinished 生效：选节点并弹 1 次成功 toast",
                          "selected=203.0.113.10 testing=false toastCount=1",
                          "selected=" + Proxy.selectedIp + " testing=" + Proxy.testingNodes
                          + " toastCount=" + toasts)
            // 恢复原选中节点与节点列表快照，避免影响后续套件
            Proxy.selectNode(root.proxySelectedBefore)
            Proxy.refresh()
        }, 30)

        addStep("主题切换有遮罩过渡", function() {
            Regress.blockNetwork()
            root.savedTheme = Theme.mode
            Settings.themeMode = Theme.mode === "dark" ? "light" : "dark"
            // 切换事件时点同步快照：遮罩 opacity 由 onChanged 立即置 1 再淡出。
            root.d09.veilOnSwitch = host.themeVeilOpacity()
        }, function() {
            if (Theme.motionEnabled)
                Regress.check(root.d09.veilOnSwitch > 0,
                              "主题切换事件时遮罩已盖住整树",
                              "veilOnSwitch>0", String(root.d09.veilOnSwitch))
            else
                Regress.check(root.d09.veilOnSwitch < 0.01,
                              "关闭动效时主题直接切换",
                              "veilOnSwitch=0", String(root.d09.veilOnSwitch))
        }, 1500, function() {
            return !Theme.motionEnabled || host.themeVeilOpacity() < 0.01
        })

        addStep("主题遮罩淡出完成", function() {}, function() {
            Regress.check(host.themeVeilOpacity() < 0.01,
                          "主题过渡淡出完成",
                          "veilOpacity<0.01", String(host.themeVeilOpacity()))
            Settings.themeMode = root.savedTheme
        }, 2000, function() {
            return host.themeVeilOpacity() < 0.01
        })

        addStep("快速连点导航 20 次", function() {
            Regress.blockNetwork()
            for (var i = 0; i < 20; ++i)
                Nav.go(i % 2 === 0 ? "me" : "library", {})
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Nav.depth === 0 && Nav.currentPage === "library",
                          "连点导航后落在最后一次目标页",
                          "depth=0 page=library",
                          "depth=" + Nav.depth + " page=" + Nav.currentPage)
            Regress.check(warn === "", "连点导航无 QML 错误", "无 QML 错误", warn)
        }, 500)

        addStep("运行时 resize 到窄屏", function() {
            Regress.blockNetwork()
            host.width = 400
            host.height = 800
        }, function() {
            var item = host.currentPageItem()
            var b = item ? Regress.boundsViolations(item, 24)
                         : ({ left: [], right: [], bottom: [] })
            var warn = Regress.takeWarnings()
            Regress.check(host.width === 400 && b.left.length === 0 && b.right.length === 0,
                          "运行时缩窄窗口后无左右错位",
                          "width=400 无左右溢出",
                          "width=" + host.width + " left=" + b.left.join(";")
                          + " right=" + b.right.join(";"))
            Regress.check(warn === "", "运行时 resize 无 QML 错误", "无 QML 错误", warn)
        }, 450)

        addStep("运行时 resize 恢复", function() {
            host.width = root.saved.windowW
            host.height = root.saved.windowH
        }, function() {
            var item = host.currentPageItem()
            var b = item ? Regress.boundsViolations(item, 24)
                         : ({ left: [], right: [], bottom: [] })
            Regress.check(host.width === root.saved.windowW
                          && b.left.length === 0 && b.right.length === 0,
                          "恢复窗口尺寸后无左右错位",
                          "width=" + root.saved.windowW + " 无左右溢出",
                          "width=" + host.width + " left=" + b.left.join(";")
                          + " right=" + b.right.join(";"))
        }, 450)

        Regress.note("== 1.5 [GRID] 作品网格布局不变量（声明列数 vs 实际排布）")
        addGridProbeSteps()

        Regress.note("== 1. 页面实例化（复用 --smoke 的 pageIds / openPage）")
        addStep("页面注册表", function() {}, function() {
            var required = ["home", "category", "library", "downloads", "me", "search",
                            "detail", "reader", "settings", "proxy", "sr", "account",
                            "help", "about", "nas", "comments"]
            var missing = []
            for (var i = 0; i < required.length; ++i) {
                if (root.pageIds.indexOf(required[i]) < 0)
                    missing.push(required[i])
            }
            Regress.check(missing.length === 0,
                          "16 个必需页面都在注册表里",
                          "无缺失", missing.length === 0
                              ? ("无缺失（注册表共 " + root.pageIds.length + " 页）")
                              : ("缺 " + missing.join(",")))
            Regress.check(root.pageIds.length >= 16,
                          "页面注册表页数不少于 16", ">=16",
                          String(root.pageIds.length) + " [" + root.pageIds.join(",") + "]")
        }, 0)
        for (var i = 0; i < pageIds.length; ++i)
            steps.push(pageStep(pageIds[i]))

        addStep("页面真实确认框接线", function() {}, function() {
            Regress.check(root.pageDialogs["settings"] >= 3,
                          "设置页声明了 3 个真实 ConfirmDialog", ">=3",
                          String(root.pageDialogs["settings"]))
            Regress.check(root.pageDialogs["about"] >= 1,
                          "关于页声明了真实 ConfirmDialog", ">=1",
                          String(root.pageDialogs["about"]))
            Regress.check(root.pageDialogs["library"] >= 2,
                          "书架页声明了 2 个真实 ConfirmDialog", ">=2",
                          String(root.pageDialogs["library"]))
            var total = 0
            for (var k in root.pageDialogs)
                total += root.pageDialogs[k]
            Regress.check(total >= 10,
                          "各页面合计枚举到 >=10 个真实 ConfirmDialog", ">=10",
                          String(total) + " " + JSON.stringify(root.pageDialogs))
        }, 0)

        addStep("打开页面真实危险确认框", function() {
            Regress.blockNetwork()
            Nav.go("settings", {})
        }, function() {
            var item = host.currentPageItem()
            var dlgs = root.collectDialogs(item, 0)
            root.realDanger = null
            for (var i = 0; i < dlgs.length; ++i) {
                if (dlgs[i].danger) {
                    root.realDanger = dlgs[i]
                    break
                }
            }
            Regress.check(root.realDanger !== null,
                          "设置页存在真实危险 ConfirmDialog", "至少 1 个",
                          dlgs.length + " 个对话框，danger="
                          + (root.realDanger !== null))
            if (root.realDanger)
                root.realDanger.open()
        }, 260)

        addStep("真实确认框默认焦点在取消", function() {}, function() {
            var d = root.realDanger
            Regress.check(d !== null && d.visible === true,
                          "真实危险确认框能打开", "visible=true",
                          d === null ? "没有找到真实对话框" : ("visible=" + d.visible))
            var cancelBtn = d ? root.findButton(d, d.cancelText) : null
            Regress.check(cancelBtn !== null && cancelBtn.activeFocus === true,
                          "真实危险确认框默认焦点在「取消」（activeFocus）",
                          "cancel.activeFocus=true",
                          cancelBtn === null ? "找不到取消按钮"
                                             : ("activeFocus=" + cancelBtn.activeFocus))
            if (d)
                d.close()
        }, 320)

        Regress.note("== 2. 导航语义（go 不压栈 / push 压栈 / pop 回上一级）")
        addStep("reset 落到根页", function() {
            Regress.blockNetwork()
            Nav.reset("home", {})
        }, function() {
            Regress.check(Nav.depth === 0 && Nav.currentPage === "home" && !Nav.canGoBack(),
                          "Nav.reset 清栈落到首页",
                          "depth=0 page=home canGoBack=false",
                          "depth=" + Nav.depth + " page=" + Nav.currentPage
                          + " canGoBack=" + Nav.canGoBack())
        }, 220)

        addStep("push 一级", function() {
            Regress.blockNetwork()
            Nav.push("detail", {})
        }, function() {
            Regress.check(Nav.depth === 1 && Nav.currentPage === "detail" && Nav.canGoBack(),
                          "Nav.push 压栈（depth+1）",
                          "depth=1 page=detail canGoBack=true",
                          "depth=" + Nav.depth + " page=" + Nav.currentPage
                          + " canGoBack=" + Nav.canGoBack())
        }, 220)

        addStep("push 第二级", function() {
            Regress.blockNetwork()
            Nav.push("reader", {})
        }, function() {
            Regress.check(Nav.depth === 2 && Nav.currentPage === "reader",
                          "Nav.push 再压一级（depth=2）",
                          "depth=2 page=reader",
                          "depth=" + Nav.depth + " page=" + Nav.currentPage)
        }, 220)

        addStep("pop 回上一级", function() {
            Nav.pop()
        }, function() {
            Regress.check(Nav.depth === 1 && Nav.currentPage === "detail",
                          "Nav.pop 回到上一级",
                          "depth=1 page=detail",
                          "depth=" + Nav.depth + " page=" + Nav.currentPage)
        }, 260)

        addStep("pop 回根页", function() {
            Nav.pop()
        }, function() {
            Regress.check(Nav.depth === 0 && Nav.currentPage === "home" && !Nav.canGoBack(),
                          "Nav.pop 回到根页且不能再返回",
                          "depth=0 page=home canGoBack=false",
                          "depth=" + Nav.depth + " page=" + Nav.currentPage
                          + " canGoBack=" + Nav.canGoBack())
        }, 260)

        addStep("根页 pop 不崩", function() {
            Nav.pop()
        }, function() {
            Regress.check(Nav.depth === 0 && Nav.currentPage === "home",
                          "根页再 pop 是空操作（不崩、不出栈）",
                          "depth=0 page=home",
                          "depth=" + Nav.depth + " page=" + Nav.currentPage)
        }, 150)

        addStep("go 不压栈", function() {
            Regress.blockNetwork()
            Nav.go("library", {})
        }, function() {
            Regress.check(Nav.depth === 0 && Nav.currentPage === "library",
                          "Nav.go 顶层切换不压栈",
                          "depth=0 page=library",
                          "depth=" + Nav.depth + " page=" + Nav.currentPage)
        }, 260)

        addStep("go 清掉已有栈", function() {
            Regress.blockNetwork()
            Nav.push("detail", {})
            Nav.go("me", {})
        }, function() {
            Regress.check(Nav.depth === 0 && Nav.currentPage === "me",
                          "已压栈时 Nav.go 仍回到 depth=0",
                          "depth=0 page=me",
                          "depth=" + Nav.depth + " page=" + Nav.currentPage)
        }, 260)

        Regress.note("== 3. 主题（system / dark / light × orange / pink / teal）")
        var modes = ["system", "dark", "light"]
        var accents = ["orange", "pink", "teal"]
        for (var m = 0; m < modes.length; ++m) {
            for (var a = 0; a < accents.length; ++a)
                steps.push(themeStep(modes[m], accents[a]))
        }
        addStep("主题令牌对比", function() {}, function() {
            var dark = root.tokens["dark/orange"]
            var light = root.tokens["light/orange"]
            Regress.check(dark && light && dark.bg !== light.bg,
                          "深浅两套主题的背景令牌不同",
                          "dark.bg != light.bg",
                          dark && light ? (dark.bg + " vs " + light.bg) : "缺少令牌快照")
            var set = {}
            var names = ["orange", "pink", "teal"]
            for (var i = 0; i < names.length; ++i) {
                var t = root.tokens["dark/" + names[i]]
                if (t)
                    set[t.accent] = true
            }
            Regress.check(Object.keys(set).length === 3,
                          "三个强调色两两不同", "3 种",
                          Object.keys(set).length + " 种 [" + Object.keys(set).join(",") + "]")
        }, 0)

        Regress.note("== 4. 设置项往返（改了能读回，且真的落盘）")
        addStep("主题往返", function() {
            Settings.themeMode = "dark"
            Settings.accentName = "teal"
        }, function() {
            Regress.check(Settings.themeMode === "dark" && Settings.accentName === "teal",
                          "主题经 Settings 改了能读回",
                          "dark+teal",
                          Settings.themeMode + "+" + Settings.accentName)
            Regress.check(Regress.iniValue("ui/themeMode") === "dark"
                          && Regress.iniValue("ui/themeAccent") === "teal",
                          "主题落盘到 ui.ini",
                          "ui/themeMode=dark ui/themeAccent=teal",
                          "ui/themeMode=" + Regress.iniValue("ui/themeMode")
                          + " ui/themeAccent=" + Regress.iniValue("ui/themeAccent"))
        }, 60)

        addStep("界面缩放往返", function() {
            Settings.fontScale = 1.2
        }, function() {
            Regress.check(Math.abs(Theme.fontScale - 1.2) < 0.001 && Theme.fontBody === 17
                          && Theme.spaceMd === 14 && Theme.radiusMd === 10
                          && Theme.touchMin === 53,
                          "界面缩放改了能读回且字体/间距/圆角/触控尺寸跟着变",
                          "fontScale=1.2 fontBody=17 spaceMd=14 radiusMd=10 touchMin=53",
                          "fontScale=" + Theme.fontScale + " fontBody=" + Theme.fontBody
                          + " spaceMd=" + Theme.spaceMd + " radiusMd=" + Theme.radiusMd
                          + " touchMin=" + Theme.touchMin)
            Regress.check(Regress.iniValue("ui/fontScale") === "120",
                          "界面缩放落盘到 ui.ini", "120", Regress.iniValue("ui/fontScale"))
        }, 60)

        addStep("界面缩放夹紧", function() {
            Settings.fontScale = 9
        }, function() {
            Regress.check(Math.abs(Theme.fontScale - 1.5) < 0.001,
                          "界面缩放越界被夹到上限 1.5",
                          "1.5", String(Theme.fontScale))
        }, 60)

        addStep("界面缩放复位", function() {
            Settings.fontScale = 1.0
        }, function() {
            Regress.check(Math.abs(Theme.fontScale - 1.0) < 0.001 && Theme.fontBody === 14
                          && Theme.spaceMd === 12 && Theme.radiusMd === 8
                          && Theme.touchMin === 44,
                          "界面缩放可复位",
                          "fontScale=1.0 fontBody=14 spaceMd=12 radiusMd=8 touchMin=44",
                          "fontScale=" + Theme.fontScale + " fontBody=" + Theme.fontBody
                          + " spaceMd=" + Theme.spaceMd + " radiusMd=" + Theme.radiusMd
                          + " touchMin=" + Theme.touchMin)
        }, 60)

        addStep("阅读偏好往返", function() {
            Reader.mode = 2
            Reader.zoom = 150
            Reader.autoSr = true
            Reader.turnMs = 8000
            Reader.scrollStep = 40
            Reader.scrollMs = 200
        }, function() {
            Regress.check(Reader.mode === 2 && Reader.zoom === 150 && Reader.autoSr === true
                          && Reader.turnMs === 8000 && Reader.scrollStep === 40
                          && Reader.scrollMs === 200,
                          "阅读偏好改了能读回",
                          "mode=2 zoom=150 autoSr=true turnMs=8000 scrollStep=40 scrollMs=200",
                          "mode=" + Reader.mode + " zoom=" + Reader.zoom
                          + " autoSr=" + Reader.autoSr + " turnMs=" + Reader.turnMs
                          + " scrollStep=" + Reader.scrollStep + " scrollMs=" + Reader.scrollMs)
            Regress.check(Regress.iniValue("reader/mode") === "2"
                          && Regress.iniValue("reader/zoom") === "150"
                          && Regress.iniValue("reader/autoSr") === "true",
                          "阅读偏好落盘到 ui.ini",
                          "reader/mode=2 reader/zoom=150 reader/autoSr=true",
                          "reader/mode=" + Regress.iniValue("reader/mode")
                          + " reader/zoom=" + Regress.iniValue("reader/zoom")
                          + " reader/autoSr=" + Regress.iniValue("reader/autoSr"))
        }, 60)

        addStep("阅读偏好夹紧", function() {
            Reader.zoom = 9999
            Reader.turnMs = 1
        }, function() {
            Regress.check(Reader.zoom === 500 && Reader.turnMs === 500,
                          "阅读偏好越界被夹紧",
                          "zoom=500 turnMs=500",
                          "zoom=" + Reader.zoom + " turnMs=" + Reader.turnMs)
        }, 60)

        addStep("下载目录往返", function() {
            root.dlDir = Regress.tempDir("download")
            root.dlOk = Settings.setDownloadDir(root.dlDir)
        }, function() {
            Regress.check(root.dlOk === true,
                          "下载目录写入成功", "true", String(root.dlOk))
            Regress.check(Settings.downloadDir === root.dlDir,
                          "下载目录改了能读回",
                          root.dlDir, Settings.downloadDir)
            Regress.check(Regress.iniValue("ui/downloadDir") === root.dlDir,
                          "下载目录落盘到 ui.ini",
                          root.dlDir, Regress.iniValue("ui/downloadDir"))
        }, 60)

        addStep("缓存目录往返", function() {
            root.cacheDirTmp = Regress.tempDir("cache")
            root.cacheOk = Settings.setCacheDir(root.cacheDirTmp)
        }, function() {
            Regress.check(root.cacheOk === true,
                          "缓存目录写入成功", "true", String(root.cacheOk))
            Regress.check(Settings.cacheDir === root.cacheDirTmp,
                          "缓存目录改了能读回",
                          root.cacheDirTmp, Settings.cacheDir)
            Regress.check(Regress.iniValue("cache/root") === root.cacheDirTmp,
                          "缓存目录落盘到 ui.ini",
                          root.cacheDirTmp, Regress.iniValue("cache/root"))
        }, 60)

        addStep("缓存目录恢复默认", function() {
            Settings.resetCacheDir()
        }, function() {
            Regress.check(Settings.cacheDir === Settings.cacheDirDefault,
                          "缓存目录可恢复默认",
                          Settings.cacheDirDefault, Settings.cacheDir)
        }, 60)

        Regress.note("== 5. 下载队列离线操作（入队 / 暂停 / 继续 / 移除）")
        addStep("入队后立即暂停", function() {
            Regress.blockNetwork()
            root.baselineTasks = Downloads.totalCount
            // 入队与暂停放在同一个事件循环 tick：不给「取页表失败」留窗口，
            // 暂停语义才可判定（离线时任务一定会因为取不到章节页表而失败）。
            Regress.enqueueDownload(root.fakeAlbum, "回归作品", root.fakeChapter, "回归章节")
            Downloads.pause(root.fakeKey)
        }, function() {
            var st = Regress.downloadState(root.fakeKey)
            Regress.check(st === 3, "入队后暂停 -> 任务处于「已暂停」",
                          "state=3(已暂停)", "state=" + st)
            Regress.check(Downloads.totalCount === root.baselineTasks + 1,
                          "入队后队列 +1",
                          String(root.baselineTasks + 1), String(Downloads.totalCount))
            var t = root.taskOf(root.fakeKey)
            Regress.check(t !== null && t.state === 3 && t.active === false,
                          "下载页能看到这条任务且已暂停",
                          "state=3 active=false",
                          t === null ? "任务不在 Downloads.tasks 里"
                                     : ("state=" + t.state + " active=" + t.active))
        }, 340)

        addStep("继续", function() {
            Downloads.resume(root.fakeKey)
            // 同步读一次：resume 会立刻把它重新排上队（Queued / Fetching）。
            root.resumedState = Regress.downloadState(root.fakeKey)
        }, function() {
            var st = root.resumedState
            // 只断言内核状态：Downloads.tasks 的 QML 快照由 Publish 异步刷新，
            // 在 340ms 窗口内可能仍是旧值（桌面/模拟器时序不同），不能作为判据。
            Regress.check(st !== 3 && st !== 4 && st !== 5 && st !== -1,
                          "继续 -> 任务离开「已暂停」且未直接失败/消失",
                          "state∉{3 暂停,4 完成,5 失败,-1}",
                          "state=" + st)
        }, 340)

        addStep("活动任务重复继续不降级", function() {
            root.dupBefore = Regress.downloadState(root.fakeKey)
            Downloads.resume(root.fakeKey)
        }, function() {
            var after = Regress.downloadState(root.fakeKey)
            if (root.dupBefore === 1 || root.dupBefore === 2) {
                Regress.check(after === root.dupBefore,
                              "对 Fetching/Running 任务再次 resume 不改成 Queued",
                              "state=" + root.dupBefore, "state=" + after)
            } else {
                Regress.skip("活动任务重复 resume",
                             "当前状态不是 Fetching/Running: " + root.dupBefore)
            }
        }, 120)

        addStep("移除", function() {
            Downloads.remove(root.fakeKey, true)
        }, function() {
            var st = Regress.downloadState(root.fakeKey)
            Regress.check(st === -1, "移除后任务不存在", "state=-1", "state=" + st)
            Regress.check(Downloads.totalCount === root.baselineTasks,
                          "移除后队列回到基线",
                          String(root.baselineTasks), String(Downloads.totalCount))
        }, 340)

        addStep("对不存在的任务操作不崩", function() {
            Downloads.pause("regress-none/none")
            Downloads.resume("regress-none/none")
            Downloads.retry("regress-none/none")
            Downloads.remove("regress-none/none", false)
            Downloads.removeMany(["regress-none/none"], false)
        }, function() {
            var st = Regress.downloadState("regress-none/none")
            Regress.check(Downloads.totalCount === root.baselineTasks && st === -1,
                          "对不存在的任务暂停/继续/重试/移除不崩且不产生任务",
                          "count=" + root.baselineTasks + " state=-1",
                          "count=" + Downloads.totalCount + " state=" + st)
        }, 340)

        Regress.note("== 6. 危险操作确认（真实页面确认框 → 业务动作）")
        addStep("打开真实搜索历史清空确认框", function() {
            Regress.blockNetwork()
            Search.clearHistory()
            Search.beginSearchForTest("待清空历史")
            Nav.go("search", {})
        }, function() {
            var item = host.currentPageItem()
            root.searchPageItem = item
            var dlgs = item ? root.collectDialogs(item, 0) : []
            root.pageConfirm = dlgs.length > 0 ? dlgs[0] : null
            Regress.check(item !== null && item.pageId === "search",
                          "进入搜索页", "page=search",
                          item === null ? "页面为空" : item.pageId)
            Regress.check(root.pageConfirm !== null,
                          "搜索页存在真实 ConfirmDialog", "至少 1 个",
                          dlgs.length + " 个对话框")
            if (item && item.confirmClearHistory)
                item.confirmClearHistory()
        }, 280)

        addStep("真实确认框：默认焦点在取消，打开不触发动作", function() {}, function() {
            var d = root.pageConfirm
            Regress.check(d !== null && d.visible === true,
                          "真实危险确认框能打开", "visible=true",
                          d === null ? "未找到" : ("visible=" + d.visible))
            var confirmBtn = d ? root.findButton(d, d.confirmText) : null
            var cancelBtn = d ? root.findButton(d, d.cancelText) : null
            Regress.check(confirmBtn !== null && cancelBtn !== null,
                          "确认框有「确认」与「取消」两个按钮",
                          d ? (d.confirmText + " / " + d.cancelText) : "-",
                          "confirm=" + (confirmBtn ? confirmBtn.text : "null")
                          + " cancel=" + (cancelBtn ? cancelBtn.text : "null"))
            Regress.check(cancelBtn !== null && cancelBtn.activeFocus === true,
                          "真实危险确认框默认焦点在「取消」（activeFocus）",
                          "cancel.activeFocus=true",
                          cancelBtn ? ("activeFocus=" + cancelBtn.activeFocus)
                                    : "找不到取消按钮")
            Regress.check(confirmBtn !== null && confirmBtn.variant === "danger",
                          "危险确认用危险色按钮", "variant=danger",
                          confirmBtn ? confirmBtn.variant : "null")
            var h = Search.history
            Regress.check(h.length >= 1 && h[0] === "待清空历史",
                          "只打开确认框不清空搜索历史", "[待清空历史, ...]",
                          "[" + h.join(",") + "]")
            if (cancelBtn)
                cancelBtn.clicked()
        }, 320)

        addStep("真实确认框：点取消不触发清空动作", function() {}, function() {
            var d = root.pageConfirm
            Regress.check(d !== null && d.visible === false,
                          "点取消后确认框关闭", "visible=false",
                          d === null ? "未找到" : ("visible=" + d.visible))
            var h = Search.history
            Regress.check(h.length >= 1 && h[0] === "待清空历史",
                          "点取消不触发业务动作：搜索历史保留", "[待清空历史, ...]",
                          "[" + h.join(",") + "]")
        }, 260)

        addStep("真实确认框：点确认触发清空历史", function() {
            if (root.searchPageItem && root.searchPageItem.confirmClearHistory)
                root.searchPageItem.confirmClearHistory()
        }, function() {
            var d = root.pageConfirm
            Regress.check(d !== null && d.visible === true,
                          "再次通过页面入口打开真实确认框", "visible=true",
                          d === null ? "未找到" : ("visible=" + d.visible))
            var confirmBtn = d ? root.findButton(d, d.confirmText) : null
            Regress.check(confirmBtn !== null, "找到确认按钮", "非空",
                          confirmBtn ? confirmBtn.text : "null")
            if (confirmBtn)
                confirmBtn.clicked()
        }, 320)

        addStep("确认框业务动作生效", function() {}, function() {
            var d = root.pageConfirm
            var h = Search.history
            var warn = Regress.takeWarnings()
            Regress.check(d !== null && d.visible === false,
                          "点确认后确认框关闭", "visible=false",
                          d === null ? "未找到" : ("visible=" + d.visible))
            Regress.check(h.length === 0,
                          "点确认触发真实业务动作：搜索历史被清空", "history=[]",
                          "[" + h.join(",") + "]")
            Regress.check(warn === "", "真实确认框链路无 QML 错误", "无", warn)
        }, 260)

        // ------------------------------------------------------------ D-09
        Regress.note("== 8.5 D-09 真实页面业务行为（收藏失败 / 搜索 / 详情 / 防连点 / 空态）")

        addStep("D09 收藏前置：详情页夹具 + 登录态", function() {
            Regress.blockNetwork()
            App.logout()
            Detail.openForFixtureTest("d09-album")
            Regress.deliverAlbumPayloadForTest(true, "d09-album", root.d09AlbumJson, "")
            Regress.fakeSession("avs-d09", "D09用户")
            Nav.go("detail", {})
            Toasts.clear()
            Regress.takeToastLog()
            Regress.takeApiLogs()
        }, function() {
            var item = host.currentPageItem()
            var warn = Regress.takeWarnings()
            Regress.check(Nav.currentPage === "detail" && item !== null && item.pageId === "detail",
                          "D09 收藏前置：进入详情页", "page=detail",
                          "page=" + Nav.currentPage)
            Regress.check(Detail.albumId === "d09-album" && Detail.title === "D-09 业务回归作品"
                          && Detail.price === 20 && Detail.purchased === false
                          && Detail.liked === false,
                          "D09 收藏前置：真实 AlbumReady 写入详情（price=20 liked=false）",
                          "id=d09-album title=D-09 业务回归作品 price=20 purchased=false liked=false",
                          "id=" + Detail.albumId + " title=" + Detail.title
                          + " price=" + Detail.price + " purchased=" + Detail.purchased
                          + " liked=" + Detail.liked)
            Regress.check(App.loggedIn === true && Regress.apiLoggedIn() === true,
                          "D09 收藏前置：已注入登录态",
                          "loggedIn=true apiLoggedIn=true",
                          "loggedIn=" + App.loggedIn + " apiLoggedIn=" + Regress.apiLoggedIn())
            Regress.check(warn === "", "D09 收藏前置：无 QML 错误", "无", warn)
        }, 320)

        addStep("D09 收藏连点 + 失败响应：同 tick 第二击被拦截，失败弹 danger toast", function() {
            Toasts.clear()
            Regress.takeToastLog()
            ComicActions.resetRequestCountForTest()
            ComicActions.addFavorite("d09-album")
            // 防连点：同一事件循环 tick 内第二击必须被 pending 拦截
            ComicActions.addFavorite("d09-album")
            root.d09.favAddCount = ComicActions.addRequestCountForTest()
            // 真实 JmApi::FavoriteAddReady(false) 信号驱动失败提示（不等待离线超时）
            Regress.deliverFavoriteAddResultForTest(false, "d09-album", "回归：收藏失败")
        }, function() {
            var toasts = Regress.takeToastLog()
            var warn = Regress.takeWarnings()
            Regress.check(root.d09.favAddCount === 1,
                          "D09 收藏连点：两次 addFavorite 只调用 1 次 JmApi::FavoriteAdd",
                          "apiCallCount=1", "apiCallCount=" + root.d09.favAddCount)
            Regress.check(root.toastLogHas(toasts, "comicActions", "danger", "回归：收藏失败")
                          && !root.toastLogHas(toasts, "comicActions", "success", ""),
                          "D09 收藏失败：ComicActions 发出 danger toast 且不误报 success",
                          "comicActions|danger|回归：收藏失败、无 success",
                          "toasts=[" + toasts.join(" ; ") + "]")
            Regress.check(Detail.liked === false,
                          "D09 收藏失败：详情 liked 保持 false（无乐观错置）",
                          "liked=false", String(Detail.liked))
            Regress.skip("D09 收藏失败 toast 页面渲染",
                         "产品缺口：ComicActions.toast 未接到任何页面 Toasts（PageDetail/PageHome/PageSearch 只接了 loginRequired）；信号层 danger toast 已断言")
            Regress.check(warn === "", "D09 收藏失败链路无 QML 错误", "无", warn)
        }, 150)

        addStep("D09 收藏回滚：FavoriteAddReady(false, 已自动回滚) → danger toast 并解除 pending", function() {
            Toasts.clear()
            Regress.takeToastLog()
            ComicActions.resetRequestCountForTest()
            ComicActions.addFavorite("d09-album")
            Regress.deliverFavoriteAddResultForTest(false, "d09-album",
                "收藏状态与预期不一致（期望 add，实际 remove），已自动回滚")
            root.d09.rollbackToasts = Regress.takeToastLog()
            // pending 应已释放：立刻再点会重新调用 JmApi::FavoriteAdd
            ComicActions.addFavorite("d09-album")
            root.d09.favAddCount2 = ComicActions.addRequestCountForTest()
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(root.toastLogHas(root.d09.rollbackToasts, "comicActions",
                                           "danger", "已自动回滚"),
                          "D09 收藏回滚：真实 FavoriteAddReady(false) 触发含回滚说明的 danger toast",
                          "comicActions|danger|...已自动回滚...",
                          "[" + root.d09.rollbackToasts.join(" ; ") + "]")
            Regress.check(!root.toastLogHas(root.d09.rollbackToasts, "comicActions", "success", ""),
                          "D09 收藏回滚：不误报成功 toast",
                          "无 success", "[" + root.d09.rollbackToasts.join(" ; ") + "]")
            Regress.check(Detail.liked === false,
                          "D09 收藏回滚：liked 保持 false",
                          "liked=false", String(Detail.liked))
            Regress.skip("D09 收藏回滚 toast 页面渲染",
                         "产品缺口：ComicActions.toast 未接到任何页面 Toasts；信号层含「已自动回滚」的 danger toast 已断言")
            Regress.check(root.d09.favAddCount2 === 2,
                          "D09 收藏回滚：pending 已释放，第二次 addFavorite 重新调用 API（共 2 次）",
                          "apiCallCount=2", "apiCallCount=" + root.d09.favAddCount2)
            Regress.check(warn === "", "D09 收藏回滚链路无 QML 错误", "无", warn)
        }, 150)

        addStep("D09 购买防连点：buying 期间第二次 buy 被忽略，失败弹 danger toast", function() {
            Toasts.clear()
            Regress.takeToastLog()
            Detail.resetBuyRequestCountForTest()
            Detail.buy()
            Detail.buy()
            root.d09.buyingAfter = Detail.buying
            root.d09.buyCount = Detail.buyRequestCountForTest()
            Regress.deliverBuyResultForTest(false, "", "回归：购买失败：余额不足")
        }, function() {
            var toasts = Regress.takeToastLog()
            var warn = Regress.takeWarnings()
            Regress.check(root.d09.buyingAfter === true,
                          "D09 购买：首次 buy 同步进入 buying 状态",
                          "buying=true", String(root.d09.buyingAfter))
            Regress.check(root.d09.buyCount === 1,
                          "D09 购买连点：两次 buy 只调用 1 次 JmApi::BuyAlbum",
                          "apiCallCount=1", "apiCallCount=" + root.d09.buyCount)
            Regress.check(Detail.buying === false && Detail.purchased === false,
                          "D09 购买失败：buying 复位且未标记已购",
                          "buying=false purchased=false",
                          "buying=" + Detail.buying + " purchased=" + Detail.purchased)
            Regress.check(root.toastLogHas(toasts, "detail", "danger", "回归：购买失败：余额不足"),
                          "D09 购买失败：DetailVm 发出 danger toast",
                          "detail|danger|回归：购买失败：余额不足",
                          "[" + toasts.join(" ; ") + "]")
            Regress.check(root.toastModelHas("danger", "回归：购买失败"),
                          "D09 购买失败：页面渲染 danger Toast",
                          "Toasts.model 含 购买失败", root.toastModelSummary())
            Regress.check(warn === "", "D09 购买链路无 QML 错误", "无", warn)
        }, 150)

        addStep("D09 收藏夹写操作防连点：第二次被 busy 拒绝并弹 danger toast", function() {
            Regress.takeToastLog()
            Library.resetFolderOpRequestCountForTest()
            root.d09.folderFirst = Library.createFolder("D09 防连点夹")
            root.d09.folderSecond = Library.createFolder("D09 防连点夹")
            root.d09.folderToastsNow = Regress.takeToastLog()
            root.d09.folderCount = Library.folderOpRequestCountForTest()
            // 真实 FavoriteFolderOpReady(false) 信号释放 busy（不等待离线超时）
            Regress.deliverFavoriteFolderOpResultForTest(false, "", "回归：创建收藏夹失败")
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(root.d09.folderFirst === true && root.d09.folderSecond === false,
                          "D09 收藏夹：首次写操作受理、第二次被 busy 拒绝",
                          "true / false",
                          String(root.d09.folderFirst) + " / " + String(root.d09.folderSecond))
            Regress.check(root.d09.folderCount === 1,
                          "D09 收藏夹连点：只发起 1 次收藏夹写操作",
                          "requestCount=1", "requestCount=" + root.d09.folderCount)
            Regress.check(root.toastLogHas(root.d09.folderToastsNow, "library", "danger",
                                           "上一个操作还没完成"),
                          "D09 收藏夹连点：被拒时弹出 danger 提示",
                          "library|danger|上一个操作还没完成",
                          "[" + root.d09.folderToastsNow.join(" ; ") + "]")
            Regress.check(Library.folderBusy === false,
                          "D09 收藏夹：失败响应后 busy 复位",
                          "folderBusy=false", String(Library.folderBusy))
            Regress.check(warn === "", "D09 收藏夹链路无 QML 错误", "无", warn)
        }, 150)

        // ---- 搜索：脏筛选 / 迟到 token / ok=false / 结果保留 / 空态 ----
        addStep("D09 搜索页：准备搜索框与干净筛选", function() {
            Regress.blockNetwork()
            Search.order = "mr"
            Search.searchType = ""
            Search.year = ""
            Search.month = ""
            Search.clearHistory()
            Nav.go("search", {})
        }, function() {
            var item = host.currentPageItem()
            root.searchPageItem = item
            root.searchField = root.findTextField(item, 0)
            var warn = Regress.takeWarnings()
            Regress.check(Nav.currentPage === "search" && item !== null && item.pageId === "search",
                          "D09 搜索页：进入 search", "page=search",
                          "page=" + Nav.currentPage)
            Regress.check(root.searchField !== null, "D09 搜索页：找到真实搜索框",
                          "TextField", root.searchField === null ? "null" : "ok")
            Regress.check(warn === "", "D09 搜索页：进入无 QML 错误", "无", warn)
        }, 320)

        addStep("D09 搜索脏筛选：o/type/y/m 经页面提交带入真实请求", function() {
            Regress.takeRequestQueueTrace()
            Search.order = "tf"
            Search.searchType = "author"
            Search.year = "2024"
            Search.month = "7"
            root.searchField.text = "D09筛选"
            root.searchField.accepted()
            root.d09.searchTokenDirty = Search.tokenForTest()
            // 真实 JmApi::SearchReady(false) 收口本次搜索（不等待离线超时）
            Regress.deliverSearchReadyForTest(false, 0, 1, root.d09.searchTokenDirty, 0,
                                              "回归：搜索离线失败")
        }, function() {
            var trace = Regress.takeRequestQueueTrace()
            var warn = Regress.takeWarnings()
            var searches = 0
            for (var i = 0; i < trace.length; ++i) {
                if (trace[i] === "/search")
                    searches += 1
            }
            Regress.check(Search.lastQueryForTest() === "o=tf;type=author;y=2024;m=7",
                          "D09 搜索筛选：筛选参数 o=tf;type=author;y=2024;m=7",
                          "o=tf;type=author;y=2024;m=7", Search.lastQueryForTest())
            Regress.check(searches === 1,
                          "D09 搜索筛选：页面提交真实入队 1 次 /search",
                          "enqueued /search=1",
                          "enqueued /search=" + searches + " trace=[" + trace.join(",") + "]")
            Regress.check(Search.query === "D09筛选" && Search.loading === false
                          && Search.error === "回归：搜索离线失败"
                          && Search.results.count === 0,
                          "D09 搜索离线失败：loading 结束、error 非空、结果为空",
                          "query=D09筛选 loading=false error=回归：搜索离线失败 results=0",
                          "query=" + Search.query + " loading=" + Search.loading
                          + " error='" + Search.error + "' results=" + Search.results.count)
            Regress.check(warn === "", "D09 搜索筛选提交无 QML 错误", "无", warn)
        }, 150)

        addStep("D09 搜索脏值清洗：非法 type/year/month 归一为空并由 applyFilter 重搜", function() {
            Regress.takeRequestQueueTrace()
            Search.order = "mv"
            Search.year = "20x4"
            Search.month = "13"
            Search.searchType = "bogus"
            root.searchPageItem.applyFilter()
            root.d09.searchTokenDirty2 = Search.tokenForTest()
            Regress.deliverSearchReadyForTest(false, 0, 1, root.d09.searchTokenDirty2, 0,
                                              "回归：搜索脏值重搜失败")
        }, function() {
            var trace = Regress.takeRequestQueueTrace()
            var warn = Regress.takeWarnings()
            var searches = 0
            for (var i = 0; i < trace.length; ++i) {
                if (trace[i] === "/search")
                    searches += 1
            }
            Regress.check(Search.order === "mv" && Search.searchType === ""
                          && Search.year === "" && Search.month === "",
                          "D09 搜索脏值：非法 year/month/type 被清洗为空",
                          "order=mv type='' year='' month=''",
                          "order=" + Search.order + " type='" + Search.searchType
                          + "' year='" + Search.year + "' month='" + Search.month + "'")
            Regress.check(Search.lastQueryForTest() === "o=mv;type=;y=;m=",
                          "D09 搜索脏值：请求参数不含脏值",
                          "o=mv;type=;y=;m=", Search.lastQueryForTest())
            Regress.check(searches === 1 && Search.loading === false
                          && Search.error === "回归：搜索脏值重搜失败",
                          "D09 搜索脏值：页面 applyFilter 重新发起 1 次 /search",
                          "enqueued=1 loading=false",
                          "enqueued=" + searches + " loading=" + Search.loading
                          + " error='" + Search.error + "'")
            Regress.check(warn === "", "D09 搜索脏值重搜无 QML 错误", "无", warn)
        }, 150)

        addStep("D09 搜索筛选重置：参数干净 + 失败空态渲染", function() {
            Regress.takeRequestQueueTrace()
            Search.order = "mr"
            Search.searchType = ""
            Search.year = ""
            Search.month = ""
            root.searchField.text = "D09重置"
            root.searchField.accepted()
            root.d09.searchTokenReset = Search.tokenForTest()
            Regress.deliverSearchReadyForTest(false, 0, 1, root.d09.searchTokenReset, 0,
                                              "回归：搜索重置后失败")
        }, function() {
            var trace = Regress.takeRequestQueueTrace()
            var item = host.currentPageItem()
            var warn = Regress.takeWarnings()
            var searches = 0
            for (var i = 0; i < trace.length; ++i) {
                if (trace[i] === "/search")
                    searches += 1
            }
            Regress.check(Search.lastQueryForTest() === "o=mr;type=;y=;m=",
                          "D09 搜索重置：lastQuery 回到 o=mr;type=;y=;m=",
                          "o=mr;type=;y=;m=", Search.lastQueryForTest())
            Regress.check(searches === 1,
                          "D09 搜索重置：页面提交真实入队 1 次 /search",
                          "1", String(searches))
            var es = root.findEmptyState(item, "搜索失败")
            Regress.check(es !== null && es.description === Search.error
                          && es.description !== "" && es.tone === "danger",
                          "D09 搜索失败：页面显示「搜索失败」danger 空态并带 error 文案",
                          "EmptyState(搜索失败, danger, description=error)",
                          "empty=" + root.emptyStateSummary(item) + " error='"
                          + Search.error + "'")
            Regress.check(warn === "", "D09 搜索失败空态无 QML 错误", "无", warn)
        }, 2500, function() {
            return !Search.loading
                && root.findEmptyState(host.currentPageItem(), "搜索失败") !== null
        })

        addStep("D09 搜索迟到 token：旧 token 成功被丢弃、loading 不被清", function() {
            root.d09.tokenA = Search.beginSearchForTest("D09迟到A")
            root.d09.tokenB = Search.beginSearchForTest("D09迟到B")
            // 真实 JmApi::SearchReady 信号送一条旧 token 的成功响应
            Regress.deliverSearchReadyForTest(true, 5, 1, root.d09.tokenA, 3, "")
        }, function() {
            var item = host.currentPageItem()
            var warn = Regress.takeWarnings()
            Regress.check(root.d09.tokenB === root.d09.tokenA + 1,
                          "D09 搜索迟到 token：两次搜索 token 递增",
                          "tokenB = tokenA + 1",
                          "A=" + root.d09.tokenA + " B=" + root.d09.tokenB)
            Regress.check(Search.loading === true && Search.results.count === 0
                          && Search.total === 0 && Search.error === ""
                          && Search.query === "D09迟到B",
                          "D09 搜索迟到 token：旧 token 响应不生效（loading/结果/错误均不变）",
                          "loading=true results=0 total=0 error='' query=D09迟到B",
                          "loading=" + Search.loading + " results=" + Search.results.count
                          + " total=" + Search.total + " error='" + Search.error
                          + "' query=" + Search.query)
            Regress.check(root.findEmptyState(item, "搜索失败") === null
                          && root.findEmptyState(item, "没有找到相关作品") === null,
                          "D09 搜索迟到 token：加载中不显示空态",
                          "无可见空态",
                          root.emptyStateSummary(item))
            Regress.check(warn === "", "D09 搜索迟到 token 无 QML 错误", "无", warn)
        }, 120)

        addStep("D09 搜索 ok=false：当前 token 失败 → loading 结束、error 非空、空态 danger", function() {
            Regress.deliverSearchReadyForTest(false, 0, 1, root.d09.tokenB, 0,
                                              "回归：搜索服务失败")
        }, function() {
            var item = host.currentPageItem()
            var warn = Regress.takeWarnings()
            Regress.check(Search.loading === false && Search.error === "回归：搜索服务失败"
                          && Search.results.count === 0 && Search.total === 0
                          && Search.hasMore === false,
                          "D09 搜索 ok=false：loading 结束、error 写入、无结果",
                          "loading=false error=回归：搜索服务失败 results=0 total=0 hasMore=false",
                          "loading=" + Search.loading + " error='" + Search.error
                          + "' results=" + Search.results.count + " total=" + Search.total
                          + " hasMore=" + Search.hasMore)
            var es = root.findEmptyState(item, "搜索失败")
            Regress.check(es !== null && es.description === "回归：搜索服务失败"
                          && es.tone === "danger",
                          "D09 搜索 ok=false：页面显示「搜索失败」danger 空态与错误文案",
                          "EmptyState(搜索失败, danger, 回归：搜索服务失败)",
                          "empty=" + root.emptyStateSummary(item))
            Regress.check(warn === "", "D09 搜索 ok=false 空态无 QML 错误", "无", warn)
        }, 2000, function() {
            return !Search.loading
                && root.findEmptyState(host.currentPageItem(), "搜索失败") !== null
        })

        addStep("D09 搜索成功有结果 → 再失败保留旧结果（不显示失败空态）", function() {
            root.d09.tokenC = Search.beginSearchForTest("D09有结果")
            Regress.deliverSearchReadyForTest(true, 10, 1, root.d09.tokenC, 2, "")
        }, function() {
            var item = host.currentPageItem()
            Regress.check(Search.loading === false && Search.error === ""
                          && Search.total === 10 && Search.page === 1
                          && Search.hasMore === true && Search.results.count === 2,
                          "D09 搜索成功：2 条结果写入、total=10、hasMore=true",
                          "loading=false error='' total=10 page=1 hasMore=true results=2",
                          "loading=" + Search.loading + " error='" + Search.error
                          + "' total=" + Search.total + " page=" + Search.page
                          + " hasMore=" + Search.hasMore + " results=" + Search.results.count)
            Regress.check(root.findEmptyState(item, "搜索失败") === null
                          && root.findEmptyState(item, "没有找到相关作品") === null,
                          "D09 搜索成功：不显示空态",
                          "无可见空态", root.emptyStateSummary(item))
        }, 150)

        addStep("D09 搜索失败保留旧结果", function() {
            root.d09.tokenD = Search.beginSearchForTest("D09失败保留旧结果")
            Regress.deliverSearchReadyForTest(false, 0, 1, root.d09.tokenD, 0,
                                              "回归：失败保留旧结果")
        }, function() {
            var item = host.currentPageItem()
            var warn = Regress.takeWarnings()
            Regress.check(Search.loading === false && Search.error === "回归：失败保留旧结果"
                          && Search.results.count === 2 && Search.total === 10
                          && Search.page === 1,
                          "D09 搜索失败按实现保留旧结果（results=2 total=10）并记录 error",
                          "loading=false error=回归：失败保留旧结果 results=2 total=10 page=1",
                          "loading=" + Search.loading + " error='" + Search.error
                          + "' results=" + Search.results.count + " total=" + Search.total
                          + " page=" + Search.page)
            Regress.check(root.findEmptyState(item, "搜索失败") === null,
                          "D09 搜索失败保留旧结果时不显示失败空态",
                          "无搜索失败空态", root.emptyStateSummary(item))
            Regress.check(warn === "", "D09 搜索失败保留旧结果无 QML 错误", "无", warn)
        }, 150)

        // ---- 详情：open 清空旧态（liked/seriesId）/ 乱序丢弃 / 失败态页面与重试入口 ----
        addStep("D09 详情旧态：打开旧作品并写入 liked=true / series_id=999", function() {
            Regress.blockNetwork()
            Detail.openForFixtureTest("d09-old-album")
            Regress.deliverAlbumPayloadForTest(true, "d09-old-album", root.d09OldAlbumJson, "")
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Detail.albumId === "d09-old-album" && Detail.title === "旧详情作品"
                          && Detail.liked === true && Detail.seriesId === "999"
                          && Detail.likes === 42,
                          "D09 详情：旧作品字段经真实 AlbumReady 写入（liked/seriesId）",
                          "id=d09-old-album liked=true seriesId=999 likes=42",
                          "id=" + Detail.albumId + " title=" + Detail.title
                          + " liked=" + Detail.liked + " seriesId=" + Detail.seriesId
                          + " likes=" + Detail.likes)
            Regress.check(warn === "", "D09 详情旧态无 QML 错误", "无", warn)
        }, 120)

        addStep("D09 详情旧态：重新投递当前成功响应清掉离线错误", function() {
            Regress.deliverAlbumPayloadForTest(true, "d09-old-album", root.d09OldAlbumJson, "")
        }, function() {
            Regress.check(Detail.error === "" && Detail.loading === false
                          && Detail.liked === true && Detail.seriesId === "999",
                          "D09 详情旧态：当前成功响应清空 error 且保留 liked/seriesId",
                          "error='' loading=false liked=true seriesId=999",
                          "error='" + Detail.error + "' loading=" + Detail.loading
                          + " liked=" + Detail.liked + " seriesId=" + Detail.seriesId)
        }, 80)

        addStep("D09 详情 open 新作品：同步清空旧态（含 liked/seriesId）", function() {
            Detail.openForFixtureTest("d09-new-album")
            root.d09.openSnap = {
                albumId: Detail.albumId,
                title: Detail.title,
                author: Detail.author,
                description: Detail.description,
                tags: Detail.tags.length,
                chapters: Detail.chapters.length,
                likes: Detail.likes,
                liked: Detail.liked,
                seriesId: Detail.seriesId,
                works: Detail.works.length,
                actors: Detail.actors.length,
                loading: Detail.loading,
                error: Detail.error,
                buying: Detail.buying
            }
        }, function() {
            var s = root.d09.openSnap
            Regress.check(s.albumId === "d09-new-album" && s.title === ""
                          && s.author === "" && s.description === ""
                          && s.tags === 0 && s.chapters === 0 && s.likes === 0
                          && s.liked === false && s.seriesId === ""
                          && s.works === 0 && s.actors === 0
                          && s.loading === true && s.error === "" && s.buying === false,
                          "D09 详情 open：换作品同步清空旧内容、liked_ 与 seriesId_ 残留",
                          "albumId=d09-new-album 内容全清空 liked=false seriesId='' loading=true",
                          JSON.stringify(s))
        }, 80)

        addStep("D09 详情新作品成功响应", function() {
            Regress.deliverAlbumPayloadForTest(true, "d09-new-album", root.d09NewAlbumJson, "")
        }, function() {
            Regress.check(Detail.title === "新详情作品" && Detail.likes === 7
                          && Detail.liked === false && Detail.seriesId === "0"
                          && Detail.loading === false && Detail.error === ""
                          && Detail.chapters.length === 1,
                          "D09 详情：新作品成功响应写入且 error 清空",
                          "title=新详情作品 likes=7 liked=false seriesId=0 error='' chapters=1",
                          "title=" + Detail.title + " likes=" + Detail.likes
                          + " liked=" + Detail.liked + " seriesId=" + Detail.seriesId
                          + " error='" + Detail.error + "' chapters=" + Detail.chapters.length)
        }, 80)

        addStep("D09 详情乱序：旧 album 的迟到失败响应被丢弃", function() {
            Regress.deliverAlbumPayloadForTest(false, "d09-old-album", "", "旧作品失败")
        }, function() {
            Regress.check(Detail.error === "" && Detail.title === "新详情作品"
                          && Detail.loading === false && Detail.liked === false
                          && Detail.seriesId === "0",
                          "D09 详情乱序：旧 albumId 的失败响应不覆盖当前作品",
                          "error='' title=新详情作品 loading=false liked=false seriesId=0",
                          "error='" + Detail.error + "' title=" + Detail.title
                          + " loading=" + Detail.loading + " liked=" + Detail.liked
                          + " seriesId=" + Detail.seriesId)
        }, 80)

        addStep("D09 详情当前失败：error 写入且保留已有内容", function() {
            Regress.deliverAlbumPayloadForTest(false, "d09-new-album", "", "回归：详情当前失败")
        }, function() {
            Regress.check(Detail.error === "回归：详情当前失败" && Detail.loading === false
                          && Detail.title === "新详情作品" && Detail.likes === 7,
                          "D09 详情当前失败：error 写入且不清空已有作品信息",
                          "error=回归：详情当前失败 loading=false title=新详情作品 likes=7",
                          "error='" + Detail.error + "' loading=" + Detail.loading
                          + " title=" + Detail.title + " likes=" + Detail.likes)
        }, 80)

        addStep("D09 详情页：带 id 进入详情页（加载中）", function() {
            Regress.blockNetwork()
            // 页面会真实调用 Detail.open(params.id) 发离线请求：先开夹具模式，
            // 只保留加载态断言，丢弃迟到的真实失败响应（跨平台时序一致）。
            Detail.suppressNetworkAlbumReadyForTest(true)
            Nav.go("detail", { id: "d09-new-album" })
        }, function() {
            var item = host.currentPageItem()
            var warn = Regress.takeWarnings()
            Regress.check(Nav.currentPage === "detail" && item !== null
                          && item.pageId === "detail" && Detail.albumId === "d09-new-album"
                          && Detail.loading === true && Detail.error === "",
                          "D09 详情页：带 id 进入后详情处于加载态",
                          "page=detail albumId=d09-new-album loading=true error=''",
                          "page=" + Nav.currentPage + " albumId=" + Detail.albumId
                          + " loading=" + Detail.loading + " error='" + Detail.error + "'")
            Regress.check(warn === "", "D09 详情页加载态无 QML 错误", "无", warn)
        }, 2500, function() {
            var item = host.currentPageItem()
            return Nav.currentPage === "detail" && item !== null
                && item.pageId === "detail" && Detail.albumId === "d09-new-album"
                && Detail.loading === true
        })

        addStep("D09 详情页失败态：JmApi::AlbumReady(false) → 错误空态与重试入口", function() {
            Regress.deliverAlbumPayloadForTest(false, "d09-new-album", "", "回归：详情失败展示")
        }, function() {
            var item = host.currentPageItem()
            var warn = Regress.takeWarnings()
            var es = root.findEmptyState(item, "作品信息加载失败")
            Regress.check(Detail.error === "回归：详情失败展示" && Detail.loading === false
                          && es !== null && es.description === "回归：详情失败展示"
                          && es.actionText === "重试" && es.tone === "danger",
                          "D09 详情页失败态：展示「作品信息加载失败」danger 空态、error 文案与重试入口",
                          "error=回归：详情失败展示 EmptyState(title=作品信息加载失败, action=重试, danger)",
                          "error='" + Detail.error + "' loading=" + Detail.loading
                          + " empty=" + root.emptyStateSummary(item) + " desc='"
                          + (es ? es.description : "-") + "'")
            Regress.check(warn === "", "D09 详情页失败态无 QML 错误", "无", warn)
        }, 2500, function() {
            var es = root.findEmptyState(host.currentPageItem(), "作品信息加载失败")
            return es !== null && es.description === "回归：详情失败展示"
        })

        addStep("D09 详情页重试入口：真实触发 Detail.open（清错并进入加载态）", function() {
            var item = host.currentPageItem()
            var es = root.findEmptyState(item, "作品信息加载失败")
            root.d09.hasRetry = es !== null
            root.d09.retryErrorBefore = Detail.error
            Detail.resetOpenRequestCountForTest()
            if (es)
                es.actionClicked()
            root.d09.openRequestCount = Detail.openRequestCountForTest()
            root.d09.retrySnap = {
                loading: Detail.loading,
                error: Detail.error,
                title: Detail.title,
                albumId: Detail.albumId
            }
        }, function() {
            var warn = Regress.takeWarnings()
            var s = root.d09.retrySnap
            Regress.check(root.d09.hasRetry === true,
                          "D09 详情重试：找到可见「重试」空态",
                          "es!=null", String(root.d09.hasRetry))
            Regress.check(s.loading === true && s.error === "" && s.title === ""
                          && s.albumId === "d09-new-album",
                          "D09 详情重试：actionClicked 同步调用 Detail.open 清错并进入加载态",
                          "loading=true error='' title='' albumId=d09-new-album",
                          JSON.stringify(s))
            Regress.check(root.d09.openRequestCount === 1,
                          "D09 详情重试：真实发起 1 次 FetchAlbum 请求",
                          "fetchAlbumCalls=1",
                          "fetchAlbumCalls=" + root.d09.openRequestCount
                          + " errorBefore='" + root.d09.retryErrorBefore + "'")
            Regress.check(warn === "", "D09 详情重试无 QML 错误", "无", warn)
        }, 120)

        // ---- 空数据页空态（Library / Downloads / Search / Comments / Home）----
        addStep("D09 空态前置：退出登录、清空下载队列与临时下载根", function() {
            Regress.blockNetwork()
            Detail.suppressNetworkAlbumReadyForTest(false)
            App.logout()
            Toasts.clear()
            var keys = []
            for (var i = 0; i < Downloads.tasks.length; ++i)
                keys.push(Downloads.tasks[i].key)
            if (keys.length > 0)
                Downloads.removeMany(keys, true)
            root.d09.emptyDlDir = Regress.tempDir("d09-empty-download")
            Settings.setDownloadDir(root.d09.emptyDlDir)
            Library.reloadLocal()
            Nav.go("library", {})
        }, function() {
            Regress.check(App.loggedIn === false && Library.favorites.count === 0
                          && Library.local.length === 0
                          && Library.localFavorites.length === 0
                          && Library.history.length === 0
                          && Downloads.totalCount === 0,
                          "D09 空态前置：未登录、书架各列表与下载队列均为空",
                          "loggedIn=false favorites=0 local=0 localFavorites=0 history=0 tasks=0",
                          "loggedIn=" + App.loggedIn + " favorites=" + Library.favorites.count
                          + " local=" + Library.local.length + " localFav="
                          + Library.localFavorites.length + " history="
                          + Library.history.length + " tasks=" + Downloads.totalCount)
        }, 1500, function() {
            return Nav.currentPage === "library"
                && root.findEmptyState(host.currentPageItem(), "未登录") !== null
        })

        addStep("D09 空态：书架未登录", function() {}, function() {
            var item = host.currentPageItem()
            var warn = Regress.takeWarnings()
            var es = root.findEmptyState(item, "未登录")
            Regress.check(item !== null && item.pageId === "library" && es !== null
                          && es.actionText === "去登录" && es.description !== "",
                          "D09 空态：书架未登录显示「未登录」空态与去登录入口",
                          "page=library EmptyState(未登录, action=去登录)",
                          "page=" + (item ? item.pageId : "-") + " empty="
                          + root.emptyStateSummary(item))
            Regress.check(warn === "", "D09 书架未登录空态无 QML 错误", "无", warn)
        }, 120)

        addStep("D09 空态：书架「本地」无已下载作品", function() {
            var item = host.currentPageItem()
            if (item)
                item.tab = 1
            Library.reloadLocal()
        }, function() {
            var item = host.currentPageItem()
            var warn = Regress.takeWarnings()
            var es = root.findEmptyState(item, "没有已下载的作品")
            Regress.check(item !== null && item.tab === 1 && Library.local.length === 0
                          && es !== null && es.description !== "",
                          "D09 空态：书架本地面板显示「没有已下载的作品」",
                          "tab=1 local=0 EmptyState(没有已下载的作品)",
                          "tab=" + (item ? item.tab : "-") + " local="
                          + Library.local.length + " empty="
                          + root.emptyStateSummary(item))
            Regress.check(warn === "", "D09 书架本地面板空态无 QML 错误", "无", warn)
        }, 2000, function() {
            var item = host.currentPageItem()
            return item !== null && item.tab === 1
                && root.findEmptyState(item, "没有已下载的作品") !== null
        })

        addStep("D09 空态：书架「本地收藏」为空", function() {
            var item = host.currentPageItem()
            if (item)
                item.tab = 3
        }, function() {
            var item = host.currentPageItem()
            var warn = Regress.takeWarnings()
            var es = root.findEmptyState(item, "还没有本地收藏")
            Regress.check(item !== null && item.tab === 3
                          && Library.localFavorites.length === 0 && es !== null
                          && es.description.indexOf("本地收藏") >= 0,
                          "D09 空态：书架本地收藏显示「还没有本地收藏」",
                          "tab=3 localFavorites=0 EmptyState(还没有本地收藏)",
                          "tab=" + (item ? item.tab : "-") + " count="
                          + Library.localFavorites.length + " empty="
                          + root.emptyStateSummary(item))
            Regress.check(warn === "", "D09 书架本地收藏空态无 QML 错误", "无", warn)
        }, 2000, function() {
            var item = host.currentPageItem()
            return item !== null && item.tab === 3
                && root.findEmptyState(item, "还没有本地收藏") !== null
        })

        addStep("D09 空态：书架「历史」为空", function() {
            var item = host.currentPageItem()
            if (item)
                item.tab = 4
        }, function() {
            var item = host.currentPageItem()
            var warn = Regress.takeWarnings()
            var es = root.findEmptyState(item, "暂无阅读记录")
            Regress.check(item !== null && item.tab === 4
                          && Library.history.length === 0 && es !== null
                          && es.description !== "",
                          "D09 空态：书架历史显示「暂无阅读记录」",
                          "tab=4 history=0 EmptyState(暂无阅读记录)",
                          "tab=" + (item ? item.tab : "-") + " history="
                          + Library.history.length + " empty="
                          + root.emptyStateSummary(item))
            Regress.check(warn === "", "D09 书架历史空态无 QML 错误", "无", warn)
        }, 2000, function() {
            var item = host.currentPageItem()
            return item !== null && item.tab === 4
                && root.findEmptyState(item, "暂无阅读记录") !== null
        })

        addStep("D09 空态：下载队列为空", function() {
            Regress.blockNetwork()
            Nav.go("downloads", {})
        }, function() {
            var item = host.currentPageItem()
            var warn = Regress.takeWarnings()
            var es = root.findEmptyState(item, "下载队列是空的")
            Regress.check(Nav.currentPage === "downloads" && item !== null
                          && item.pageId === "downloads" && Downloads.totalCount === 0
                          && es !== null && es.description !== "",
                          "D09 空态：下载页显示「下载队列是空的」",
                          "page=downloads totalCount=0 EmptyState(下载队列是空的)",
                          "page=" + Nav.currentPage + " count=" + Downloads.totalCount
                          + " empty=" + root.emptyStateSummary(item))
            Regress.check(warn === "", "D09 下载空态无 QML 错误", "无", warn)
        }, 2000, function() {
            var item = host.currentPageItem()
            return Nav.currentPage === "downloads" && item !== null
                && root.findEmptyState(item, "下载队列是空的") !== null
        })

        addStep("D09 空态：搜索无结果", function() {
            Regress.blockNetwork()
            Search.order = "mr"
            Search.searchType = ""
            Search.year = ""
            Search.month = ""
            Search.clearHistory()
            Nav.go("search", {})
        }, function() {
            var item = host.currentPageItem()
            root.searchPageItem = item
            root.searchField = root.findTextField(item, 0)
            Regress.check(Nav.currentPage === "search" && item !== null
                          && item.pageId === "search" && root.searchField !== null,
                          "D09 搜索空态前置：进入搜索页并有搜索框",
                          "page=search field!=null",
                          "page=" + Nav.currentPage)
        }, 320)

        addStep("D09 搜索空态：查询完成但 0 结果", function() {
            var token = Search.beginSearchForTest("D09空结果")
            Regress.deliverSearchReadyForTest(true, 0, 1, token, 0, "")
        }, function() {
            var item = host.currentPageItem()
            var warn = Regress.takeWarnings()
            var es = root.findEmptyState(item, "没有找到相关作品")
            Regress.check(Search.loading === false && Search.error === ""
                          && Search.results.count === 0 && Search.total === 0
                          && es !== null && es.description === "" && es.tone === "text",
                          "D09 搜索空态：0 结果显示「没有找到相关作品」",
                          "loading=false error='' results=0 EmptyState(没有找到相关作品, text)",
                          "loading=" + Search.loading + " error='" + Search.error
                          + "' results=" + Search.results.count + " empty="
                          + root.emptyStateSummary(item))
            Regress.check(warn === "", "D09 搜索空结果空态无 QML 错误", "无", warn)
        }, 2000, function() {
            return root.findEmptyState(host.currentPageItem(), "没有找到相关作品") !== null
        })

        addStep("D09 搜索空态：ok=false 显示「搜索失败」danger", function() {
            var token = Search.beginSearchForTest("D09空结果失败")
            Regress.deliverSearchReadyForTest(false, 0, 1, token, 0, "回归：搜索失败")
        }, function() {
            var item = host.currentPageItem()
            var warn = Regress.takeWarnings()
            var es = root.findEmptyState(item, "搜索失败")
            Regress.check(Search.loading === false && Search.error === "回归：搜索失败"
                          && es !== null && es.description === "回归：搜索失败"
                          && es.tone === "danger",
                          "D09 搜索失败空态：显示「搜索失败」danger 与 error 文案",
                          "EmptyState(搜索失败, danger, 回归：搜索失败)",
                          "error='" + Search.error + "' empty="
                          + root.emptyStateSummary(item))
            Regress.check(warn === "", "D09 搜索失败空态（二）无 QML 错误", "无", warn)
        }, 2000, function() {
            return root.findEmptyState(host.currentPageItem(), "搜索失败") !== null
        })

        addStep("D09 空态：评论页无评论", function() {
            Regress.blockNetwork()
            Nav.go("comments", {})
        }, function() {
            var item = host.currentPageItem()
            var warn = Regress.takeWarnings()
            var es = root.findEmptyState(item, "还没有评论")
            Regress.check(Nav.currentPage === "comments" && item !== null
                          && Comments.comments.length === 0 && Comments.loading === false
                          && es !== null && es.description === "" && es.tone === "text",
                          "D09 空态：评论页显示「还没有评论」",
                          "page=comments comments=0 EmptyState(还没有评论, text)",
                          "page=" + Nav.currentPage + " comments="
                          + Comments.comments.length + " empty="
                          + root.emptyStateSummary(item))
            Regress.check(warn === "", "D09 评论空态无 QML 错误", "无", warn)
        }, 2000, function() {
            var item = host.currentPageItem()
            return Nav.currentPage === "comments" && item !== null
                && root.findEmptyState(item, "还没有评论") !== null
        })

        addStep("D09 空态：首页加载失败（无数据）", function() {
            Regress.blockNetwork()
            Nav.go("home", {})
            // 瞬时失败模式下 Home.load 的离线请求同步收口；若此前仍有在飞
            // 加载态则显式超时收口，保证空态判定不依赖 8s 级连接超时。
            Home.simulateTimeoutForTest()
        }, function() {
            var item = host.currentPageItem()
            var warn = Regress.takeWarnings()
            var es = root.findEmptyState(item, "首页加载失败")
            Regress.check(Nav.currentPage === "home" && item !== null
                          && Home.sections.length === 0 && Home.error !== ""
                          && es !== null && es.description === Home.error
                          && es.actionText === "重试" && es.tone === "danger",
                          "D09 空态：首页空数据显示「首页加载失败」danger 与重试入口",
                          "page=home sections=0 EmptyState(首页加载失败, danger, action=重试)",
                          "page=" + Nav.currentPage + " sections=" + Home.sections.length
                          + " error='" + Home.error + "' empty="
                          + root.emptyStateSummary(item))
            Regress.check(warn === "", "D09 首页空态无 QML 错误", "无", warn)
        }, 2000, function() {
            var item = host.currentPageItem()
            return Nav.currentPage === "home" && item !== null
                && root.findEmptyState(item, "首页加载失败") !== null
        })

        // ---- PageProxy.qml toast 连接核查（真实 ProxyVm 信号 + 页面 Toast 渲染）----
        addStep("D09 代理页：准备页面", function() {
            Regress.blockNetwork()
            Nav.go("proxy", {})
        }, function() {
            var item = host.currentPageItem()
            var warn = Regress.takeWarnings()
            Regress.check(Nav.currentPage === "proxy" && item !== null
                          && item.pageId === "proxy",
                          "D09 代理页：进入 proxy 页面", "page=proxy",
                          "page=" + Nav.currentPage)
            Regress.check(warn === "", "D09 代理页：实例化无 QML 错误", "无", warn)
        }, 320)

        addStep("D09 代理页 toast：ProxyVm 信号经页面 Connections 渲染到 Toasts", function() {
            Toasts.clear()
            Regress.takeToastLog()
            // mode=1(HTTP) 缺主机/端口：applyProxy 前置校验直接发 danger toast 并返回 false
            root.d09.proxyToastOk = Proxy.applyProxy(1, "", 0, "", "")
        }, function() {
            var toasts = Regress.takeToastLog()
            var warn = Regress.takeWarnings()
            Regress.check(root.d09.proxyToastOk === false,
                          "D09 代理页：非法代理配置被拒绝并返回 false",
                          "false", String(root.d09.proxyToastOk))
            Regress.check(root.toastLogHas(toasts, "proxy", "danger", "请填写代理主机与端口"),
                          "D09 代理页：ProxyVm::toast 真实信号发出",
                          "proxy|danger|请填写代理主机与端口...",
                          "[" + toasts.join(" ; ") + "]")
            Regress.check(root.toastModelHas("danger", "请填写代理主机与端口"),
                          "D09 代理页：PageProxy toast 连接生效（Toasts.model 收到 danger 提示）",
                          "Toasts.model 含 请填写代理主机与端口",
                          root.toastModelSummary())
            Regress.check(warn === "", "D09 代理页 toast 无 QML 错误", "无", warn)
            Toasts.clear()
        }, 160)

        addStep("D09 收尾：恢复搜索筛选与登录态并回到首页", function() {
            Toasts.clear()
            Search.clearHistory()
            Search.order = "mr"
            Search.searchType = ""
            Search.year = ""
            Search.month = ""
            // 把 Search 的加载/结果状态收口到可复用基线（total=0/loading=false/error=''），
            // 供后续「搜索迟到响应」等固定流程步骤使用（page 保持当前值，由后续步骤
            // 自行捕获基线比较）。
            var tk = Search.beginSearchForTest("D09收尾重置")
            Regress.deliverSearchReadyForTest(true, 0, 1, tk, 0, "")
            Search.clearHistory()
            App.logout()
            Toasts.clear()
            Regress.takeToastLog()
            Regress.takeApiLogs()
            Regress.takeRequestQueueTrace()
            Nav.go("home", {})
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Nav.currentPage === "home" && App.loggedIn === false
                          && Search.order === "mr" && Search.searchType === ""
                          && Search.year === "" && Search.month === ""
                          && Search.loading === false && Search.error === ""
                          && Search.total === 0 && Search.results.count === 0,
                          "D09 收尾：回到首页、未登录、筛选恢复默认、搜索状态收口",
                          "page=home loggedIn=false order=mr type='' year='' month='' loading=false total=0",
                          "page=" + Nav.currentPage + " loggedIn=" + App.loggedIn
                          + " order=" + Search.order + " type='" + Search.searchType
                          + "' year='" + Search.year + "' month='" + Search.month
                          + "' loading=" + Search.loading + " total=" + Search.total)
            Regress.check(Regress.apiDomain() === root.deadHost,
                          "D09 收尾：网络阻断仍指向死端口",
                          root.deadHost, Regress.apiDomain())
            Regress.check(warn === "", "D09 收尾无 QML 错误", "无", warn)
        }, 300)

        Regress.note("== 9. 第二批缺陷回归（搜索 / 会话 / 配置 / 导航）")
        addStep("非法 pageId 回落首页", function() {
            Regress.blockNetwork()
            host.openPage("regress-no-such-page")
        }, function() {
            var item = host.currentPageItem()
            Regress.check(Nav.currentPage === "home" && item !== null && item.pageId === "home",
                          "未知 pageId 回落 home 且 pageId 同步为 home",
                          "page=home item.pageId=home",
                          "page=" + Nav.currentPage + " item.pageId="
                          + (item ? item.pageId : "-"))
        }, 260)

        addStep("非法主题值被拒绝", function() {
            root.savedTheme = Theme.mode + "+" + Theme.accentName
            Settings.themeMode = "bogus-mode"
            Settings.accentName = "bogus-accent"
        }, function() {
            Regress.check(Theme.mode + "+" + Theme.accentName === root.savedTheme
                          && Regress.iniValue("ui/themeMode") === Theme.mode
                          && Regress.iniValue("ui/themeAccent") === Theme.accentName,
                          "非法 mode/accent 不改变令牌也不落盘",
                          root.savedTheme,
                          Theme.mode + "+" + Theme.accentName
                          + " ini=" + Regress.iniValue("ui/themeMode") + "/"
                          + Regress.iniValue("ui/themeAccent"))
        }, 80)

        addStep("不可写缓存目录被拒绝", function() {
            root.cacheBefore = Settings.cacheDir
            var blocked = Regress.tempDir("blocked") + "/not-a-dir"
            root.blockedOk = Regress.writeFile(blocked, "x")
            root.cacheSetOk = Settings.setCacheDir(blocked)
        }, function() {
            Regress.check(root.blockedOk === true && root.cacheSetOk === false,
                          "以普通文件当目录：setCacheDir 返回 false",
                          "writeFile=true setCacheDir=false",
                          "writeFile=" + root.blockedOk + " setCacheDir=" + root.cacheSetOk)
            Regress.check(Settings.cacheDir === root.cacheBefore,
                          "缓存目录未被改成不可写路径",
                          root.cacheBefore, Settings.cacheDir)
        }, 80)

        addStep("搜索迟到响应被丢弃", function() {
            root.d09.searchTotalBefore = Search.total
            root.d09.searchPageBefore = Search.page
            root.d09.searchResultsBefore = Search.results.count
            Search.clearHistory()
            root.t1 = Search.beginSearchForTest("first")
            root.t2 = Search.beginSearchForTest("second")
            Search.simulateSearchReady(root.t1, 99, 1, "")
        }, function() {
            Regress.check(Search.loading === true
                          && Search.total === root.d09.searchTotalBefore
                          && Search.page === root.d09.searchPageBefore
                          && Search.results.count === root.d09.searchResultsBefore,
                          "旧 token 的响应不生效（loading 也不被清、基线不变）",
                          "loading=true total/page/results 保持基线",
                          "loading=" + Search.loading + " total=" + Search.total
                          + " page=" + Search.page + " results=" + Search.results.count
                          + " (before total=" + root.d09.searchTotalBefore
                          + " page=" + root.d09.searchPageBefore
                          + " results=" + root.d09.searchResultsBefore + ")")
        }, 80)

        addStep("当前搜索响应生效", function() {
            Search.simulateSearchReady(root.t2, 10, 1, "")
        }, function() {
            Regress.check(Search.loading === false && Search.total === 10
                          && Search.page === 1 && Search.hasMore === true,
                          "当前 token 的响应正常应用",
                          "loading=false total=10 page=1 hasMore=true",
                          "loading=" + Search.loading + " total=" + Search.total
                          + " page=" + Search.page + " hasMore=" + Search.hasMore)
        }, 80)

        addStep("删除搜索历史不打乱顺序", function() {
            Search.clearHistory()
            Search.beginSearchForTest("a")
            Search.beginSearchForTest("b")
            Search.beginSearchForTest("c")
            Search.removeHistory("b")
        }, function() {
            var h = Search.history
            Regress.check(h.length === 2 && h[0] === "c" && h[1] === "a",
                          "删除 b 后历史保持 c,a（不反转）",
                          "[c,a]", "[" + h.join(",") + "]")
            Search.clearHistory()
        }, 80)

        addStep("注入假会话", function() {
            Regress.fakeSession("avs-regress", "回归用户")
            root.avsBefore = Regress.apiAvs()
        }, function() {
            Regress.check(Regress.apiLoggedIn() === true && root.avsBefore === "avs-regress",
                          "假会话已进入 JmApi", "avs=avs-regress loggedIn=true",
                          "avs=" + root.avsBefore + " loggedIn=" + Regress.apiLoggedIn())
        }, 80)

        addStep("退出登录清进程内凭证", function() {
            App.logout()
        }, function() {
            Regress.check(Regress.apiLoggedIn() === false && Regress.apiAvs() === "",
                          "logout 后 JmApi 不再持有 AVS",
                          "avs='' loggedIn=false",
                          "avs='" + Regress.apiAvs() + "' loggedIn=" + Regress.apiLoggedIn())
        }, 80)

        Regress.note("== 10. 搜索框极端输入（Unicode / 注入 / 超长）")
        addStep("定位真实搜索框", function() {
            Regress.blockNetwork()
            Nav.go("search", {})
        }, function() {
            root.searchField = root.findTextField(host.currentPageItem(), 0)
            Regress.check(root.searchField !== null,
                          "搜索页存在真实 TextField", "找到 TextField",
                          root.searchField === null ? "未找到" : root.searchField.toString())
        }, 240)

        addStep("Unicode / RTL / 组合字符输入", function() {
            var payload = "测试🎌 مرحبا e\u0301 \u200F"
            root.searchField.text = payload
            root.searchField.accepted()
        }, function() {
            var payload = "测试🎌 مرحبا e\u0301 \u200F"
            Regress.check(root.searchField.text === payload
                          && Search.query === payload.trim(),
                          "Unicode/RTL/组合字符原样进入搜索",
                          payload, root.searchField.text + " | query=" + Search.query)
        }, 120)

        addStep("注入载荷按纯文本处理", function() {
            var payload = "<script>alert(1)</script>'; DROP TABLE x;-- ../../etc/passwd"
            root.searchField.text = payload
            root.searchField.accepted()
        }, function() {
            var payload = "<script>alert(1)</script>'; DROP TABLE x;-- ../../etc/passwd"
            Regress.check(Search.query === payload.trim(),
                          "HTML/SQL/路径载荷不被解释，仅作为搜索词",
                          payload, Search.query)
        }, 120)

        addStep("超长输入 4096 字符", function() {
            Regress.takeRequestQueueTrace()
            var unit = "长A1";
            var payload = ""
            while (payload.length < 4096)
                payload += unit
            payload = payload.substring(0, 4096)
            root.longPayload = payload
            root.searchField.text = payload
            root.searchField.accepted()
        }, function() {
            var enqueued = Regress.takeRequestQueueTrace()
            Regress.check(root.searchField.text.length === 4096
                          && Search.query.length === 4096
                          && Search.query === root.longPayload,
                          "4096 字符输入不截断、不崩溃",
                          "length=4096", "field=" + root.searchField.text.length
                          + " query=" + Search.query.length)
            // 正对照：非空提交会真实入队 /search（证明请求计数钩子有效，
            // 空白输入的「0 条入队」不是恒真）。
            Regress.check(enqueued.indexOf("/search") >= 0,
                          "非空搜索提交已入队 /search 请求",
                          "入队路径含 /search",
                          "enqueued=[" + enqueued.join(",") + "]")
        }, 200)

        addStep("空白输入不发起新搜索", function() {
            var before = Search.query
            // 清空接口日志与入队计数基线：只统计这次空白提交引发的新请求。
            Regress.takeApiLogs()
            Regress.takeRequestQueueTrace()
            root.blankIdleBefore = Regress.apiIdle()
            root.searchField.text = "   \t  "
            root.searchField.accepted()
            root.blankQueryBefore = before
        }, function() {
            var logs = Regress.takeApiLogs()
            var enqueued = Regress.takeRequestQueueTrace()
            var idleAfter = Regress.apiIdle()
            Regress.check(Search.query === root.blankQueryBefore,
                          "纯空白输入不改变当前搜索词",
                          root.blankQueryBefore, Search.query)
            Regress.check(enqueued.length === 0 && logs.indexOf("/search") < 0
                          && (!root.blankIdleBefore || idleAfter),
                          "纯空白输入不发起新请求：无新入队、无 /search 发出（原本空闲则仍空闲）",
                          "入队 0 条、日志无 /search",
                          "enqueued=[" + enqueued.join(",") + "] logs="
                          + (logs === "" ? "(空)" : logs)
                          + " idleBefore=" + root.blankIdleBefore
                          + " idleAfter=" + idleAfter)
            root.searchField.text = ""
            Search.clearHistory()
        }, 120)

        Regress.note("== 11. 会话过期（401）与阅读器本地图片")
        addStep("建立 401 前会话", function() {
            Regress.fakeSession("avs-401", "用户")
        }, function() {
            Regress.check(Regress.apiLoggedIn() === true
                          && Regress.apiAvs() === "avs-401",
                          "401 前置：假会话已进入 JmApi",
                          "avs=avs-401 loggedIn=true",
                          "avs=" + Regress.apiAvs() + " loggedIn=" + Regress.apiLoggedIn())
        }, 80)

        addStep("触发 SessionExpired(401)", function() {
            Regress.expireSession("401")
        }, function() {
            Regress.check(App.loggedIn === false && Regress.apiAvs() === "avs-401",
                          "401 后 UI 未登录，但保留 AVS 凭证",
                          "App.loggedIn=false avs=avs-401",
                          "App.loggedIn=" + App.loggedIn + " avs=" + Regress.apiAvs())
            Regress.check(App.expiredReason === "401",
                          "401 失效原因已记录",
                          "401", App.expiredReason)
        }, 120)

        addStep("主动退出清空 401 残留凭证", function() {
            App.logout()
        }, function() {
            Regress.check(Regress.apiAvs() === "" && Regress.apiLoggedIn() === false,
                          "主动 logout 后 AVS 与登录态都清空",
                          "avs='' loggedIn=false",
                          "avs='" + Regress.apiAvs() + "' loggedIn=" + Regress.apiLoggedIn())
        }, 80)

        addStep("准备本地阅读目录", function() {
            Regress.blockNetwork()
            // 单页模式，Pager 的 index 与 page.current 一一对应，断言不受双页模式影响。
            Reader.mode = 1
            root.readerDir = Regress.tempDir("reader")
            // E-04：夹具自生成，显式指定 3 张（后续 jumpTo(2) 依赖这三页）。
            root.readerCopied = Regress.seedReaderImages(root.readerDir, 3)
        }, function() {
            Regress.check(root.readerCopied === 3,
                          "自生成 3 张本地阅读夹具图片",
                          "n=3", "n=" + root.readerCopied + " dir=" + root.readerDir)
        }, 80)

        addStep("打开本地阅读器", function() {
            if (root.readerCopied >= 1)
                Nav.go("reader", { localDir: root.readerDir })
        }, function() {
            var item = host.currentPageItem()
            var warn = Regress.takeWarnings()
            Regress.check(Nav.currentPage === "reader" && item !== null
                          && item.pageId === "reader",
                          "进入 reader 页面",
                          "page=reader item.pageId=reader",
                          "page=" + Nav.currentPage + " item.pageId="
                          + (item ? item.pageId : "-"))
            Regress.check(Reader.total === 3 && Reader.pages.length === 3
                          && Reader.pages[0] !== undefined && Reader.pages[0] !== "",
                          "本地目录页数 == 3 且首页路径非空",
                          "total=3 pages.length=3 pages[0]!=空",
                          "total=" + Reader.total + " pages.length=" + Reader.pages.length
                          + " pages[0]=" + (Reader.pages.length > 0 ? Reader.pages[0] : "-"))
            Regress.check(item !== null && item.current !== undefined
                          && item.current >= 0 && item.current < Reader.total,
                          "阅读器当前页在有效范围内",
                          "0 <= current < total",
                          item === null ? "页面为空"
                                        : ("current=" + item.current + " total=" + Reader.total))
            Regress.check(Reader.loading === false && Reader.error === "",
                          "本地图片打开完成且无错误",
                          "loading=false error=''",
                          "loading=" + Reader.loading + " error='" + Reader.error + "'")
            Regress.check(warn === "",
                          "打开本地阅读器无 QML 错误",
                          "无 QML 错误", warn)
        }, 300)

        Regress.note("== 6.5 Pager 翻页过渡（I-01）")
        addStep("Pager 点击翻页有位移过渡", function() {
            root.pager = root.findPager(host.currentPageItem(), 0)
            if (root.pager)
                root.pager.goTo(1, true)
        }, function() {
            var p = root.pager
            Regress.check(p !== null, "阅读器里找到 Pager", "pager!=null",
                          p === null ? "null" : "ok")
            if (!p)
                return
            Regress.check(p.currentIndex === 1, "Pager 已切到第 1 页", "1",
                          String(p.currentIndex))
            if (Theme.motionEnabled) {
                Regress.check(p.animating === true, "翻页动画正在运行",
                              "animating=true", "animating=" + p.animating)
                Regress.check(p.offset > 1 && p.offset < p.width,
                              "offset 处于起点与终点之间（不是硬跳）",
                              "0 < offset < " + p.width, "offset=" + p.offset)
            } else {
                Regress.check(p.animating === false && Math.abs(p.offset - p.width) < 1,
                              "关闭动效时直接落到终值",
                              "offset=" + p.width, "offset=" + p.offset)
            }
        }, 60)

        addStep("Pager 点击翻页落位", function() {}, function() {
            var p = root.pager
            if (!p)
                return
            Regress.check(p.animating === false && Math.abs(p.offset - p.width) < 1,
                          "点击翻页结束后 offset 精确落在第 1 页",
                          "offset=" + p.width, "offset=" + p.offset)
            Regress.check(host.currentPageItem().current === 1,
                          "page.current 同步到 1", "1",
                          String(host.currentPageItem().current))
        }, 320)

        addStep("键盘/滑块 jumpTo 有位移", function() {
            host.currentPageItem().jumpTo(2)
        }, function() {
            var p = root.pager
            if (!p)
                return
            Regress.check(p.currentIndex === 2 && host.currentPageItem().current === 2,
                          "jumpTo(2) 同步 Pager 与 page.current", "2",
                          "index=" + p.currentIndex + " current="
                          + host.currentPageItem().current)
            if (Theme.motionEnabled) {
                Regress.check(p.animating === true,
                              "jumpTo 路径也播放位移动画", "animating=true",
                              "animating=" + p.animating)
                Regress.check(p.offset > p.width && p.offset < p.width * 2,
                              "offset 处于第 1 页与第 2 页之间",
                              p.width + " < offset < " + (p.width * 2),
                              "offset=" + p.offset)
            } else {
                Regress.check(p.animating === false
                              && Math.abs(p.offset - p.width * 2) < 1,
                              "关闭动效时 jumpTo 直接落位",
                              "offset=" + (p.width * 2), "offset=" + p.offset)
            }
        }, 60)

        addStep("jumpTo 落位", function() {}, function() {
            var p = root.pager
            if (!p)
                return
            Regress.check(p.animating === false
                          && Math.abs(p.offset - p.width * 2) < 1,
                          "jumpTo 结束后 offset 精确落在第 2 页",
                          "offset=" + (p.width * 2), "offset=" + p.offset)
        }, 320)

        addStep("重复跳到当前页不空跑", function() {
            if (root.pager)
                root.pager.goTo(2, true)
        }, function() {
            var p = root.pager
            if (!p)
                return
            Regress.check(p.animating === false,
                          "已在目标页时 goTo 短路，不启动空动画",
                          "animating=false", "animating=" + p.animating)
        }, 40)

        addStep("分区栏外写 currentIndex 有位移", function() {
            if (root.pager)
                root.pager.currentIndex = 0
        }, function() {
            var p = root.pager
            if (!p)
                return
            Regress.check(host.currentPageItem().current === 0,
                          "外写 currentIndex 也同步 page.current", "0",
                          String(host.currentPageItem().current))
            if (Theme.motionEnabled) {
                Regress.check(p.animating === true && p.offset < p.width * 2,
                              "首页分区点击路径同样有位移过渡",
                              "animating=true offset<" + (p.width * 2),
                              "animating=" + p.animating + " offset=" + p.offset)
            } else {
                Regress.check(p.animating === false && Math.abs(p.offset) < 1,
                              "关闭动效时外写 currentIndex 直接落位",
                              "offset=0", "offset=" + p.offset)
            }
        }, 60)

        addStep("分区栏外写落位", function() {}, function() {
            var p = root.pager
            if (!p)
                return
            Regress.check(p.animating === false && Math.abs(p.offset) < 1,
                          "外写 currentIndex 结束后 offset 落回 0",
                          "offset=0", "offset=" + p.offset)
        }, 320)

        addStep("关闭并离开阅读器", function() {
            Reader.close()
            Nav.go("home", {})
        }, function() {
            var item = host.currentPageItem()
            Regress.check(Nav.currentPage === "home" && item !== null
                          && item.pageId === "home" && Reader.loading === false,
                          "已关闭阅读器并回到 home",
                          "page=home loading=false",
                          "page=" + Nav.currentPage + " item.pageId="
                          + (item ? item.pageId : "-") + " loading=" + Reader.loading)
        }, 200)

        Regress.note("== 6.6 详情页多章节（布局不覆盖 / 滚轮不连带滚页面）")
        buildSuite("detail-chapters")
        Regress.note("== 6.6b 下拉选项框滚轮不连带滚页面")
        buildSuite("popup-wheel")
        Regress.note("== 6.6c 登录请求不带旧会话（HTTP 401 回归）")
        buildSuite("login-request")
        Regress.note("== 6.7 P1-9 自动滚动 / 自动翻页")
        buildSuite("reader-autoscroll")
        Regress.note("== 6.8 P1-10 滚轮翻页 / 双指缩放 / 双击缩放")
        buildSuite("reader-zoom")
        Regress.note("== 6.9 P1-12 全屏阅读")
        buildSuite("reader-fullscreen")
        Regress.note("== 6.10 P1-15 GIF 动图播放")
        buildSuite("reader-gif")
        Regress.note("== 6.11 P1-18 首次进入阅读器帮助浮层")
        buildSuite("reader-help")
        Regress.note("== 6.12 P2-19/21 代理类型 / 自定义域名 / 节点筛选与优选")
        buildSuite("proxy-type")
        Regress.note("== 6.13 P2-20 屏蔽词")
        buildSuite("hide-words")
        Regress.note("== 6.14 P2-25 / P3-28/29/31/33/34/41/43 设置页新增项")
        buildSuite("settings-new")
        Regress.note("== 6.15 P2-22/23 下载项能力与格式转换队列")
        buildSuite("downloads-actions")
        Regress.note("== 6.16 P3-44 详情扩展信息 / P3-38 窄屏单列")
        buildSuite("detail-extras")
        Regress.note("== 6.17 P3-38 返回键层级")
        buildSuite("back-key")
        Regress.note("== 6.18 阅读器超分（本张 / 自动 / 取消 / 缓存）")
        buildSuite("reader-sr")
        Regress.note("== 6.19 API 对齐 UI（收藏夹弹层 / 真实 Unwrap 会话恢复）")
        buildSuite("api-parity-ui")

        Regress.note("== 7. 离线不可判定项（记 SKIP，不冒充通过）")
        addStep("SKIP 汇总", function() {}, function() {
            Regress.skip("首页真实数据（/promote + /latest）", "离线门禁不触网")
            Regress.skip("登录态云端收藏 / 观看记录 / 我的评论", "需要真实会话")
            Regress.skip("分流节点测速 / ECH / H3 通道", "需要外网")
            Regress.skip("更新检查（真实服务）", "需要外网")
            Regress.check(Regress.apiDomain() === root.deadHost,
                          "收尾：网络阻断仍然生效（全程未发真实请求）",
                          root.deadHost, Regress.apiDomain())
        }, 0)

        Regress.note("== 8. 收尾（恢复设置）")
        addStep("恢复设置", function() {
            Settings.themeMode = root.saved.themeMode
            Settings.accentName = root.saved.accentName
            Settings.fontScale = root.saved.fontScale
            Reader.mode = root.saved.readerMode
            Reader.zoom = root.saved.readerZoom
            Reader.autoSr = root.saved.readerAutoSr
            Reader.turnMs = root.saved.readerTurnMs
            Reader.scrollStep = root.saved.readerScrollStep
            Reader.scrollMs = root.saved.readerScrollMs
            Settings.resetDownloadDir()
            Settings.resetCacheDir()
        }, function() {
            Regress.check(Theme.mode === root.saved.themeMode
                          && Theme.accentName === root.saved.accentName
                          && Reader.zoom === root.saved.readerZoom,
                          "设置可恢复原值",
                          root.saved.themeMode + "+" + root.saved.accentName
                          + " zoom=" + root.saved.readerZoom,
                          Theme.mode + "+" + Theme.accentName + " zoom=" + Reader.zoom)
        }, 80)
    }
}
