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

    property var steps: []
    property int idx: 0
    property var saved: ({})
    property var tokens: ({})
    property var pageIds: []

    property int confirmedCount: 0
    property int baselineTasks: 0
    property int resumedState: -1
    property string dlDir: ""
    property bool dlOk: false
    property string cacheDirTmp: ""
    property bool cacheOk: false

    readonly property string fakeAlbum: "regress-album"
    readonly property string fakeChapter: "regress-chapter"
    readonly property string fakeKey: fakeAlbum + "/" + fakeChapter
    readonly property string deadHost: "127.0.0.1:1"

    // 危险操作确认框：与页面里用的是同一个组件，danger=true 时默认聚焦「取消」。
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

    // ---------------------------------------------------------------- 步骤机
    function addStep(name, run, verify, wait) {
        steps.push({
            name: name,
            run: run,
            verify: verify,
            wait: wait === undefined ? 150 : wait
        })
    }

    function start() {
        if (!host) {
            Regress.check(false, "回归驱动挂载", "host（Main 根窗口）非空", "host 为空")
            Regress.finish()
            return
        }
        pageIds = host.pageIds()
        saved = {
            themeMode: Theme.mode,
            accentName: Theme.accentName,
            fontScale: Theme.fontScale,
            readerMode: Reader.mode,
            readerZoom: Reader.zoom,
            readerAutoSr: Reader.autoSr,
            readerTurnMs: Reader.turnMs,
            readerScrollStep: Reader.scrollStep,
            readerScrollMs: Reader.scrollMs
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
            wait: 160,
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

    // ---------------------------------------------------------------- 用例
    function buildSteps() {
        steps = []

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
        }, 0)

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
            Regress.check(root.resumedState === 0 || root.resumedState === 1
                          || root.resumedState === 2,
                          "继续 -> 任务离开「已暂停」",
                          "state∈{0 排队,1 取页表,2 下载}",
                          "state=" + root.resumedState)
        }, 340)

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
            Regress.check(cancelBtn !== null && cancelBtn.focus === true,
                          "默认焦点落在「取消」（回车不会误触）",
                          "cancel.focus=true",
                          cancelBtn ? ("focus=" + cancelBtn.focus
                                       + " activeFocus=" + cancelBtn.activeFocus)
                                    : "找不到取消按钮")
            Regress.check(confirmBtn !== null && confirmBtn.focus === false,
                          "「确认」不抢焦点",
                          "confirm.focus=false",
                          confirmBtn ? ("focus=" + confirmBtn.focus) : "找不到确认按钮")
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
