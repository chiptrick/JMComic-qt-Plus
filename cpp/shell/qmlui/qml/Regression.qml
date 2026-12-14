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

    property int confirmedCount: 0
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
    property int proxyToastCount: 0
    property string proxySelectedBefore: ""
    property int categoryTotalBefore: -1

    readonly property string fakeAlbum: "regress-album"
    readonly property string fakeChapter: "regress-chapter"
    readonly property string fakeKey: fakeAlbum + "/" + fakeChapter
    readonly property string deadHost: "127.0.0.1:1"

    // 危险操作确认框：与页面里用的是同一个组件，danger=true 时默认聚焦「取消」。
    // 隐藏探针：只用于验证加载指示器的淡出时序，不参与页面布局。
    AppBusy {
        id: busyProbe
        x: -1000
        y: -1000
        size: 16
        running: false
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

    Connections {
        target: Proxy
        function onToast(text, tone) { root.proxyToastCount += 1 }
    }

    ConfirmDialog {
        id: dangerConfirm
        title: qsTr("删除下载任务")
        message: qsTr("回归用确认框：只打开与关闭，不会真的删任何东西。")
        confirmText: qsTr("删除")
        danger: true
        onConfirmed: root.confirmedCount += 1
    }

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
            wait: 260,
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
                // system 模式的深浅跟随系统，这里只要求它自洽且令牌齐全。
                var expectDark = mode === "dark" ? true : (mode === "light" ? false : Theme.dark)
                var expectName = (expectDark ? "dark_" : "light_") + accent
                Regress.check(Theme.dark === expectDark && Theme.themeName === expectName
                              && Theme.bg.toString() !== "" && Theme.accent.toString() !== ""
                              && Theme.text.toString() !== "",
                              "主题 " + key + " 令牌随之变化",
                              expectName, Theme.themeName)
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

    function gridWidthStep(w) {
        return {
            name: "作品网格 " + w + "dp",
            wait: 220,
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
                // 窄屏（<600dp）单列；其余宽度至少两列
                var expected = w < 600
                               ? 1
                               : Math.max(2, Math.floor(w / (r.minCellWidth + r.spacing)))
                Regress.check(r.columns === expected,
                              "[GRID] " + w + "dp 计算列数",
                              String(expected), String(r.columns))
                Regress.check(r.capacity === r.columns,
                              "[GRID] " + w + "dp GridView 实际容量",
                              String(r.columns), "capacity=" + r.capacity
                              + " cellWidth=" + r.cellWidth)
                Regress.check(r.firstRow === r.columns,
                              "[GRID] " + w + "dp 第一行实际 delegate 数",
                              String(r.columns), "firstRow=" + r.firstRow
                              + " children=" + r.contentChildren + "/" + r.viewCount
                              + " minY=" + r.minY + " x=[" + r.firstXs + "]")
                var gap = r.width - r.rightEdge
                var limit = r.spacing + r.columns + 2
                Regress.check(gap >= 0 && gap <= limit,
                              "[GRID] " + w + "dp 右侧余量",
                              "0.." + limit, "gap=" + gap.toFixed(1))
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
            Regress.note("== [GRID] 作品网格列数（计算 vs 实际排布）")
            addStep("阻断网络", function() { Regress.blockNetwork() }, null, 0)
            addGridProbeSteps()
            return
        }

        if (suite !== "") {
            Regress.note("== 单套件：" + suite)
            addStep("阻断网络", function() { Regress.blockNetwork() }, function() {
                Regress.check(Regress.apiDomain() === root.deadHost,
                              "单套件运行前网络已阻断（全程不触网）",
                              root.deadHost, Regress.apiDomain())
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
        addStep("加载指示器出现", function() {
            busyProbe.running = true
        }, function() {
            Regress.check(busyProbe.opacity > 0,
                          "AppBusy 出现时 opacity 大于 0",
                          ">0", String(busyProbe.opacity))
        }, 30)

        addStep("加载指示器停止先淡出", function() {
            busyProbe.running = false
        }, function() {
            if (Theme.motionEnabled) {
                Regress.check(busyProbe.opacity > 0 && busyProbe.opacity < 1,
                              "停止瞬间仍在淡出，不硬切隐藏",
                              "0 < opacity < 1", String(busyProbe.opacity))
            } else {
                Regress.check(!busyProbe.visible,
                              "关闭动效时加载指示器直接隐藏",
                              "visible=false", "visible=" + busyProbe.visible)
            }
            // 采样点必须跟着淡出时长走：低性能档 durationFast 只有 60ms，固定等 50ms
            // 会贴着动画尾部，步骤机晚到一帧就读到 0（软件渲染下必然晚到），断言变假失败。
        }, Math.max(8, Math.round(Theme.durationFast * 0.4)))

        addStep("加载指示器淡出完成", function() {}, function() {
            Regress.check(!busyProbe.visible && busyProbe.opacity < 0.01,
                          "淡出结束后 visible=false",
                          "visible=false opacity<0.01",
                          "visible=" + busyProbe.visible + " opacity=" + busyProbe.opacity)
        }, 220)

        addStep("Toast 队列旧项计时不被重置", function() {
            Toasts.clear()
            root.toastId1 = Toasts.show("toast-1", { duration: 500 })
            root.toastId2 = 0
        }, function() {
            root.toastId2 = Toasts.show("toast-2", { duration: 500 })
        }, 250)

        addStep("Toast 到期独立", function() {}, function() {
            var onlySecond = !Toasts.has(root.toastId1) && Toasts.has(root.toastId2)
            Regress.check(onlySecond,
                          "新增 Toast 不重置旧 Toast：旧项按时消失",
                          "toastId1 已移除且 toastId2 仍在",
                          "hasId1=" + Toasts.has(root.toastId1)
                          + " hasId2=" + Toasts.has(root.toastId2)
                          + " count=" + Toasts.model.count)
            Toasts.clear()
        }, 470)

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
            Detail.open("p1-new-album")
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
            root.proxyToastCount = 0
            Proxy.beginNodeTestForTest()
            Proxy.cancel()
            Proxy.simulateNodesFinishedForTest("203.0.113.9")
        }, function() {
            Regress.check(Proxy.selectedIp === root.proxySelectedBefore
                          && Proxy.testingNodes === false
                          && root.proxyToastCount === 0,
                          "取消后不选节点、不弹成功 toast",
                          "selected 不变 testing=false toastCount=0",
                          "selected=" + Proxy.selectedIp + " testing=" + Proxy.testingNodes
                          + " toastCount=" + root.proxyToastCount)
        }, 30)

        addStep("主题切换有遮罩过渡", function() {
            Regress.blockNetwork()
            root.savedTheme = Theme.mode
            Settings.themeMode = Theme.mode === "dark" ? "light" : "dark"
        }, function() {
            if (Theme.motionEnabled)
                Regress.check(host.themeVeilOpacity() > 0,
                              "主题切换瞬间遮罩已盖住整树",
                              "veilOpacity>0", String(host.themeVeilOpacity()))
            else
                Regress.check(host.themeVeilOpacity() < 0.01,
                              "关闭动效时主题直接切换",
                              "veilOpacity=0", String(host.themeVeilOpacity()))
        }, 30)

        addStep("主题遮罩淡出完成", function() {}, function() {
            Regress.check(host.themeVeilOpacity() < 0.01,
                          "主题过渡 180ms 内淡出完成",
                          "veilOpacity<0.01", String(host.themeVeilOpacity()))
            Settings.themeMode = root.savedTheme
        }, 280)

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

        Regress.note("== 1.5 [GRID] 作品网格列数（计算 vs 实际排布）")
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

        addStep("字号缩放往返", function() {
            Settings.fontScale = 1.2
        }, function() {
            Regress.check(Math.abs(Theme.fontScale - 1.2) < 0.001 && Theme.fontBody === 17,
                          "字号缩放改了能读回且令牌跟着变",
                          "fontScale=1.2 fontBody=17",
                          "fontScale=" + Theme.fontScale + " fontBody=" + Theme.fontBody)
            Regress.check(Regress.iniValue("ui/fontScale") === "120",
                          "字号缩放落盘到 ui.ini", "120", Regress.iniValue("ui/fontScale"))
        }, 60)

        addStep("字号缩放夹紧", function() {
            Settings.fontScale = 9
        }, function() {
            Regress.check(Math.abs(Theme.fontScale - 1.5) < 0.001,
                          "字号缩放越界被夹到上限 1.5",
                          "1.5", String(Theme.fontScale))
        }, 60)

        addStep("字号缩放复位", function() {
            Settings.fontScale = 1.0
        }, function() {
            Regress.check(Math.abs(Theme.fontScale - 1.0) < 0.001 && Theme.fontBody === 14,
                          "字号缩放可复位",
                          "fontScale=1.0 fontBody=14",
                          "fontScale=" + Theme.fontScale + " fontBody=" + Theme.fontBody)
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

        Regress.note("== 6. 危险操作确认（确认框能打开，默认焦点在「取消」）")
        addStep("打开确认框", function() {
            Regress.blockNetwork()
            root.confirmedCount = 0
            dangerConfirm.open()
        }, function() {
            Regress.check(dangerConfirm.visible === true,
                          "危险操作确认框能打开", "visible=true",
                          "visible=" + dangerConfirm.visible)
            var confirmBtn = root.findButton(dangerConfirm, dangerConfirm.confirmText)
            var cancelBtn = root.findButton(dangerConfirm, dangerConfirm.cancelText)
            Regress.check(confirmBtn !== null && cancelBtn !== null,
                          "确认框有「确认」与「取消」两个按钮",
                          dangerConfirm.confirmText + " / " + dangerConfirm.cancelText,
                          "confirm=" + (confirmBtn ? confirmBtn.text : "null")
                          + " cancel=" + (cancelBtn ? cancelBtn.text : "null"))
            // focus 是静态属性（ConfirmDialog 里写死 focus: true），断言它恒真；
            // 真正有意义的是窗口里的 activeFocus 是否落到「取消」。
            Regress.check(cancelBtn !== null && cancelBtn.activeFocus === true,
                          "默认焦点落在「取消」（activeFocus）",
                          "cancel.activeFocus=true",
                          cancelBtn ? ("activeFocus=" + cancelBtn.activeFocus)
                                    : "找不到取消按钮")
            Regress.check(confirmBtn !== null && confirmBtn.activeFocus === false,
                          "「确认」不抢焦点（activeFocus）",
                          "confirm.activeFocus=false",
                          confirmBtn ? ("activeFocus=" + confirmBtn.activeFocus)
                                     : "找不到确认按钮")
            Regress.check(confirmBtn !== null && confirmBtn.variant === "danger",
                          "危险确认用危险色按钮", "variant=danger",
                          confirmBtn ? confirmBtn.variant : "null")
            Regress.check(root.confirmedCount === 0,
                          "只打开不点确认不会触发动作", "confirmed=0",
                          "confirmed=" + root.confirmedCount)
        }, 320)

        addStep("点「确认」才触发", function() {
            root.confirmedCount = 0
            dangerConfirm.open()
        }, function() {
            var confirmBtn = root.findButton(dangerConfirm, dangerConfirm.confirmText)
            if (confirmBtn)
                confirmBtn.clicked()
            Regress.check(root.confirmedCount === 1,
                          "点「确认」才触发动作", "confirmed=1",
                          "confirmed=" + root.confirmedCount)
        }, 320)

        addStep("关闭确认框", function() {
            dangerConfirm.close()
        }, function() {
            Regress.check(dangerConfirm.visible === false,
                          "确认框可关闭", "visible=false",
                          "visible=" + dangerConfirm.visible)
        }, 220)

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
            Search.clearHistory()
            root.t1 = Search.beginSearchForTest("first")
            root.t2 = Search.beginSearchForTest("second")
            Search.simulateSearchReady(root.t1, 99, 1, "")
        }, function() {
            Regress.check(Search.loading === true && Search.total === 0
                          && Search.page === 0,
                          "旧 token 的响应不生效（loading 也不被清）",
                          "loading=true total=0 page=0",
                          "loading=" + Search.loading + " total=" + Search.total
                          + " page=" + Search.page)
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
            var unit = "长A1";
            var payload = ""
            while (payload.length < 4096)
                payload += unit
            payload = payload.substring(0, 4096)
            root.longPayload = payload
            root.searchField.text = payload
            root.searchField.accepted()
        }, function() {
            Regress.check(root.searchField.text.length === 4096
                          && Search.query.length === 4096
                          && Search.query === root.longPayload,
                          "4096 字符输入不截断、不崩溃",
                          "length=4096", "field=" + root.searchField.text.length
                          + " query=" + Search.query.length)
        }, 200)

        addStep("空白输入不发起新搜索", function() {
            var before = Search.query
            root.searchField.text = "   \t  "
            root.searchField.accepted()
            root.blankQueryBefore = before
        }, function() {
            Regress.check(Search.query === root.blankQueryBefore,
                          "纯空白输入不改变当前搜索词",
                          root.blankQueryBefore, Search.query)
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
            root.readerCopied = Regress.seedReaderImages(root.readerDir)
        }, function() {
            Regress.check(root.readerCopied >= 1,
                          "仓库测试图片已复制到本地阅读目录",
                          "n>=1", "n=" + root.readerCopied + " dir=" + root.readerDir)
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
            Regress.check(Reader.total > 0 && Reader.pages.length > 0
                          && Reader.pages[0] !== undefined && Reader.pages[0] !== "",
                          "本地目录页数 >0 且首页路径非空",
                          "total>0 pages.length>0 pages[0]!=空",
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
