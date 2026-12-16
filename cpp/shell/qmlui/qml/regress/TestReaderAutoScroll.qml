// P1-9 自动滚动 / 自动翻页 的回归套件。
//
// 测试目标：
//   验证 PageReader 的自动滚动（滚动模式）与自动翻页（翻页模式）真的在推进、
//   到底会停、跨章会续、偏好越界会夹紧，以及「没有页 / 加载中」时不会空跑。
//   定时器是否真的在跑用真实 QML Timer 验证（不是只调 autoStep()），
//   到底 / 跨章 / 夹紧等需要精确取值的场景直接调 autoStep()，避免计时抖动。
//
// 覆盖场景：
//   正常   AS-01 两章「全部阅读」打开、滚动模式内容可滚
//   正常   AS-02 自动滚动由真实定时器推进 contentY
//   正常   AS-03 停止后不再推进（幂等）
//   正常   AS-04 滚动到底自动跨到下一章并保持运行
//   正常   AS-05 翻页模式由真实定时器按 turnMs 翻页
//   边界   AS-06 最后一章到底自动停止（不循环、不越界跳章）
//   边界   AS-07 翻页模式末页到底自动停止
//   边界   AS-08 双页模式 unitSize=2：奇数页的尾格只有一张、翻一格走两页
//   边界   AS-09 scrollStep 夹紧到 1 时每步只推进 1px
//   极端   AS-10 空目录（pages 为空）时自动滚动立即停止
//   极端   AS-11 在线章节加载中（页未到货）时定时器不启动
//   极端   AS-12 偏好越界（0 / 负数 / 超大）全部夹紧并落盘
//   极端   AS-13 重复开关 10 次 + 到底重复推进 5 次，不越界、不改页码
//
// 前置条件：
//   * 以门禁方式启动（配置/数据目录已隔离、网络已阻断）：
//       cpp\shell\qmlui\build\jmcomic_qml.exe --regress
//       cpp\shell\qmlui\build\jmcomic_qml.exe --regress-suite reader-autoscroll
//   * E-04：夹具由 Regress.seedReaderImages 自生成（不依赖仓库 docs/testdata）；
//     每章张数由 suite.fixtureCount 显式给出，断言不依赖"前 3 张"这类隐含契约。
//     夹具写入失败时整套记 SKIP，不冒充通过。
//
// 运行命令：
//   单独跑：jmcomic_qml.exe --regress-suite reader-autoscroll
//   整轮跑：jmcomic_qml.exe --regress
import QtQuick
import JmUi

Item {
    id: suite

    property var ctx: null
    property var item: null
    property var sv: null
    property var timer: null

    property string dirA: ""
    property string dirB: ""
    property string dirEmpty: ""
    property int copiedA: -1
    property int copiedB: -1
    // 夹具显式契约：每章 3 张（自生成固定尺寸图片）
    readonly property int fixtureCount: 3

    property real stopY: -1
    property int beforeCurrent: -1
    property int pageCountA: -1
    property var clamped: ({})

    function maxY() {
        return Math.max(0, suite.sv.contentHeight - suite.sv.height)
    }

    function build(ctx) {
        suite.ctx = ctx
        // 夹具在 build 里同步生成：拿不到夹具就直接 SKIP，不留半截用例。
        suite.dirA = Regress.tempDir("auto-ch1")
        suite.dirB = Regress.tempDir("auto-ch2")
        suite.dirEmpty = Regress.tempDir("auto-empty")
        suite.copiedA = Regress.seedReaderImages(suite.dirA, suite.fixtureCount)
        suite.copiedB = Regress.seedReaderImages(suite.dirB, suite.fixtureCount)
        if (suite.copiedA !== suite.fixtureCount
                || suite.copiedB !== suite.fixtureCount) {
            Regress.skip("P1-9 自动滚动 / 自动翻页套件",
                         "自生成阅读夹具失败（期望每章 " + suite.fixtureCount
                         + " 张，实际 " + suite.copiedA + "/" + suite.copiedB + "）")
            return
        }

        ctx.addStep("AS-01 打开两章「全部阅读」", function() {
            Regress.blockNetwork()
            Reader.mode = 0
            Reader.zoom = 100
            Reader.scrollStep = 40
            Reader.scrollMs = 16
            Reader.turnMs = 500
            Nav.go("reader", {
                localDirs: [
                    { dir: suite.dirA, name: "第一章" },
                    { dir: suite.dirB, name: "第二章" }
                ]
            })
        }, function() {
            var item = ctx.host.currentPageItem()
            var sv = item ? ctx.findByName(item, "scrollView") : null
            var timer = item ? ctx.findByName(item, "autoTimer") : null
            var warn = Regress.takeWarnings()
            suite.item = item
            suite.sv = sv
            suite.timer = timer
            Regress.check(Nav.currentPage === "reader" && item !== null
                          && item.pageId === "reader",
                          "AS-01 进入 reader 页面", "page=reader",
                          "page=" + Nav.currentPage)
            Regress.check(Reader.pages.length === suite.fixtureCount * 2
                          && Reader.pages.length === suite.copiedA + suite.copiedB,
                          "AS-01 两章页数串成一本（显式夹具 " + suite.fixtureCount + "×2）",
                          String(suite.fixtureCount * 2),
                          String(Reader.pages.length))
            Regress.check(Reader.localChapters.length === 2
                          && Reader.localChapterIndex === 0,
                          "AS-01 本地章节列表为两章且当前在第一章", "2 / index=0",
                          Reader.localChapters.length + " / index="
                          + Reader.localChapterIndex)
            Regress.check(item !== null && item.scrollMode === true
                          && sv !== null && sv.visible === true,
                          "AS-01 滚动模式下 ListView 可见",
                          "scrollMode=true scrollView.visible=true",
                          "scrollMode=" + (item ? item.scrollMode : "-")
                          + " sv=" + (sv !== null ? sv.visible : "null"))
            Regress.check(sv !== null && sv.contentHeight > sv.height + 1,
                          "AS-01 内容高于视口（确实可滚）",
                          "contentHeight > height",
                          sv === null ? "null"
                                      : (sv.contentHeight + " vs " + sv.height))
            Regress.check(timer !== null && timer.running === false,
                          "AS-01 未开启时自动定时器不运行",
                          "running=false",
                          timer === null ? "null" : String(timer.running))
            Regress.check(warn === "",
                          "AS-01 打开阅读器无 QML 错误", "无", warn)
        }, 320)

        ctx.addStep("AS-02 自动滚动由真实定时器推进", function() {
            suite.item.autoRunning = true
        }, function() {
            Regress.check(suite.sv.contentY > 0,
                          "AS-02 真实定时器推进了 contentY", ">0",
                          String(suite.sv.contentY))
            Regress.check(suite.sv.contentY <= suite.maxY(),
                          "AS-02 推进量不超过内容边界",
                          "<=" + suite.maxY(), String(suite.sv.contentY))
            Regress.check(suite.timer.running === true
                          && suite.item.autoRunning === true,
                          "AS-02 自动滚动期间定时器在跑",
                          "running=true autoRunning=true",
                          "running=" + suite.timer.running + " autoRunning="
                          + suite.item.autoRunning)
        }, 220)

        ctx.addStep("AS-03 停止后不再推进", function() {
            suite.item.autoRunning = false
            suite.stopY = suite.sv.contentY
        }, function() {
            Regress.check(suite.sv.contentY === suite.stopY,
                          "AS-03 停止后 contentY 不再变化",
                          String(suite.stopY), String(suite.sv.contentY))
            Regress.check(suite.timer.running === false,
                          "AS-03 停止后定时器不运行", "false",
                          String(suite.timer.running))
        }, 200)

        ctx.addStep("AS-04 滚动到底自动跨章", function() {
            suite.item.autoRunning = true
            suite.sv.contentY = suite.maxY()
            suite.item.autoStep()
        }, function() {
            Regress.check(Reader.localChapterIndex === 1,
                          "AS-04 到底自动跳到第二章", "1",
                          String(Reader.localChapterIndex))
            Regress.check(suite.item.current === suite.copiedA,
                          "AS-04 页码落在第二章首页",
                          String(suite.copiedA), String(suite.item.current))
            Regress.check(suite.item.autoRunning === true,
                          "AS-04 跨章成功后自动滚动保持开启", "true",
                          String(suite.item.autoRunning))
        }, 120)

        ctx.addStep("AS-05 翻页模式按 turnMs 自动翻页", function() {
            suite.item.autoRunning = false
            Reader.mode = 1
            suite.item.current = 0
            Reader.turnMs = 500
            suite.item.autoRunning = true
        }, function() {
            Regress.check(suite.item.scrollMode === false,
                          "AS-05 已切到翻页模式", "scrollMode=false",
                          String(suite.item.scrollMode))
            Regress.check(suite.timer.interval === 500,
                          "AS-05 翻页间隔取 turnMs（下限 500ms）", "500",
                          String(suite.timer.interval))
            Regress.check(suite.item.current >= 1,
                          "AS-05 真实定时器触发了自动翻页", ">=1",
                          String(suite.item.current))
        }, 700)

        ctx.addStep("AS-06 最后一章到底自动停止", function() {
            suite.item.autoRunning = false
            Reader.mode = 0
            suite.sv.contentY = suite.maxY()
            suite.item.autoRunning = true
            suite.item.autoStep()
        }, function() {
            Regress.check(Reader.localChapterIndex === 1,
                          "AS-06 没有越界跳到不存在的第三章", "1",
                          String(Reader.localChapterIndex))
            Regress.check(suite.item.autoRunning === false,
                          "AS-06 最后一章到底自动停止（不循环）", "false",
                          String(suite.item.autoRunning))
            Regress.check(suite.timer.running === false,
                          "AS-06 停止后定时器不运行", "false",
                          String(suite.timer.running))
        }, 120)

        ctx.addStep("AS-07 翻页模式末页到底自动停止", function() {
            suite.item.autoRunning = false
            Reader.mode = 1
            suite.item.current = Reader.pages.length - 1
            suite.item.autoStep()
        }, function() {
            Regress.check(suite.item.autoRunning === false,
                          "AS-07 末页到底自动停止", "false",
                          String(suite.item.autoRunning))
            Regress.check(suite.item.current === Reader.pages.length - 1,
                          "AS-07 末页不会循环回首页",
                          String(Reader.pages.length - 1),
                          String(suite.item.current))
        }, 120)

        ctx.addStep("AS-08 双页模式翻一格走两页", function() {
            suite.item.autoRunning = false
            Reader.openLocal(suite.dirA)
            Reader.mode = 2
            suite.item.current = 0
            suite.pageCountA = Reader.pages.length
            suite.item.autoStep()
        }, function() {
            // 夹具张数由 suite.fixtureCount 显式契约给出（不再依赖"仓库前 3 张"）。
            var unitSize = suite.item.unitSize
            var expectUnits = Math.ceil(suite.fixtureCount / unitSize)
            Regress.check(suite.pageCountA === suite.fixtureCount
                          && unitSize === 2 && expectUnits === 2
                          && suite.item.unitCount === expectUnits,
                          "AS-08 显式 " + suite.fixtureCount + " 页夹具在双页模式下为 2 格、每格 2 页",
                          "pages=" + suite.fixtureCount
                          + " unitSize=2 unitCount=" + expectUnits,
                          "pages=" + suite.pageCountA + " unitSize=" + unitSize
                          + " expectUnits=" + expectUnits + " unitCount="
                          + suite.item.unitCount)
            Regress.check(suite.item.current === unitSize,
                          "AS-08 翻一格从第 1 页落到第 3 页（奇数尾格只有一张）",
                          String(unitSize), String(suite.item.current))
        }, 160)

        ctx.addStep("AS-08b 双页模式尾格到底自动停止", function() {
            suite.item.autoRunning = true
            suite.item.autoStep()
        }, function() {
            Regress.check(suite.item.autoRunning === false,
                          "AS-08b 尾格（current+2 >= 页数）到底自动停止", "false",
                          String(suite.item.autoRunning))
            Regress.check(suite.item.current === suite.fixtureCount - 1,
                          "AS-08b 停止时页码不变（停在尾格首张）",
                          String(suite.fixtureCount - 1),
                          String(suite.item.current))
        }, 120)

        ctx.addStep("AS-09 步长夹紧到 1 时每步只走 1px", function() {
            Reader.openLocal(suite.dirA)
            Reader.mode = 0
            suite.item.autoRunning = false
            suite.sv = ctx.findByName(suite.item, "scrollView")
            Reader.scrollStep = 0
            suite.sv.contentY = 0
            suite.item.autoStep()
        }, function() {
            Regress.check(Reader.scrollStep === 1,
                          "AS-09 scrollStep=0 被夹紧到 1", "1",
                          String(Reader.scrollStep))
            Regress.check(suite.sv.contentY === 1,
                          "AS-09 夹紧后每一步只推进 1px", "1",
                          String(suite.sv.contentY))
        }, 160)

        ctx.addStep("AS-10 空目录没有页时自动停止", function() {
            suite.item.autoRunning = false
            Reader.openLocal(suite.dirEmpty)
            Reader.mode = 0
            suite.item.autoRunning = true
            suite.item.autoStep()
        }, function() {
            Regress.check(Reader.pages.length === 0 && Reader.error !== "",
                          "AS-10 空目录没有可读图片并给出错误",
                          "pages=0 error!=空",
                          "pages=" + Reader.pages.length + " error='" + Reader.error + "'")
            Regress.check(suite.item.autoRunning === false,
                          "AS-10 没有页时自动滚动立即停止", "false",
                          String(suite.item.autoRunning))
            Regress.check(suite.timer.running === false,
                          "AS-10 没有页时定时器不运行", "false",
                          String(suite.timer.running))
        }, 160)

        ctx.addStep("AS-11 加载中（页未到货）时定时器不启动", function() {
            suite.item.autoRunning = true
            Reader.open("regress-loading", "加载中")
            // 必须同步断言：等一步之后加载已经失败，loading 早就变回 false 了。
            Regress.check(Reader.loading === true,
                          "AS-11 在线章节打开后进入加载态", "true",
                          String(Reader.loading))
            Regress.check(suite.timer.running === false,
                          "AS-11 加载中且页未到货时定时器不启动", "false",
                          String(suite.timer.running))
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Reader.pages.length === 0,
                          "AS-11 离线加载失败后没有任何页", "0",
                          String(Reader.pages.length))
            Regress.check(warn === "",
                          "AS-11 加载失败路径无 QML 错误", "无", warn)
        }, 500)

        ctx.addStep("AS-12 偏好越界夹紧并落盘", function() {
            Reader.scrollStep = 0
            suite.clamped.step0 = Reader.scrollStep
            Reader.scrollStep = -5
            suite.clamped.stepNeg = Reader.scrollStep
            Reader.scrollStep = 9999
            suite.clamped.stepMax = Reader.scrollStep
            Reader.scrollMs = 0
            suite.clamped.ms0 = Reader.scrollMs
            Reader.scrollMs = -1
            suite.clamped.msNeg = Reader.scrollMs
            Reader.scrollMs = 99999
            suite.clamped.msMax = Reader.scrollMs
            Reader.turnMs = 0
            suite.clamped.turn0 = Reader.turnMs
            Reader.turnMs = -1
            suite.clamped.turnNeg = Reader.turnMs
            Reader.turnMs = 999999
            suite.clamped.turnMax = Reader.turnMs
        }, function() {
            var c = suite.clamped
            Regress.check(c.step0 === 1 && c.stepNeg === 1 && c.stepMax === 400,
                          "AS-12 scrollStep 夹紧到 1..400", "0/-5→1，9999→400",
                          "0→" + c.step0 + " -5→" + c.stepNeg + " 9999→" + c.stepMax)
            Regress.check(c.ms0 === 16 && c.msNeg === 16 && c.msMax === 2000,
                          "AS-12 scrollMs 夹紧到 16..2000", "0/-1→16，99999→2000",
                          "0→" + c.ms0 + " -1→" + c.msNeg + " 99999→" + c.msMax)
            Regress.check(c.turn0 === 500 && c.turnNeg === 500 && c.turnMax === 120000,
                          "AS-12 turnMs 夹紧到 500..120000",
                          "0/-1→500，999999→120000",
                          "0→" + c.turn0 + " -1→" + c.turnNeg + " 999999→" + c.turnMax)
            Regress.check(Regress.iniValue("reader/scrollStep") === "400"
                          && Regress.iniValue("reader/scrollMs") === "2000"
                          && Regress.iniValue("reader/turnMs") === "120000",
                          "AS-12 夹紧后的值落盘到 ui.ini",
                          "scrollStep=400 scrollMs=2000 turnMs=120000",
                          "scrollStep=" + Regress.iniValue("reader/scrollStep")
                          + " scrollMs=" + Regress.iniValue("reader/scrollMs")
                          + " turnMs=" + Regress.iniValue("reader/turnMs"))
        }, 60)

        ctx.addStep("AS-13 重复开关与重复推进", function() {
            Reader.openLocal(suite.dirA)
            Reader.mode = 0
            suite.item.autoRunning = false
            suite.sv = ctx.findByName(suite.item, "scrollView")
            for (var i = 0; i < 10; ++i)
                suite.item.autoRunning = (i % 2 === 0)
            suite.sv.contentY = suite.maxY()
            suite.beforeCurrent = suite.item.current
            for (var j = 0; j < 5; ++j)
                suite.item.autoStep()
        }, function() {
            Regress.check(suite.item.autoRunning === false,
                          "AS-13 开关 10 次后停在关闭态", "false",
                          String(suite.item.autoRunning))
            Regress.check(suite.timer.running === false,
                          "AS-13 关闭态下定时器不运行", "false",
                          String(suite.timer.running))
            Regress.check(suite.item.current === suite.beforeCurrent,
                          "AS-13 到底重复推进 5 次不改页码",
                          String(suite.beforeCurrent), String(suite.item.current))
        }, 160)

        ctx.addStep("AS-14 收尾：离开阅读器并恢复偏好", function() {
            suite.item.autoRunning = false
            Reader.close()
            Nav.go("home", {})
            Reader.mode = ctx.saved.readerMode
            Reader.zoom = ctx.saved.readerZoom
            Reader.turnMs = ctx.saved.readerTurnMs
            Reader.scrollStep = ctx.saved.readerScrollStep
            Reader.scrollMs = ctx.saved.readerScrollMs
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Nav.currentPage === "home",
                          "AS-14 已离开阅读器回到 home", "home",
                          Nav.currentPage)
            Regress.check(Reader.zoom === ctx.saved.readerZoom
                          && Reader.mode === ctx.saved.readerMode,
                          "AS-14 阅读偏好已恢复原值",
                          "mode=" + ctx.saved.readerMode + " zoom="
                          + ctx.saved.readerZoom,
                          "mode=" + Reader.mode + " zoom=" + Reader.zoom)
            Regress.check(warn === "",
                          "AS-14 套件全程无 QML 错误", "无", warn)
        }, 200)
    }
}
