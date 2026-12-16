// P1-15 GIF 动图播放 的回归套件。
//
// 测试目标：
//   验证阅读器里的动图（ReaderImage 内的 AnimatedImage）在正常与异常输入下都按预期
//   工作：有效多帧 GIF 能加载、帧会推进、可见性变化会停 / 复播、切页后旧动图被回收；
//   零帧 / 截断 / 零字节 / 非图片内容 / 越界索引 / 不存在的路径都不会让阅读器崩，
//   也不会把「加载失败」伪装成「播放中」。
//
// 夹具：Qt 的图像插件只读 GIF、不能写，所以由 Regress.writeGif 自己拼字节
// （frames / w / h / delayCs / truncateTo 五个参数覆盖正常、单帧、零帧、截断、超大）。
// 路径类极端（不存在 / 空串）走页面内的 ReaderImage 探针，因为 openLocal 只会列出
// 真实存在的文件，无法从目录侧构造。
//
// 覆盖场景：
//   正常   GF-01 3 帧 GIF 加载成功、frameCount 正确、处于播放态
//   正常   GF-02 帧确实在推进（两次采样不同）
//   正常   GF-03 动图自身不可见时停止推进，恢复可见后复播
//   正常   GF-10 30 帧 64×64 的大动图仍能完整加载
//   正常   GF-11 中文 + 空格路径下的动图能正常加载
//   边界   GF-05 单帧 GIF：frameCount=1 且不推进
//   边界   GF-04 切页后旧页的动图被回收（不再后台解码）
//   边界   GF-12 越界索引 / 空索引返回空路径
//   极端   GF-06 零帧 GIF（只有头与循环扩展）不产生可用帧
//   极端   GF-07 截断的 GIF 判定为加载失败
//   极端   GF-08 零字节文件判定为加载失败
//   极端   GF-09 非图片文本内容判定为加载失败
//   极端   GF-13 不存在的路径 / 空路径：不崩、不显示破图
//
// 前置条件：
//   * 以门禁方式启动（配置/数据目录已隔离、网络已阻断）：
//       cpp\shell\qmlui\build\jmcomic_qml.exe --regress
//       cpp\shell\qmlui\build\jmcomic_qml.exe --regress-suite reader-gif
//   * Qt 安装带 qgif 图像插件（AnimatedImage 播放 GIF 的前提）。
//
// 运行命令：
//   单独跑：jmcomic_qml.exe --regress-suite reader-gif
//   整轮跑：jmcomic_qml.exe --regress
import QtQuick
import JmUi

Item {
    id: suite

    property var ctx: null
    property var item: null
    property var img: null
    property var ri: null

    property string dirOk: ""
    property string dirOne: ""
    property string dirZero: ""
    property string dirTrunc: ""
    property string dirEmpty: ""
    property string dirText: ""
    property string dirBig: ""
    property string dirUnicode: ""
    property string dirMulti: ""

    property int frameA: -1
    property int frameB: -1
    // E-04：帧推进不再靠 160ms 固定采样（夹具帧间隔 100ms，仅 60ms 余量）。
    // 改由 currentFrameChanged 信号置位 + until 条件轮询等待帧号变化。
    property bool frameAdvanceSeen: false
    property bool waitingFrame: false
    property var sources: []

    // 监听动图真实 currentFrameChanged 信号（替代固定时长采样）。
    Connections {
        target: suite.img
        function onCurrentFrameChanged() {
            if (suite.waitingFrame && suite.img
                    && suite.img.currentFrame !== suite.frameA)
                suite.frameAdvanceSeen = true
        }
    }

    // 路径类极端的探针：openLocal 只能列出真实存在的文件，路径本身的问题从这里测。
    ReaderImage {
        id: pathProbe
        x: -1000
        y: -1000
        width: 64
        height: 64
        source: ""
    }

    function path(dir, name) {
        return dir + "/" + name
    }

    function srcOf(index) {
        return "file:///" + Reader.pages[index]
    }

    // 只统计翻页容器（Pager）里的动图：滚动模式的 ListView 在模式切换后仍可能留着
    // 旧委托，混在一起会把「委托被回收」判成假失败。source 是 url 类型，必须转成
    // 字符串才能和 srcOf() 做相等比较。
    function collectPagerSources() {
        var pager = ctx.findByName(suite.item, "pageView")
        var out = []
        if (!pager)
            return out
        var all = ctx.findAllByName(pager, "readerImage", 0)
        for (var i = 0; i < all.length; ++i)
            out.push(String(all[i].source))
        return out
    }

    // 图片读取失败告警的语义匹配（不硬编码 Qt 内部文案）：不同 Qt 版本的
    // AnimatedImage 解码失败文案可能不同，这里只按「读取/解码失败」语义归类。
    function isImageFailureWarning(part) {
        if (!part || part === "")
            return false
        var s = String(part).toLowerCase()
        return s.indexOf("error reading") >= 0
            || s.indexOf("error decoding") >= 0
            || s.indexOf("cannot read") >= 0
            || s.indexOf("unable to read") >= 0
            || s.indexOf("failed to read") >= 0
            || s.indexOf("failed to load") >= 0
            || s.indexOf("failed to decode") >= 0
            || s.indexOf("invalid image") >= 0
            || s.indexOf("unsupported image") >= 0
            || s.indexOf("animated image file") >= 0
    }

    function hasImageFailureWarning(warn) {
        var parts = String(warn || "").split(" | ")
        for (var i = 0; i < parts.length; ++i) {
            if (suite.isImageFailureWarning(parts[i]))
                return true
        }
        return false
    }

    // 图片读取失败会走 QML 警告。这类告警是极端输入的预期产物，必须单独认领，
    // 不能当成「还有别的错误」放过，也不能让它漏到收尾的「无残留 QML 错误」里。
    function unexpectedWarnings(warn) {
        var parts = String(warn || "").split(" | ")
        var out = []
        for (var i = 0; i < parts.length; ++i) {
            if (parts[i] !== "" && !suite.isImageFailureWarning(parts[i]))
                out.push(parts[i])
        }
        return out
    }

    function build(ctx) {
        suite.ctx = ctx
        suite.dirOk = Regress.tempDir("gif-ok")
        suite.dirOne = Regress.tempDir("gif-one")
        suite.dirZero = Regress.tempDir("gif-zero")
        suite.dirTrunc = Regress.tempDir("gif-trunc")
        suite.dirEmpty = Regress.tempDir("gif-empty")
        suite.dirText = Regress.tempDir("gif-text")
        suite.dirBig = Regress.tempDir("gif-big")
        suite.dirUnicode = Regress.tempDir("动图 夹具")
        suite.dirMulti = Regress.tempDir("gif-multi")

        var ok = Regress.writeGif(suite.path(suite.dirOk, "a.gif"), 3, 8, 8, 10, 0)
        ok = ok && Regress.writeGif(suite.path(suite.dirOne, "a.gif"), 1, 8, 8, 10, 0)
        ok = ok && Regress.writeGif(suite.path(suite.dirZero, "a.gif"), 0, 8, 8, 10, 0)
        ok = ok && Regress.writeGif(suite.path(suite.dirTrunc, "a.gif"), 3, 8, 8, 10, 20)
        ok = ok && Regress.writeFile(suite.path(suite.dirEmpty, "a.gif"), "")
        ok = ok && Regress.writeFile(suite.path(suite.dirText, "a.gif"),
                                     "这不是图片，只是一段文本。GIF89a")
        ok = ok && Regress.writeGif(suite.path(suite.dirBig, "a.gif"), 30, 64, 64, 5, 0)
        ok = ok && Regress.writeGif(suite.path(suite.dirUnicode, "动图.gif"), 3, 8, 8, 10, 0)
        for (var i = 0; i < 3; ++i) {
            ok = ok && Regress.writeGif(
                suite.path(suite.dirMulti, ["a.gif", "b.gif", "c.gif"][i]),
                3, 8, 8, 10, 0)
        }
        if (!ok) {
            Regress.skip("P1-15 GIF 动图套件", "GIF 夹具写入失败（隔离目录不可写）")
            return
        }

        ctx.addStep("GF-01 打开 3 帧 GIF", function() {
            Regress.blockNetwork()
            // 门禁前面的用例会把 reader/autoSr 打开，超分会用推理结果顶替原图
            // （sourceAt 优先取 srPaths），动图夹具就会被换成 .jpg。这里关掉并清空，
            // 让每个用例断言的都是目录里的原始文件。
            Reader.autoSr = false
            Reader.cancelSrAll()
            Reader.mode = 0
            Reader.zoom = 100
            Nav.go("reader", { localDir: suite.dirOk })
        }, function() {
            var item = ctx.host.currentPageItem()
            var warn = Regress.takeWarnings()
            suite.item = item
            suite.img = item ? ctx.findByName(item, "readerImage") : null
            Regress.check(Nav.currentPage === "reader" && item !== null
                          && item.pageId === "reader",
                          "GF-01 进入 reader 页面", "page=reader",
                          "page=" + Nav.currentPage)
            Regress.check(Reader.pages.length === 1 && Reader.error === "",
                          "GF-01 目录里的 .gif 被识别为可读图片", "pages=1 error=''",
                          "pages=" + Reader.pages.length + " error='" + Reader.error + "'")
            Regress.check(suite.img !== null && suite.img.frameCount === 3,
                          "GF-01 动图帧数正确", "3",
                          suite.img === null ? "null" : String(suite.img.frameCount))
            Regress.check(suite.img !== null && suite.img.status === Image.Ready,
                          "GF-01 动图加载完成", "Ready",
                          suite.img === null ? "null" : String(suite.img.status))
            Regress.check(suite.img !== null && suite.img.playing === true,
                          "GF-01 可见时处于播放态", "playing=true",
                          suite.img === null ? "null" : String(suite.img.playing))
            Regress.check(warn === "", "GF-01 打开阅读器无 QML 错误", "无", warn)
        }, 400)

        ctx.addStep("GF-02 帧确实在推进", function() {
            suite.waitingFrame = true
            suite.frameAdvanceSeen = false
            suite.frameA = suite.img.currentFrame
        }, function() {
            suite.waitingFrame = false
            suite.frameB = suite.img.currentFrame
            Regress.check(suite.frameA >= 0 && suite.frameB >= 0
                          && suite.frameA < 3 && suite.frameB < 3,
                          "GF-02 采样到的帧号都在合法范围内", "0..2",
                          "A=" + suite.frameA + " B=" + suite.frameB)
            Regress.check(suite.frameA !== suite.frameB && suite.frameAdvanceSeen,
                          "GF-02 收到 currentFrameChanged 且帧号发生变化（真的在播）",
                          "A != B 且 currentFrameChanged 已触发",
                          "A=" + suite.frameA + " B=" + suite.frameB
                          + " seen=" + suite.frameAdvanceSeen)
        }, 3000, function() {
            return suite.waitingFrame && suite.frameAdvanceSeen
        })

        ctx.addStep("GF-03 自身不可见时停止推进", function() {
            suite.ri = suite.img.parent
            suite.ri.visible = false
        }, function() {
            Regress.check(suite.img.playing === false,
                          "GF-03 动图不可见时停止播放", "playing=false",
                          String(suite.img.playing))
        }, 200)

        ctx.addStep("GF-03b 恢复可见后复播", function() {
            suite.ri.visible = true
        }, function() {
            Regress.check(suite.img.playing === true && suite.img.status === Image.Ready,
                          "GF-03b 恢复可见后重新播放", "playing=true Ready",
                          "playing=" + suite.img.playing + " status=" + suite.img.status)
        }, 200)

        ctx.addStep("GF-05 单帧 GIF 不推进", function() {
            Reader.openLocal(suite.dirOne)
            Reader.mode = 0
        }, function() {
            var img = ctx.findByName(suite.item, "readerImage")
            suite.img = img
            suite.frameA = img === null ? -1 : img.currentFrame
        }, 400)

        ctx.addStep("GF-05b 单帧 GIF 的帧号保持不变", function() {}, function() {
            Regress.check(suite.img !== null && suite.img.frameCount === 1,
                          "GF-05b 单帧 GIF 的 frameCount 为 1", "1",
                          suite.img === null ? "null" : String(suite.img.frameCount))
            Regress.check(suite.img !== null && suite.img.status === Image.Ready,
                          "GF-05b 单帧 GIF 加载完成", "Ready",
                          suite.img === null ? "null" : String(suite.img.status))
            Regress.check(suite.img !== null && suite.img.currentFrame === 0
                          && suite.frameA === 0,
                          "GF-05b 单帧 GIF 不会推进帧号", "0 / 0",
                          "A=" + suite.frameA + " B="
                          + (suite.img === null ? "-" : suite.img.currentFrame))
        }, 320)

        ctx.addStep("GF-06 零帧 GIF", function() {
            Reader.openLocal(suite.dirZero)
            Reader.mode = 0
        }, function() {
            var warn = Regress.takeWarnings()
            var img = ctx.findByName(suite.item, "readerImage")
            suite.img = img
            Regress.check(Reader.pages.length === 1 && Reader.error === "",
                          "GF-06 零帧文件仍被当作图片列出（不静默丢页）", "pages=1",
                          "pages=" + Reader.pages.length)
            Regress.check(img !== null
                          && (img.frameCount <= 0 || img.status === Image.Error),
                          "GF-06 零帧 GIF 不产生可用帧",
                          "frameCount<=0 或 status=Error",
                          img === null ? "null"
                                       : ("frameCount=" + img.frameCount
                                          + " status=" + img.status))
            Regress.check(suite.item.current === 0 && warn === "",
                          "GF-06 阅读器不崩、无 QML 错误", "current=0 无错误",
                          "current=" + suite.item.current + " warn='" + warn + "'")
        }, 400)

        ctx.addStep("GF-07 截断的 GIF", function() {
            Reader.openLocal(suite.dirTrunc)
            Reader.mode = 0
        }, function() {
            var warn = Regress.takeWarnings()
            var img = ctx.findByName(suite.item, "readerImage")
            suite.img = img
            Regress.check(img !== null
                          && (img.frameCount <= 0 || img.status === Image.Error),
                          "GF-07 截断的 GIF 不产生可播放的帧",
                          "frameCount<=0 或 status=Error",
                          img === null ? "null"
                                       : ("frameCount=" + img.frameCount
                                          + " status=" + img.status))
            Regress.check(suite.item.current === 0
                          && suite.unexpectedWarnings(warn).length === 0,
                          "GF-07 截断文件不引入其它 QML 错误", "current=0 无其它错误",
                          "current=" + suite.item.current + " warn='" + warn + "'")
        }, 400)

        ctx.addStep("GF-08 零字节文件", function() {
            Reader.openLocal(suite.dirEmpty)
            Reader.mode = 0
        }, function() {
            var warn = Regress.takeWarnings()
            var img = ctx.findByName(suite.item, "readerImage")
            suite.img = img
            Regress.check(img !== null && img.status === Image.Error,
                          "GF-08 零字节文件判定为加载失败", "Error",
                          img === null ? "null" : String(img.status))
            Regress.check(suite.hasImageFailureWarning(warn),
                          "GF-08 读取失败告警被如实报告（语义匹配图像读取错误）",
                          "包含图像读取/解码失败告警", warn)
            Regress.check(suite.item.current === 0
                          && suite.unexpectedWarnings(warn).length === 0,
                          "GF-08 零字节不引入其它 QML 错误", "current=0 无其它错误",
                          "current=" + suite.item.current + " 其它='"
                          + suite.unexpectedWarnings(warn).join(" | ") + "'")
        }, 400)

        ctx.addStep("GF-09 非图片文本内容", function() {
            Reader.openLocal(suite.dirText)
            Reader.mode = 0
        }, function() {
            var warn = Regress.takeWarnings()
            var img = ctx.findByName(suite.item, "readerImage")
            suite.img = img
            Regress.check(img !== null && img.status === Image.Error,
                          "GF-09 文本内容判定为加载失败（不按后缀信任）", "Error",
                          img === null ? "null" : String(img.status))
            Regress.check(suite.hasImageFailureWarning(warn),
                          "GF-09 读取失败告警被如实报告（语义匹配图像读取错误）",
                          "包含图像读取/解码失败告警", warn)
            Regress.check(suite.item.current === 0
                          && suite.unexpectedWarnings(warn).length === 0,
                          "GF-09 非图片内容不引入其它 QML 错误",
                          "current=0 无其它错误",
                          "current=" + suite.item.current + " 其它='"
                          + suite.unexpectedWarnings(warn).join(" | ") + "'")
        }, 400)

        ctx.addStep("GF-10 30 帧大动图", function() {
            Reader.openLocal(suite.dirBig)
            Reader.mode = 0
        }, function() {
            var warn = Regress.takeWarnings()
            var img = ctx.findByName(suite.item, "readerImage")
            suite.img = img
            Regress.check(img !== null && img.frameCount === 30
                          && img.status === Image.Ready,
                          "GF-10 30 帧 64×64 动图完整加载", "frameCount=30 Ready",
                          img === null ? "null"
                                       : ("frameCount=" + img.frameCount
                                          + " status=" + img.status))
            Regress.check(warn === "", "GF-10 大动图无 QML 错误", "无", warn)
        }, 700)

        ctx.addStep("GF-11 中文 + 空格路径", function() {
            Reader.openLocal(suite.dirUnicode)
            Reader.mode = 0
        }, function() {
            var warn = Regress.takeWarnings()
            var img = ctx.findByName(suite.item, "readerImage")
            suite.img = img
            Regress.check(img !== null && img.frameCount === 3
                          && img.status === Image.Ready,
                          "GF-11 中文与空格路径下的动图正常加载",
                          "frameCount=3 Ready",
                          img === null ? "null"
                                       : ("frameCount=" + img.frameCount
                                          + " status=" + img.status))
            Regress.check(warn === "", "GF-11 特殊路径无 QML 错误", "无", warn)
        }, 500)

        ctx.addStep("GF-12 越界索引返回空路径", function() {
            suite.sources = [
                suite.item.sourceAt(Reader.pages, Reader.srPaths, -1),
                suite.item.sourceAt(Reader.pages, Reader.srPaths, 999),
                suite.item.sourceAt(Reader.pages, Reader.srPaths, 0),
                suite.item.unitSource(99, 0)
            ]
        }, function() {
            Regress.check(suite.sources[0] === "" && suite.sources[1] === ""
                          && suite.sources[3] === "",
                          "GF-12 负数 / 越界索引返回空路径", "'' / '' / ''",
                          "'" + suite.sources[0] + "' / '" + suite.sources[1]
                          + "' / '" + suite.sources[3] + "'")
            Regress.check(suite.sources[2] === Reader.pages[0],
                          "GF-12 合法索引返回原图路径", Reader.pages[0],
                          String(suite.sources[2]))
        }, 80)

        ctx.addStep("GF-04 多页动图：首页委托存在", function() {
            Reader.openLocal(suite.dirMulti)
            Reader.mode = 1
            suite.item.current = 0
        }, function() {
            suite.sources = suite.collectPagerSources()
            Regress.check(Reader.pages.length === 3,
                          "GF-04 三页动图目录", "3", String(Reader.pages.length))
            Regress.check(suite.sources.indexOf(suite.srcOf(0)) >= 0,
                          "GF-04 翻页容器里首页动图已实例化", suite.srcOf(0),
                          suite.sources.join(" | "))
        }, 400)

        ctx.addStep("GF-04b 切页后旧动图被回收", function() {
            suite.item.jumpTo(2)
        }, function() {
            var warn = Regress.takeWarnings()
            suite.sources = suite.collectPagerSources()
            Regress.check(suite.item.current === 2,
                          "GF-04b 已跳到第 3 页", "2", String(suite.item.current))
            Regress.check(suite.sources.indexOf(suite.srcOf(0)) === -1,
                          "GF-04b 首页动图已回收（不再后台解码）",
                          "不含 " + suite.srcOf(0), suite.sources.join(" | "))
            Regress.check(suite.sources.indexOf(suite.srcOf(2)) >= 0,
                          "GF-04b 当前页动图存在", suite.srcOf(2),
                          suite.sources.join(" | "))
            Regress.check(warn === "", "GF-04b 切页无 QML 错误", "无", warn)
        }, 400)

        ctx.addStep("GF-13 路径不存在（探针）", function() {
            pathProbe.source = suite.path(suite.dirOk, "不存在.gif")
        }, function() {
            var warn = Regress.takeWarnings()
            var img = ctx.findByName(pathProbe, "readerImage", 0)
            Regress.check(img !== null && img.status === Image.Error,
                          "GF-13 不存在的路径判定为加载失败", "Error",
                          img === null ? "null" : String(img.status))
            Regress.check(suite.hasImageFailureWarning(warn)
                          && suite.unexpectedWarnings(warn).length === 0,
                          "GF-13 只产生读取失败告警，没有其它 QML 错误",
                          "仅图像读取失败告警", warn)
            pathProbe.source = ""
        }, 300)

        ctx.addStep("GF-13b 空路径不显示破图", function() {}, function() {
            var img = ctx.findByName(pathProbe, "readerImage", 0)
            Regress.check(img !== null && img.visible === false,
                          "GF-13b 空路径时动图组件不显示（占位文案顶上）",
                          "visible=false",
                          img === null ? "null" : String(img.visible))
        }, 120)

        ctx.addStep("GF-14 收尾：离开阅读器并恢复偏好", function() {
            Reader.close()
            Nav.go("home", {})
            Reader.mode = ctx.saved.readerMode
            Reader.zoom = ctx.saved.readerZoom
            Reader.autoSr = ctx.saved.readerAutoSr
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Nav.currentPage === "home",
                          "GF-14 已离开阅读器回到 home", "home", Nav.currentPage)
            Regress.check(Reader.zoom === ctx.saved.readerZoom,
                          "GF-14 阅读偏好已恢复原值",
                          String(ctx.saved.readerZoom), String(Reader.zoom))
            Regress.check(warn === "", "GF-14 套件全程无 QML 错误", "无", warn)
        }, 200)
    }
}
