// P2 #22 / #23 下载项能力补齐 + 格式转换队列 的回归套件。
//
// 测试目标：
//   1. 入队的任务带落盘目录，任务快照里能看到 dir / author；
//   2. 复制作品 ID、导入本地库可用（导入走「已在下载根里 → 登记本地收藏」）；
//   3. 转换格式设置往返；未选格式或不支持的格式时入队返回空串（不假装成功）；
//   4. 仅删记录与「删记录并删文件」都能把任务移出队列；
//   5. D-09 业务行为：
//      - 下载失败：任务进入 Failed + error 文案 + danger toast（通过真实
//        JmApi::ChapterReady(false, id) 信号驱动 DownloadManager，不等待离线超时）；
//      - 下载页失败态：显示真实 error 文案与「重试下载」入口；
//      - 重试（真实页面按钮入口）：重新进入 Fetching 并真实再调用 FetchChapter，
//        再次失败后弹 danger toast；
//      - pauseAll：多条任务（含先已暂停的任务）全部暂停，已暂停任务不被改写；
//      - resumeAll：全部恢复为 Queued/Fetching，后续逐条失败并各弹 danger toast；
//      - removeMany：直接调用删任务并删除落盘页文件/meta；页面确认框路径（取消
//        不删、确认才删）；仅删记录（deleteFiles=false）保留磁盘页文件。
//
// 离线环境下任务一定会失败（取不到章节页表），但目录已经建好、任务仍在队列里，
// 所以这些操作都可判定。用例不等待 8s 级的离线连接超时：失败路径用真实
// JmApi::ChapterReady 失败信号在同一调用栈内收口。
//
// 运行：jmcomic_qml.exe --regress-suite downloads-actions
import QtQuick
import JmUi

Item {
    id: suite

    property var ctx: null
    property string key: ""
    property int baseCount: 0

    // D-09 下载场景状态
    property string keyA: "regress-dl9/dl9-ch1"
    property string failError: ""
    property int enqueuedState: -1
    property var retryBtn: null
    property int retryState: -1
    property int pauseBase: 0
    property var paKeys: []
    property var paStatesAfterResume: []
    property var rmKeys: []
    property var rmDirs: []
    property var rmFiles: []
    property bool rmFilesWritten: false
    property int rmBase: 0
    property var page: null
    property var deleteSelectedBtn: null
    property var confirmDialog: null
    property string rmKey3: ""
    property string rmDir3: ""
    property string rmFile3: ""

    function scanItems(obj, predicate, depth, out) {
        var d = depth || 0
        var acc = out || []
        if (!obj || d > 24)
            return acc
        try {
            if (predicate(obj))
                acc.push(obj)
        } catch (e) {
            // 内部对象属性访问可能抛错：忽略
        }
        var kids = obj.children
        if (!kids)
            return acc
        for (var i = 0; i < kids.length; ++i) {
            var c = kids[i]
            if (!c || c === obj)
                continue
            suite.scanItems(c, predicate, d + 1, acc)
        }
        return acc
    }

    function findVisibleText(rootItem, text) {
        var all = suite.scanItems(rootItem, function(o) {
            return typeof o.text === "string" && o.text === text
                && o.visible === true && o.opacity !== undefined && o.opacity > 0.5
        }, 0, [])
        return all.length > 0 ? all[0] : null
    }

    function findVisibleAccessible(rootItem, name) {
        var all = suite.scanItems(rootItem, function(o) {
            return o.accessibleName === name && o.visible === true
                && o.opacity !== undefined && o.opacity > 0.5
        }, 0, [])
        return all.length > 0 ? all[0] : null
    }

    function findButtonByText(rootItem, prefix) {
        var all = suite.scanItems(rootItem, function(o) {
            return typeof o.text === "string" && o.text.indexOf(prefix) === 0
                && o.visible === true && o.opacity !== undefined && o.opacity > 0.9
                && o.clicked !== undefined
        }, 0, [])
        return all.length > 0 ? all[0] : null
    }

    function visibleConfirmDialog(pageItem) {
        var dlgs = ctx ? ctx.collectDialogs(pageItem, 0) : []
        for (var i = 0; i < dlgs.length; ++i) {
            if (dlgs[i].visible === true && dlgs[i].confirmText === "删除")
                return dlgs[i]
        }
        return null
    }

    function allTasksInState(keys, state) {
        for (var i = 0; i < keys.length; ++i) {
            if (Regress.downloadState(keys[i]) !== state)
                return false
        }
        return true
    }

    function taskSnapshotInState(keys, state) {
        for (var i = 0; i < keys.length; ++i) {
            var t = ctx ? ctx.taskOf(keys[i]) : null
            if (t === null || t.state !== state)
                return false
        }
        return true
    }

    function taskSnapshotErrorsNonEmpty(keys) {
        for (var i = 0; i < keys.length; ++i) {
            var t = ctx ? ctx.taskOf(keys[i]) : null
            if (t === null || t.error === "")
                return false
        }
        return true
    }

    function taskError(key) {
        var t = ctx ? ctx.taskOf(key) : null
        return t === null ? "" : t.error
    }

    function build(ctx) {
        suite.ctx = ctx
        suite.key = ctx.fakeKey

        ctx.addStep("DLQ-01 入队假任务", function() {
            Regress.blockNetwork()
            suite.baseCount = Downloads.totalCount
            Regress.enqueueDownload(ctx.fakeAlbum, "回归作品", ctx.fakeChapter, "回归章节")
        }, function() {
            var t = ctx.taskOf(suite.key)
            Regress.check(t !== null && t.dir !== undefined && t.dir !== "",
                          "DLQ-01 任务快照带落盘目录", "dir 非空",
                          t === null ? "任务不在队列里" : t.dir)
            Regress.check(Downloads.totalCount === suite.baseCount + 1,
                          "DLQ-01 队列 +1", String(suite.baseCount + 1),
                          String(Downloads.totalCount))
        }, 360)

        ctx.addStep("DLQ-02 复制作品 ID", function() {
            Downloads.copyAlbumId(suite.key)
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(warn === "", "DLQ-02 复制 ID 无 QML 错误", "无", warn)
            Regress.check(Regress.downloadState(suite.key) !== -1,
                          "DLQ-02 复制不改变任务状态", "任务仍在",
                          String(Regress.downloadState(suite.key)))
        }, 200)

        ctx.addStep("DLQ-03 导入本地库", function() {
            suite.imported = Downloads.importToLibrary(suite.key)
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(suite.imported === true,
                          "DLQ-03 已在下载根里的任务登记成本地收藏", "true",
                          String(suite.imported))
            Regress.check(Library.isLocalFavorite(ctx.fakeAlbum) === true,
                          "DLQ-03 本地收藏可查到", "true",
                          String(Library.isLocalFavorite(ctx.fakeAlbum)))
            Regress.check(warn === "", "DLQ-03 无 QML 错误", "无", warn)
        }, 300)

        ctx.addStep("DLQ-04 转换入队校验", function() {
            suite.convertNone = Downloads.enqueueConvert(suite.key, "")
            suite.convertBad = Downloads.enqueueConvert(suite.key, "jxl")
        }, function() {
            Regress.check(suite.convertNone === "",
                          "DLQ-04 未选格式时入队返回空串", "''",
                          "'" + suite.convertNone + "'")
            Regress.check(suite.convertBad === "",
                          "DLQ-04 不支持的格式入队返回空串", "''",
                          "'" + suite.convertBad + "'")
        }, 220)

        ctx.addStep("DLQ-05 转换格式设置往返", function() {
            Downloads.convertFormat = "png"
            suite.fmtOk = Downloads.convertFormat
            Downloads.convertFormat = "jxl"
            suite.fmtBad = Downloads.convertFormat
            Downloads.convertFormat = ""
        }, function() {
            Regress.check(suite.fmtOk === "png", "DLQ-05 合法格式写回", "png",
                          suite.fmtOk)
            Regress.check(suite.fmtBad === "png",
                          "DLQ-05 非法格式被拒绝且保持原值", "png（原值不变）",
                          suite.fmtBad)
            Regress.check(Downloads.convertFormat === "", "DLQ-05 收尾恢复不转换", "''",
                          "'" + Downloads.convertFormat + "'")
        }, 200)

        ctx.addStep("DLQ-06 仅删记录", function() {
            Downloads.remove(suite.key, false)
        }, function() {
            Regress.check(Regress.downloadState(suite.key) === -1,
                          "DLQ-06 仅删记录后任务移出队列", "state=-1",
                          String(Regress.downloadState(suite.key)))
            Regress.check(Downloads.totalCount === suite.baseCount,
                          "DLQ-06 队列回到基线", String(suite.baseCount),
                          String(Downloads.totalCount))
        }, 320)

        ctx.addStep("DLQ-07 收尾", function() {
            Downloads.removeMany([], false)
            Library.removeLocalFavorite(ctx.fakeAlbum)
            Nav.go("downloads", {})
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Downloads.totalCount === suite.baseCount,
                          "DLQ-07 收尾队列干净", String(suite.baseCount),
                          String(Downloads.totalCount))
            Regress.check(warn === "", "DLQ-07 套件全程无 QML 错误", "无", warn)
        }, 260)

        // ------------------------------------------------------------ D-09 下载业务行为
        ctx.addStep("DLQ-08 下载失败：任务 Failed + error + danger toast", function() {
            Regress.blockNetwork()
            // 夹具模式：丢弃死端口真实 ChapterReady 响应，只接受注入的失败信号，
            // 避免 Android 上即时 Connection refused 与注入结果竞争（DLQ-13 关闭）。
            Regress.suppressNetworkChapterForTest(true)
            Regress.takeToastLog()
            Regress.takeApiLogs()
            Regress.enqueueDownload("regress-dl9", "D09下载作品", "dl9-ch1", "D09章节1")
            suite.enqueuedState = Regress.downloadState(suite.keyA)
            // 真实 JmApi::ChapterReady(false, id) 信号：走 DownloadManager 的
            // FinishTask 失败分支（不等待离线连接超时）。
            Regress.deliverChapterFailedForTest("dl9-ch1", "回归：章节页表失败")
        }, function() {
            var toasts = Regress.takeToastLog()
            var warn = Regress.takeWarnings()
            var t = ctx.taskOf(suite.keyA)
            suite.failError = t === null ? "" : t.error
            Regress.check(suite.enqueuedState === 1,
                          "DLQ-08 入队后任务先进入 Fetching",
                          "state=1", "state=" + suite.enqueuedState)
            Regress.check(Regress.downloadState(suite.keyA) === 5,
                          "DLQ-08 章节失败后任务进入 Failed",
                          "state=5", "state=" + Regress.downloadState(suite.keyA))
            Regress.check(t !== null && t.state === 5
                          && t.error === "回归：章节页表失败" && t.active === false,
                          "DLQ-08 下载页任务快照为 Failed 且带 error 文案",
                          "state=5 error=回归：章节页表失败 active=false",
                          t === null ? "任务不在 Downloads.tasks 里"
                                     : ("state=" + t.state + " error='" + t.error
                                        + "' active=" + t.active))
            Regress.check(ctx.toastLogHas(toasts, "downloads", "danger", "回归：章节页表失败"),
                          "DLQ-08 下载失败弹出 danger toast",
                          "downloads|danger|回归：章节页表失败",
                          "[" + toasts.join(" ; ") + "]")
            Regress.check(Downloads.totalCount === suite.baseCount + 1,
                          "DLQ-08 队列 +1", String(suite.baseCount + 1),
                          String(Downloads.totalCount))
            Regress.check(warn === "", "DLQ-08 失败链路无 QML 错误", "无", warn)
        }, 3000, function() {
            return Regress.downloadState(suite.keyA) === 5
                && suite.taskSnapshotInState([suite.keyA], 5)
                && suite.taskError(suite.keyA) === "回归：章节页表失败"
                && Downloads.totalCount === suite.baseCount + 1
        })

        ctx.addStep("DLQ-08b 下载页失败态：显示错误文案与「重试下载」入口", function() {
            Nav.go("downloads", {})
        }, function() {
            var item = ctx.host.currentPageItem()
            var warn = Regress.takeWarnings()
            suite.page = item
            suite.retryBtn = item ? suite.findVisibleAccessible(item, "重试下载") : null
            var errItem = item ? suite.findVisibleText(item, suite.failError) : null
            Regress.check(Nav.currentPage === "downloads" && item !== null
                          && item.pageId === "downloads",
                          "DLQ-08b 进入下载页", "page=downloads",
                          "page=" + Nav.currentPage)
            Regress.check(errItem !== null,
                          "DLQ-08b 任务卡片显示真实 error 文案",
                          suite.failError,
                          errItem === null ? "未找到 error 文本" : errItem.text)
            Regress.check(suite.retryBtn !== null,
                          "DLQ-08b Failed 任务显示「重试下载」按钮",
                          "重试下载", suite.retryBtn === null ? "未找到" : "ok")
            Regress.check(warn === "", "DLQ-08b 下载页失败态无 QML 错误", "无", warn)
        }, 2500, function() {
            var item = ctx.host.currentPageItem()
            return Nav.currentPage === "downloads" && item !== null
                && suite.findVisibleText(item, suite.failError) !== null
                && suite.findVisibleAccessible(item, "重试下载") !== null
        })

        ctx.addStep("DLQ-09 点击重试：任务重新进入 Fetching（重新入队）", function() {
            Regress.takeToastLog()
            Regress.takeApiLogs()
            if (suite.retryBtn)
                suite.retryBtn.clicked()
            suite.retryState = Regress.downloadState(suite.keyA)
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(suite.retryState === 0 || suite.retryState === 1,
                          "DLQ-09 重试把任务移出 Failed（Queued/Fetching）",
                          "state=0/1", "state=" + suite.retryState)
            Regress.check(Regress.downloadState(suite.keyA) === 1,
                          "DLQ-09 重试后真实回到 Fetching（重新取章节页表）",
                          "state=1", "state=" + Regress.downloadState(suite.keyA))
            Regress.check(warn === "", "DLQ-09 重试链路无 QML 错误", "无", warn)
        }, 120)

        ctx.addStep("DLQ-09b 重试再次失败：error 更新并再弹 danger toast", function() {
            Regress.deliverChapterFailedForTest("dl9-ch1", "回归：重试仍然失败")
        }, function() {
            var toasts = Regress.takeToastLog()
            var warn = Regress.takeWarnings()
            Regress.check(Regress.downloadState(suite.keyA) === 5
                          && suite.taskError(suite.keyA) === "回归：重试仍然失败",
                          "DLQ-09b 重试失败后再次 Failed 且 error 更新",
                          "state=5 error=回归：重试仍然失败",
                          "state=" + Regress.downloadState(suite.keyA) + " error='"
                          + suite.taskError(suite.keyA) + "'")
            Regress.check(ctx.toastLogHas(toasts, "downloads", "danger", "回归：重试仍然失败"),
                          "DLQ-09b 重试失败再次弹出 danger toast",
                          "downloads|danger|回归：重试仍然失败",
                          "[" + toasts.join(" ; ") + "]")
            Regress.check(warn === "", "DLQ-09b 无 QML 错误", "无", warn)
        }, 3000, function() {
            return Regress.downloadState(suite.keyA) === 5
                && suite.taskSnapshotInState([suite.keyA], 5)
                && suite.taskError(suite.keyA) === "回归：重试仍然失败"
        })

        ctx.addStep("DLQ-10 pauseAll：多任务全部暂停，已暂停任务不被改写", function() {
            Regress.blockNetwork()
            Regress.takeToastLog()
            Regress.takeApiLogs()
            // 先清掉 DLQ-08 的单任务，保证本轮只有 3 条
            Downloads.remove(suite.keyA, true)
            suite.pauseBase = Downloads.totalCount
            suite.paKeys = ["regress-dl9-pa/pa1", "regress-dl9-pa/pa2", "regress-dl9-pa/pa3"]
            Regress.enqueueDownload("regress-dl9-pa", "D09暂停作品", "pa1", "暂停章节1")
            Downloads.pause(suite.paKeys[0])
            Regress.enqueueDownload("regress-dl9-pa", "D09暂停作品", "pa2", "暂停章节2")
            Regress.enqueueDownload("regress-dl9-pa", "D09暂停作品", "pa3", "暂停章节3")
            Downloads.pauseAll()
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(suite.allTasksInState(suite.paKeys, 3),
                          "DLQ-10 pauseAll 后三条任务全部 Paused",
                          "state=3/3/3",
                          Regress.downloadState(suite.paKeys[0]) + "/"
                          + Regress.downloadState(suite.paKeys[1]) + "/"
                          + Regress.downloadState(suite.paKeys[2]))
            var t0 = ctx.taskOf(suite.paKeys[0])
            var t1 = ctx.taskOf(suite.paKeys[1])
            var t2 = ctx.taskOf(suite.paKeys[2])
            Regress.check(t0 !== null && t0.state === 3 && t0.error === "已暂停"
                          && t1 !== null && t1.state === 3 && t1.error === "全部暂停"
                          && t2 !== null && t2.state === 3 && t2.error === ""
                          && t0.active === false && t1.active === false && t2.active === false,
                          "DLQ-10 已暂停任务保持原状态/原因，活动任务被暂停，排队任务转暂停",
                          "t0.error=已暂停 t1.error=全部暂停 t2.error='' active=false",
                          "t0=" + (t0 ? (t0.state + "/" + t0.error) : "-")
                          + " t1=" + (t1 ? (t1.state + "/" + t1.error) : "-")
                          + " t2=" + (t2 ? (t2.state + "/'" + t2.error + "'") : "-"))
            Regress.check(Downloads.totalCount === suite.pauseBase + 3
                          && Downloads.activeCount === 0 && Downloads.anyActive === false,
                          "DLQ-10 pauseAll 后队列计数正确且无活动任务",
                          "count=" + (suite.pauseBase + 3) + " activeCount=0 anyActive=false",
                          "count=" + Downloads.totalCount + " activeCount="
                          + Downloads.activeCount + " anyActive=" + Downloads.anyActive)
            Regress.check(warn === "", "DLQ-10 pauseAll 无 QML 错误", "无", warn)
        }, 3000, function() {
            return suite.allTasksInState(suite.paKeys, 3)
                && suite.taskSnapshotInState(suite.paKeys, 3)
                && Downloads.totalCount === suite.pauseBase + 3
                && Downloads.activeCount === 0
        })

        ctx.addStep("DLQ-11 resumeAll：全部恢复为 Queued/Fetching 并重新排队", function() {
            Regress.takeToastLog()
            Regress.takeApiLogs()
            Downloads.resumeAll()
            suite.paStatesAfterResume = [
                Regress.downloadState(suite.paKeys[0]),
                Regress.downloadState(suite.paKeys[1]),
                Regress.downloadState(suite.paKeys[2])
            ]
        }, function() {
            var warn = Regress.takeWarnings()
            var st = suite.paStatesAfterResume
            var nonePaused = true
            var anyActive = false
            for (var i = 0; i < st.length; ++i) {
                if (st[i] === 3 || st[i] === -1)
                    nonePaused = false
                if (st[i] === 1 || st[i] === 2)
                    anyActive = true
            }
            Regress.check(nonePaused && anyActive,
                          "DLQ-11 resumeAll 同步把任务恢复为 Queued/Fetching 且无 Paused",
                          "state∉{3,-1} 且至少一条 Fetching/Running",
                          "states=[" + st.join(",") + "]")
            Regress.check(st[0] === 1 && st[1] === 0 && st[2] === 0,
                          "DLQ-11 resumeAll 按队列顺序激活第一条、其余排队",
                          "states=[1,0,0]", "states=[" + st.join(",") + "]")
            Regress.check(warn === "", "DLQ-11 resumeAll 无 QML 错误", "无", warn)
        }, 120)

        ctx.addStep("DLQ-11a 第一条失败后自动推进第二条", function() {
            Regress.deliverChapterFailedForTest("pa1", "回归：pa1失败")
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Regress.downloadState(suite.paKeys[0]) === 5
                          && suite.taskError(suite.paKeys[0]) === "回归：pa1失败",
                          "DLQ-11a pa1 失败并记录 error",
                          "state=5 error=回归：pa1失败",
                          "state=" + Regress.downloadState(suite.paKeys[0]) + " error='"
                          + suite.taskError(suite.paKeys[0]) + "'")
            Regress.check(Regress.downloadState(suite.paKeys[1]) === 1
                          && Regress.downloadState(suite.paKeys[2]) === 0,
                          "DLQ-11a 队列自动推进：pa2 Fetching、pa3 Queued",
                          "state=1/0",
                          "pa2=" + Regress.downloadState(suite.paKeys[1])
                          + " pa3=" + Regress.downloadState(suite.paKeys[2]))
            Regress.check(warn === "", "DLQ-11a 无 QML 错误", "无", warn)
        }, 2500, function() {
            return Regress.downloadState(suite.paKeys[0]) === 5
                && Regress.downloadState(suite.paKeys[1]) === 1
                && Regress.downloadState(suite.paKeys[2]) === 0
                && suite.taskSnapshotInState([suite.paKeys[0]], 5)
        })

        ctx.addStep("DLQ-11b 第二条失败后自动推进第三条", function() {
            Regress.deliverChapterFailedForTest("pa2", "回归：pa2失败")
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Regress.downloadState(suite.paKeys[1]) === 5
                          && suite.taskError(suite.paKeys[1]) === "回归：pa2失败"
                          && Regress.downloadState(suite.paKeys[2]) === 1,
                          "DLQ-11b pa2 失败并推进 pa3 Fetching",
                          "pa2 state=5 error=回归：pa2失败 pa3 state=1",
                          "pa2=" + Regress.downloadState(suite.paKeys[1]) + "/'"
                          + suite.taskError(suite.paKeys[1]) + "' pa3="
                          + Regress.downloadState(suite.paKeys[2]))
            Regress.check(warn === "", "DLQ-11b 无 QML 错误", "无", warn)
        }, 2500, function() {
            return Regress.downloadState(suite.paKeys[1]) === 5
                && Regress.downloadState(suite.paKeys[2]) === 1
                && suite.taskSnapshotInState([suite.paKeys[1]], 5)
        })

        ctx.addStep("DLQ-11c 第三条失败：全部 Failed、error 正确且各弹 danger toast", function() {
            Regress.deliverChapterFailedForTest("pa3", "回归：pa3失败")
        }, function() {
            var toasts = Regress.takeToastLog()
            var warn = Regress.takeWarnings()
            Regress.check(suite.allTasksInState(suite.paKeys, 5)
                          && suite.taskError(suite.paKeys[0]) === "回归：pa1失败"
                          && suite.taskError(suite.paKeys[1]) === "回归：pa2失败"
                          && suite.taskError(suite.paKeys[2]) === "回归：pa3失败",
                          "DLQ-11c 三条任务均 Failed 且 error 文案各自正确",
                          "state=5/5/5 error=pa1/pa2/pa3失败",
                          "states=" + Regress.downloadState(suite.paKeys[0]) + "/"
                          + Regress.downloadState(suite.paKeys[1]) + "/"
                          + Regress.downloadState(suite.paKeys[2]) + " errors='"
                          + suite.taskError(suite.paKeys[0]) + "','"
                          + suite.taskError(suite.paKeys[1]) + "','"
                          + suite.taskError(suite.paKeys[2]) + "'")
            Regress.check(ctx.countToastLog(toasts, "downloads", "danger") >= 3,
                          "DLQ-11c 每条失败任务各弹一次 danger toast",
                          ">=3",
                          "dangerCount=" + ctx.countToastLog(toasts, "downloads", "danger")
                          + " [" + toasts.join(" ; ") + "]")
            Regress.check(warn === "", "DLQ-11c 无 QML 错误", "无", warn)
        }, 3000, function() {
            return suite.allTasksInState(suite.paKeys, 5)
                && suite.taskSnapshotInState(suite.paKeys, 5)
                && suite.taskError(suite.paKeys[0]) === "回归：pa1失败"
                && suite.taskError(suite.paKeys[1]) === "回归：pa2失败"
                && suite.taskError(suite.paKeys[2]) === "回归：pa3失败"
        })

        ctx.addStep("DLQ-11d removeMany 直接调用：删任务并默认删落盘页文件/meta", function() {
            Regress.takeToastLog()
            suite.rmDirs = []
            suite.rmFiles = []
            for (var i = 0; i < suite.paKeys.length; ++i) {
                var d = Regress.downloadDir(suite.paKeys[i])
                suite.rmDirs.push(d)
                var f = d + "/00001.jpg"
                suite.rmFiles.push(f)
                Regress.writeFile(f, "page-bytes")
            }
            suite.rmFilesWritten = Regress.fileExists(suite.rmFiles[0])
                && Regress.fileExists(suite.rmFiles[1])
                && Regress.fileExists(suite.rmFiles[2])
            Downloads.removeMany(suite.paKeys, true)
        }, function() {
            var toasts = Regress.takeToastLog()
            var warn = Regress.takeWarnings()
            var filesGone = true
            for (var i = 0; i < suite.rmFiles.length; ++i) {
                if (Regress.fileExists(suite.rmFiles[i]))
                    filesGone = false
            }
            var metaGone = true
            for (var j = 0; j < suite.rmDirs.length; ++j) {
                if (Regress.fileExists(suite.rmDirs[j] + "/.jm-download.json"))
                    metaGone = false
            }
            Regress.check(suite.rmFilesWritten === true,
                          "DLQ-11d 删除前页文件确实落盘",
                          "files exist", String(suite.rmFilesWritten))
            Regress.check(suite.allTasksInState(suite.paKeys, -1),
                          "DLQ-11d removeMany 后三条任务全部移除",
                          "state=-1/-1/-1",
                          Regress.downloadState(suite.paKeys[0]) + "/"
                          + Regress.downloadState(suite.paKeys[1]) + "/"
                          + Regress.downloadState(suite.paKeys[2]))
            Regress.check(filesGone && metaGone,
                          "DLQ-11d removeMany(deleteFiles=true) 删除落盘页文件与 meta",
                          "files/meta 均不存在",
                          "files=[" + suite.rmFiles.join(",") + "] filesGone="
                          + filesGone + " metaGone=" + metaGone)
            Regress.check(Downloads.totalCount === suite.baseCount,
                          "DLQ-11d 队列回到基线", String(suite.baseCount),
                          String(Downloads.totalCount))
            Regress.check(ctx.toastLogHas(toasts, "downloads", "text", "已移除 3 个任务"),
                          "DLQ-11d removeMany 弹出移除数量 toast",
                          "downloads|text|已移除 3 个任务",
                          "[" + toasts.join(" ; ") + "]")
            Regress.check(warn === "", "DLQ-11d 无 QML 错误", "无", warn)
        }, 800)

        // ---- removeMany 的页面确认框路径（取消不删 / 确认才删）----
        ctx.addStep("DLQ-12 准备两个带文件的暂停任务并进入下载页", function() {
            Regress.blockNetwork()
            suite.rmKeys = ["regress-dl9-rm/rm1", "regress-dl9-rm/rm2"]
            Regress.enqueueDownload("regress-dl9-rm", "D09移除作品", "rm1", "移除章节1")
            Regress.enqueueDownload("regress-dl9-rm", "D09移除作品", "rm2", "移除章节2")
            Downloads.pauseAll()
            suite.rmDirs = []
            suite.rmFiles = []
            for (var i = 0; i < suite.rmKeys.length; ++i) {
                var d = Regress.downloadDir(suite.rmKeys[i])
                suite.rmDirs.push(d)
                var f = d + "/00001.jpg"
                suite.rmFiles.push(f)
                Regress.writeFile(f, "confirm-page-bytes")
            }
            suite.rmBase = suite.baseCount
            Regress.takeToastLog()
            Nav.go("downloads", {})
        }, function() {
            var item = ctx.host.currentPageItem()
            var warn = Regress.takeWarnings()
            suite.page = item
            Regress.check(Nav.currentPage === "downloads" && item !== null
                          && item.pageId === "downloads",
                          "DLQ-12 进入下载页", "page=downloads",
                          "page=" + Nav.currentPage)
            Regress.check(suite.allTasksInState(suite.rmKeys, 3)
                          && Regress.fileExists(suite.rmFiles[0])
                          && Regress.fileExists(suite.rmFiles[1]),
                          "DLQ-12 两条任务已暂停且页文件已落盘",
                          "state=3/3 files exist",
                          "state=" + Regress.downloadState(suite.rmKeys[0]) + "/"
                          + Regress.downloadState(suite.rmKeys[1]) + " f0="
                          + Regress.fileExists(suite.rmFiles[0]) + " f1="
                          + Regress.fileExists(suite.rmFiles[1]))
            Regress.check(Downloads.totalCount === suite.rmBase + 2,
                          "DLQ-12 队列 +2", String(suite.rmBase + 2),
                          String(Downloads.totalCount))
            Regress.check(warn === "", "DLQ-12 准备无 QML 错误", "无", warn)
        }, 2500, function() {
            var item = ctx.host.currentPageItem()
            return Nav.currentPage === "downloads" && item !== null
                && suite.taskSnapshotInState(suite.rmKeys, 3)
                && Downloads.totalCount === suite.rmBase + 2
        })

        ctx.addStep("DLQ-12 选择任务并点「删除所选」打开真实确认框", function() {
            var page = suite.page
            var sel = {}
            sel[suite.rmKeys[0]] = true
            sel[suite.rmKeys[1]] = true
            page.selected = sel
            page.selecting = true
        }, function() {
            var page = suite.page
            var btn = page ? suite.findButtonByText(page, "删除所选") : null
            suite.deleteSelectedBtn = btn
            Regress.check(btn !== null && btn.visible === true,
                          "DLQ-12 找到并显示「删除所选（2）」按钮",
                          "按钮可见", btn === null ? "未找到" : btn.text)
            if (btn)
                btn.clicked()
        }, 2000, function() {
            return suite.page !== null
                && suite.findButtonByText(suite.page, "删除所选") !== null
        })

        ctx.addStep("DLQ-12 确认框：危险色 + 点取消不删任务与文件", function() {}, function() {
            var dlg = suite.visibleConfirmDialog(suite.page)
            suite.confirmDialog = dlg
            Regress.check(dlg !== null && dlg.visible === true,
                          "DLQ-12 真实确认框已打开", "visible=true",
                          dlg === null ? "未打开" : "visible=" + dlg.visible)
            Regress.check(dlg !== null && dlg.danger === true
                          && dlg.title === "删除任务与文件",
                          "DLQ-12 删除文件确认框为危险色且标题正确",
                          "danger=true title=删除任务与文件",
                          dlg === null ? "-" : ("danger=" + dlg.danger
                                                + " title=" + dlg.title))
            var cancelBtn = dlg ? ctx.findButton(dlg, dlg.cancelText) : null
            Regress.check(cancelBtn !== null,
                          "DLQ-12 确认框有取消按钮", dlg ? dlg.cancelText : "-",
                          cancelBtn === null ? "未找到" : cancelBtn.text)
            if (cancelBtn)
                cancelBtn.clicked()
        }, 2000, function() {
            return suite.visibleConfirmDialog(suite.page) !== null
        })

        ctx.addStep("DLQ-12 取消后任务与文件仍在", function() {}, function() {
            var dlg = suite.confirmDialog
            Regress.check(dlg !== null && dlg.visible === false,
                          "DLQ-12 点取消后确认框关闭", "visible=false",
                          dlg === null ? "未找到" : ("visible=" + dlg.visible))
            Regress.check(suite.allTasksInState(suite.rmKeys, 3)
                          && Regress.fileExists(suite.rmFiles[0])
                          && Regress.fileExists(suite.rmFiles[1]),
                          "DLQ-12 取消不触发删除：任务与页文件都保留",
                          "state=3/3 files exist",
                          "state=" + Regress.downloadState(suite.rmKeys[0]) + "/"
                          + Regress.downloadState(suite.rmKeys[1]) + " f0="
                          + Regress.fileExists(suite.rmFiles[0]) + " f1="
                          + Regress.fileExists(suite.rmFiles[1]))
        }, 260)

        ctx.addStep("DLQ-12 再次打开确认框并点确认", function() {
            Regress.takeToastLog()
            if (suite.deleteSelectedBtn)
                suite.deleteSelectedBtn.clicked()
        }, function() {
            var dlg = suite.visibleConfirmDialog(suite.page)
            Regress.check(dlg !== null && dlg.visible === true,
                          "DLQ-12 再次打开删除确认框", "visible=true",
                          dlg === null ? "未打开" : "visible=" + dlg.visible)
            var confirmBtn = dlg ? ctx.findButton(dlg, dlg.confirmText) : null
            Regress.check(confirmBtn !== null && confirmBtn.variant === "danger",
                          "DLQ-12 确认按钮为危险色", "variant=danger",
                          confirmBtn === null ? "未找到" : confirmBtn.variant)
            if (confirmBtn)
                confirmBtn.clicked()
        }, 2500, function() {
            return suite.visibleConfirmDialog(suite.page) !== null
        })

        ctx.addStep("DLQ-12 确认后 removeMany 删任务并删文件", function() {}, function() {
            var toasts = Regress.takeToastLog()
            var warn = Regress.takeWarnings()
            Regress.check(suite.allTasksInState(suite.rmKeys, -1),
                          "DLQ-12 确认后两条任务移出队列",
                          "state=-1/-1",
                          Regress.downloadState(suite.rmKeys[0]) + "/"
                          + Regress.downloadState(suite.rmKeys[1]))
            Regress.check(!Regress.fileExists(suite.rmFiles[0])
                          && !Regress.fileExists(suite.rmFiles[1]),
                          "DLQ-12 确认后落盘页文件被删除",
                          "files not exist",
                          "f0=" + Regress.fileExists(suite.rmFiles[0])
                          + " f1=" + Regress.fileExists(suite.rmFiles[1]))
            Regress.check(!Regress.fileExists(suite.rmDirs[0] + "/.jm-download.json")
                          && !Regress.fileExists(suite.rmDirs[1] + "/.jm-download.json"),
                          "DLQ-12 确认后任务 meta 被删除",
                          "meta not exist", "meta checked")
            Regress.check(Downloads.totalCount === suite.rmBase,
                          "DLQ-12 队列回到基线", String(suite.rmBase),
                          String(Downloads.totalCount))
            Regress.check(ctx.toastLogHas(toasts, "downloads", "text", "已移除 2 个任务"),
                          "DLQ-12 页面确认删除弹出移除数量 toast",
                          "downloads|text|已移除 2 个任务",
                          "[" + toasts.join(" ; ") + "]")
            Regress.check(warn === "", "DLQ-12 确认删除无 QML 错误", "无", warn)
        }, 4000, function() {
            return suite.allTasksInState(suite.rmKeys, -1)
                && !Regress.fileExists(suite.rmFiles[0])
                && !Regress.fileExists(suite.rmFiles[1])
        })

        ctx.addStep("DLQ-12 无 confirm 仅删记录：removeMany(deleteFiles=false) 保留磁盘文件", function() {
            Regress.blockNetwork()
            suite.rmKey3 = "regress-dl9-rm/rm3"
            Regress.enqueueDownload("regress-dl9-rm", "D09移除作品", "rm3", "移除章节3")
            Downloads.pauseAll()
            suite.rmDir3 = Regress.downloadDir(suite.rmKey3)
            suite.rmFile3 = suite.rmDir3 + "/00001.jpg"
            Regress.writeFile(suite.rmFile3, "keep-page-bytes")
            Regress.takeToastLog()
            Downloads.removeMany([suite.rmKey3], false)
        }, function() {
            var toasts = Regress.takeToastLog()
            var warn = Regress.takeWarnings()
            Regress.check(Regress.downloadState(suite.rmKey3) === -1,
                          "DLQ-12 仅删记录：任务移出队列", "state=-1",
                          "state=" + Regress.downloadState(suite.rmKey3))
            Regress.check(Regress.fileExists(suite.rmFile3),
                          "DLQ-12 仅删记录：磁盘页文件保留", "file exists",
                          "exists=" + Regress.fileExists(suite.rmFile3))
            Regress.check(!Regress.fileExists(suite.rmDir3 + "/.jm-download.json"),
                          "DLQ-12 仅删记录：任务 meta 被移除", "meta not exist",
                          "exists=" + Regress.fileExists(suite.rmDir3 + "/.jm-download.json"))
            Regress.check(Downloads.totalCount === suite.baseCount,
                          "DLQ-12 仅删记录后队列回到基线", String(suite.baseCount),
                          String(Downloads.totalCount))
            Regress.check(ctx.toastLogHas(toasts, "downloads", "text", "已移除 1 个任务"),
                          "DLQ-12 仅删记录弹出移除 toast",
                          "downloads|text|已移除 1 个任务",
                          "[" + toasts.join(" ; ") + "]")
            Regress.check(warn === "", "DLQ-12 仅删记录无 QML 错误", "无", warn)
        }, 900)

        ctx.addStep("DLQ-13 收尾", function() {
            Regress.suppressNetworkChapterForTest(false)
            var keys = []
            for (var i = 0; i < Downloads.tasks.length; ++i)
                keys.push(Downloads.tasks[i].key)
            if (keys.length > 0)
                Downloads.removeMany(keys, true)
            Toasts.clear()
            Regress.takeToastLog()
            Regress.takeApiLogs()
            Nav.go("home", {})
        }, function() {
            var warn = Regress.takeWarnings()
            var item = ctx.host.currentPageItem()
            Regress.check(Downloads.totalCount === suite.baseCount,
                          "DLQ-13 收尾队列回到基线", String(suite.baseCount),
                          String(Downloads.totalCount))
            Regress.check(Nav.currentPage === "home" && item !== null
                          && item.pageId === "home" && warn === "",
                          "DLQ-13 回到首页且无 QML 错误", "page=home 无错误",
                          "page=" + Nav.currentPage + " warn='" + warn + "'")
        }, 320)
    }

    property bool imported: false
    property string convertNone: "x"
    property string convertBad: "x"
    property string fmtOk: ""
    property string fmtBad: "x"
}
