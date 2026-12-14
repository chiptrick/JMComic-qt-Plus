// 阅读器超分（本张 / 自动 / 取消 / 缓存 / 越界）的回归套件。
//
// 测试目标：
//   验证「超分 → 推理 → 结果顶替原图」这条链路在 QML 侧真的接上了：
//   菜单/快捷键触发的本张超分会把 ReaderImage 的 source 换成超分缓存图，
//   再次触发回到原图，自动超分会把已到货的页全部跑完，取消全部能清空状态，
//   越界页号不崩也不改状态。
//
// 为什么必须测到 QML 层：ReaderVm 的状态机由宿主测试覆盖（test_reader_vm），
// 但「srPaths 变了 → 页面上的图真的换了」只有 QML 能断言——历史缺陷正是
// 状态机没问题、界面没换图。
//
// 夹具：单帧 GIF（Regress.writeGif 自己拼字节，Qt 只读不写 GIF）。
// 64×64 足够小，CPU 推理也在秒级；大图会把整轮门禁拖到分钟级。
//
// 覆盖场景：
//   正常   SR-01 打开本地目录，超分可用且模型/倍数已就绪
//   正常   SR-02 本张超分：推理完成、srPaths 有值、状态机收口
//   正常   SR-03 界面真的换成了超分图（source + 原始尺寸 = 原图 × 倍数）
//   边界   SR-04 再次触发同一页 = 取消并回到原图
//   正常   SR-05 自动超分：已到货的页全部跑完
//   边界   SR-06 取消全部：srPaths 清空、界面回到原图
//   极端   SR-07 越界页号：不崩、不改状态、无 QML 错误
//   收尾   SR-08 离开阅读器并恢复偏好
//
// 前置条件：
//   * 门禁方式启动（配置/数据目录隔离、网络阻断）：
//       cpp\shell\qmlui\build\jmcomic_qml.exe --regress-suite reader-sr
//   * 程序目录（或 JM_ORT_DIR / JM_SR_MODEL_DIR）有 onnxruntime.dll 与模型；
//     没有时整套 SKIP（不冒充通过）。
import QtQuick
import JmUi

Item {
    id: suite

    property var ctx: null
    property var item: null
    property string dir: ""
    property string srPath: ""

    function srcOf(index) {
        return "file:///" + Reader.pages[index]
    }

    function build(ctx) {
        suite.ctx = ctx
        suite.dir = Regress.tempDir("sr-pages")
        var ok = Regress.writeGif(suite.dir + "/a.gif", 1, 64, 64, 10, 0)
        ok = ok && Regress.writeGif(suite.dir + "/b.gif", 1, 64, 64, 10, 0)
        if (!ok) {
            Regress.skip("阅读器超分套件", "夹具写入失败（隔离目录不可写）")
            return
        }

        // 可用性在构建阶段就能判定（CanAttempt 只查文件），没有就直接整套跳过。
        Reader.refreshSr()
        if (!Reader.srAvailable) {
            Regress.skip("阅读器超分套件", "超分不可用：" + Reader.srReason)
            return
        }

        ctx.addStep("SR-01 打开本地目录并确认超分就绪", function() {
            Regress.blockNetwork()
            Reader.autoSr = false
            Reader.cancelSrAll()
            Reader.mode = 0
            Reader.zoom = 100
            Nav.go("reader", { localDir: suite.dir })
        }, function() {
            suite.item = ctx.host.currentPageItem()
            var warn = Regress.takeWarnings()
            Regress.check(Nav.currentPage === "reader" && suite.item !== null
                          && suite.item.pageId === "reader",
                          "SR-01 进入 reader 页面", "page=reader",
                          "page=" + Nav.currentPage)
            Regress.check(Reader.pages.length === 2 && Reader.error === "",
                          "SR-01 目录里的两张图被识别为可读图片", "pages=2 error=''",
                          "pages=" + Reader.pages.length + " error='" + Reader.error + "'")
            Regress.check(Reader.srAvailable && Reader.srModel !== "" && Reader.srScale > 0,
                          "SR-01 超分可用且模型/倍数已就绪",
                          "available model!='' scale>0",
                          "available=" + Reader.srAvailable + " model='" + Reader.srModel
                          + "' scale=" + Reader.srScale)
            Regress.check(Reader.srAnyActive() === false && Reader.srBusy === false,
                          "SR-01 初始没有任何超分状态", "false/false",
                          "any=" + Reader.srAnyActive() + " busy=" + Reader.srBusy)
            Regress.check(warn === "", "SR-01 打开阅读器无 QML 错误", "无", warn)
        }, 400)

        ctx.addStep("SR-02 本张超分：发起并等推理完成", function() {
            Reader.toggleSr(0)
        }, function() {
            Regress.check(Reader.srBusy === false,
                          "SR-02 推理结束后 busy 收口", "busy=false",
                          "busy=" + Reader.srBusy)
            Regress.check(Reader.srActive(0) && Reader.srPaths[0] !== "",
                          "SR-02 该页已换成超分图", "srActive=true path!=''",
                          "srActive=" + Reader.srActive(0) + " path='" + Reader.srPaths[0] + "'")
            Regress.check(Reader.srPending(0) === false,
                          "SR-02 该页不在排队/处理中", "pending=false",
                          "pending=" + Reader.srPending(0))
            suite.srPath = Reader.srPaths[0]
        }, 120000, function() { return !Reader.srBusy })

        ctx.addStep("SR-03 界面真的换成了超分图", function() {}, function() {
            var warn = Regress.takeWarnings()
            var img = ctx.findByName(suite.item, "readerImage")
            Regress.check(img !== null && String(img.source) === "file:///" + suite.srPath,
                          "SR-03 ReaderImage 的 source 已指向超分缓存图",
                          "file:///" + suite.srPath,
                          img === null ? "null" : String(img.source))
            Regress.check(img !== null && img.status === Image.Ready,
                          "SR-03 超分图加载完成", "Ready",
                          img === null ? "null" : String(img.status))
            Regress.check(img !== null && img.sourceSize.width === 64 * Reader.srScale
                          && img.sourceSize.height === 64 * Reader.srScale,
                          "SR-03 超分图尺寸 = 原图 × 倍数",
                          (64 * Reader.srScale) + "x" + (64 * Reader.srScale),
                          img === null ? "null"
                                       : (img.sourceSize.width + "x" + img.sourceSize.height))
            Regress.check(warn === "", "SR-03 换图过程无 QML 错误", "无", warn)
        }, 20000, function() {
            var img = ctx.findByName(suite.item, "readerImage")
            return img !== null && img.status === Image.Ready
        })

        ctx.addStep("SR-04 再次触发同一页 = 取消并回到原图", function() {
            Reader.toggleSr(0)
        }, function() {
            var img = ctx.findByName(suite.item, "readerImage")
            Regress.check(Reader.srActive(0) === false && Reader.srPaths[0] === "",
                          "SR-04 该页超分已取消", "srActive=false path=''",
                          "srActive=" + Reader.srActive(0) + " path='" + Reader.srPaths[0] + "'")
            Regress.check(Reader.srBusy === false && Reader.srAnyActive() === false,
                          "SR-04 取消不产生新的推理任务", "busy=false any=false",
                          "busy=" + Reader.srBusy + " any=" + Reader.srAnyActive())
            Regress.check(img !== null && String(img.source) === suite.srcOf(0),
                          "SR-04 界面回到原图", suite.srcOf(0),
                          img === null ? "null" : String(img.source))
        }, 300)

        ctx.addStep("SR-05 自动超分：已到货的页全部跑完", function() {
            Reader.autoSr = true
        }, function() {
            Regress.check(Reader.srActive(0) && Reader.srActive(1),
                          "SR-05 两页都已换成超分图", "true/true",
                          "p0=" + Reader.srActive(0) + " p1=" + Reader.srActive(1))
            Regress.check(Reader.srBusy === false,
                          "SR-05 队列跑完后 busy 收口", "busy=false",
                          "busy=" + Reader.srBusy)
            Regress.check(Reader.srPaths[0] === suite.srPath,
                          "SR-05 同模型/倍数/页序复用同一份缓存（不重算）",
                          suite.srPath, String(Reader.srPaths[0]))
        }, 240000, function() {
            return Reader.srActive(0) && Reader.srActive(1) && !Reader.srBusy
        })

        ctx.addStep("SR-06 取消全部：状态与界面都回到原图", function() {
            Reader.autoSr = false
            Reader.cancelSrAll()
        }, function() {
            var img = ctx.findByName(suite.item, "readerImage")
            Regress.check(Reader.srAnyActive() === false,
                          "SR-06 没有任何页处于超分状态", "false",
                          "any=" + Reader.srAnyActive())
            // 取消后 srPaths 可能整体清空（长度 0）而不是"每页一个空串"：
            // 两种形态对界面等价（sourceAt 取不到就回落到原图），都算清空。
            var p0 = Reader.srPaths.length > 0 ? Reader.srPaths[0] : ""
            var p1 = Reader.srPaths.length > 1 ? Reader.srPaths[1] : ""
            Regress.check(Reader.srActive(0) === false && Reader.srActive(1) === false
                          && p0 === "" && p1 === "",
                          "SR-06 srPaths 已清空", "两页都不是超分图",
                          "active0=" + Reader.srActive(0) + " active1=" + Reader.srActive(1)
                          + " p0='" + p0 + "' p1='" + p1 + "'")
            Regress.check(img !== null && String(img.source) === suite.srcOf(0),
                          "SR-06 界面回到原图", suite.srcOf(0),
                          img === null ? "null" : String(img.source))
        }, 300)

        ctx.addStep("SR-07 越界页号：不崩、不改状态", function() {
            Reader.toggleSr(-1)
            Reader.toggleSr(99)
            Reader.toggleSr(Reader.pages.length)
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Reader.srBusy === false && Reader.srAnyActive() === false,
                          "SR-07 越界触发不产生任务", "busy=false any=false",
                          "busy=" + Reader.srBusy + " any=" + Reader.srAnyActive())
            Regress.check(Reader.pages.length === 2 && Reader.error === "",
                          "SR-07 页面状态未被越界调用改掉", "pages=2 error=''",
                          "pages=" + Reader.pages.length + " error='" + Reader.error + "'")
            Regress.check(warn === "", "SR-07 无 QML 错误", "无", warn)
        }, 200)

        ctx.addStep("SR-08 收尾：离开阅读器并恢复偏好", function() {
            Reader.close()
            Nav.go("home", {})
            Reader.mode = ctx.saved.readerMode
            Reader.zoom = ctx.saved.readerZoom
            Reader.autoSr = ctx.saved.readerAutoSr
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Nav.currentPage === "home",
                          "SR-08 已离开阅读器回到 home", "home", Nav.currentPage)
            Regress.check(Reader.srBusy === false && Reader.srAnyActive() === false,
                          "SR-08 离开后没有残留的超分任务", "busy=false any=false",
                          "busy=" + Reader.srBusy + " any=" + Reader.srAnyActive())
            Regress.check(warn === "", "SR-08 套件全程无 QML 错误", "无", warn)
        }, 200)
    }
}
