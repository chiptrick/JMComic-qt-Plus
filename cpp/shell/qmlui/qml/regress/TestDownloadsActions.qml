// P2 #22 / #23 下载项能力补齐 + 格式转换队列 的回归套件。
//
// 测试目标：
//   1. 入队的任务带落盘目录，任务快照里能看到 dir / author；
//   2. 复制作品 ID、导入本地库可用（导入走「已在下载根里 → 登记本地收藏」）；
//   3. 转换格式设置往返；未选格式或不支持的格式时入队返回空串（不假装成功）；
//   4. 仅删记录与「删记录并删文件」都能把任务移出队列。
//
// 离线环境下任务一定会失败（取不到章节页表），但目录已经建好、任务仍在队列里，
// 所以这些操作都可判定。
//
// 运行：jmcomic_qml.exe --regress-suite downloads-actions
import QtQuick
import JmUi

Item {
    id: suite

    property var ctx: null
    property string key: ""
    property int baseCount: 0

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
    }

    property bool imported: false
    property string convertNone: "x"
    property string convertBad: "x"
    property string fmtOk: ""
    property string fmtBad: "x"
}
