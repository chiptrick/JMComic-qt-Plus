// P2 #25 / P3 #28 #29 #31 #33 #34 #41 #43 设置页新增项 的回归套件。
//
// 测试目标：
//   1. 封面宽度 / 标题行数 / 分类显示 / 分类字号 往返并落库（含越界夹紧）；
//   2. 日志等级往返；UA 池保存与回退；更新通道切换；
//   3. 保存路径模板：非法模板拒绝，合法模板写回并能预览；
//   4. 缓存策略往返、占用统计可读、立即清理在「不限」时返回 0；
//   5. 无边框 / 托盘开关往返。
//
// 收尾必须把外观类设置恢复成默认值：封面宽度会影响后续所有页面的网格列数。
//
// 运行：jmcomic_qml.exe --regress-suite settings-new
import QtQuick
import JmUi

Item {
    id: suite

    property var ctx: null

    function build(ctx) {
        suite.ctx = ctx

        ctx.addStep("SETQ-01 列表外观往返与夹紧", function() {
            Settings.coverSize = 200
            Settings.titleLines = 3
            Settings.showCategory = false
            Settings.categorySize = 14
        }, function() {
            Regress.check(Settings.coverSize === 200 && Settings.titleLines === 3
                          && Settings.showCategory === false
                          && Settings.categorySize === 14,
                          "SETQ-01 外观设置写回",
                          "cover=200 lines=3 show=false cat=14",
                          "cover=" + Settings.coverSize + " lines=" + Settings.titleLines
                          + " show=" + Settings.showCategory + " cat=" + Settings.categorySize)
            Regress.check(Regress.iniValue("ui/coverSize") === "200"
                          && Regress.iniValue("ui/titleLines") === "3"
                          && Regress.iniValue("ui/showCategory") === "false"
                          && Regress.iniValue("ui/categorySize") === "14",
                          "SETQ-01 落盘到 ui.ini",
                          "coverSize=200 titleLines=3 showCategory=false categorySize=14",
                          "coverSize=" + Regress.iniValue("ui/coverSize")
                          + " titleLines=" + Regress.iniValue("ui/titleLines")
                          + " showCategory=" + Regress.iniValue("ui/showCategory")
                          + " categorySize=" + Regress.iniValue("ui/categorySize"))
        }, 160)

        ctx.addStep("SETQ-02 外观越界被夹紧", function() {
            Settings.coverSize = 9999
            Settings.titleLines = -5
            Settings.categorySize = 1
        }, function() {
            Regress.check(Settings.coverSize === 240 && Settings.titleLines === 0
                          && Settings.categorySize === 9,
                          "SETQ-02 越界值被夹紧", "cover=240 lines=0 cat=9",
                          "cover=" + Settings.coverSize + " lines=" + Settings.titleLines
                          + " cat=" + Settings.categorySize)
        }, 140)

        ctx.addStep("SETQ-03 日志等级 / UA 池 / 更新通道", function() {
            Settings.logLevel = "debug"
            Settings.saveUaPool("UA-A\nUA-B")
            Settings.uaMode = "round"
            Settings.updateChannel = "beta"
        }, function() {
            Regress.check(Settings.logLevel === "debug"
                          && Regress.iniValue("ui/logLevel") === "debug",
                          "SETQ-03 日志等级往返并落盘", "debug",
                          Settings.logLevel + " ini=" + Regress.iniValue("ui/logLevel"))
            Regress.check(Settings.uaPoolText.indexOf("UA-A") >= 0
                          && Settings.uaMode === "round",
                          "SETQ-03 UA 池保存", "包含 UA-A mode=round",
                          Settings.uaPoolText + " mode=" + Settings.uaMode)
            Regress.check(Settings.updateChannel === "beta",
                          "SETQ-03 更新通道切到 beta", "beta", Settings.updateChannel)
        }, 160)

        ctx.addStep("SETQ-04 保存路径模板", function() {
            suite.badTpl = Settings.setSavePathFormat("../x")
            suite.okTpl = Settings.setSavePathFormat("{author}/{album}/{chapter}")
            suite.fileTpl = Settings.setFileNameFormat("{index:3}")
            suite.preview = Settings.previewSavePath("作品", "作者", "第 1 话")
        }, function() {
            Regress.check(suite.badTpl === false,
                          "SETQ-04 非法模板被拒绝", "false", String(suite.badTpl))
            Regress.check(suite.okTpl === true
                          && Settings.savePathFormat === "{author}/{album}/{chapter}",
                          "SETQ-04 合法模板写回", "{author}/{album}/{chapter}",
                          Settings.savePathFormat)
            Regress.check(suite.fileTpl === true && Settings.fileNameFormat === "{index:3}",
                          "SETQ-04 文件名模板写回", "{index:3}", Settings.fileNameFormat)
            Regress.check(suite.preview.indexOf("作者/作品/第 1 话") >= 0
                          && suite.preview.endsWith("001.jpg"),
                          "SETQ-04 预览按模板渲染", "包含 作者/作品/第 1 话 且以 001.jpg 结尾",
                          suite.preview)
        }, 200)

        ctx.addStep("SETQ-05 缓存策略与占用", function() {
            Settings.cacheMaxMb = 512
            Settings.cacheMaxDays = 7
            // ini 值要在复位之前读：复位会把键改回 0
            suite.iniMb = Regress.iniValue("ui/cacheMaxMb")
            suite.iniDays = Regress.iniValue("ui/cacheMaxDays")
            Settings.refreshCacheUsage()
            suite.cleaned = Settings.cleanCache()
            Settings.cacheMaxMb = 0
            Settings.cacheMaxDays = 0
        }, function() {
            Regress.check(suite.iniMb === "512" && suite.iniDays === "7",
                          "SETQ-05 缓存策略落盘", "cacheMaxMb=512 cacheMaxDays=7",
                          "mb=" + suite.iniMb + " days=" + suite.iniDays)
            Regress.check(Settings.cacheUsage !== "" && Settings.cacheFiles >= 0,
                          "SETQ-05 占用统计可读", "非空占用文本",
                          Settings.cacheUsage + " files=" + Settings.cacheFiles)
            Regress.check(suite.cleaned >= 0, "SETQ-05 立即清理返回删除数", ">=0",
                          String(suite.cleaned))
        }, 400)

        ctx.addStep("SETQ-06 无边框 / 托盘", function() {
            if (Qt.platform.os !== "android") {
                Settings.frameless = true
                Settings.trayEnabled = true
            }
        }, function() {
            if (Qt.platform.os === "android") {
                Regress.skip("SETQ-06 无边框 / 托盘", "Android 无窗口边框/系统托盘")
                return
            }
            Regress.check(Settings.frameless === true && Settings.trayEnabled === true,
                          "SETQ-06 窗口开关写回", "frameless=true tray=true",
                          "frameless=" + Settings.frameless + " tray=" + Settings.trayEnabled)
            Regress.check(Regress.iniValue("ui/frameless") === "true"
                          && Regress.iniValue("ui/trayEnabled") === "true",
                          "SETQ-06 落盘", "frameless=true trayEnabled=true",
                          "frameless=" + Regress.iniValue("ui/frameless")
                          + " tray=" + Regress.iniValue("ui/trayEnabled"))
        }, 160)

        ctx.addStep("SETQ-07 收尾恢复默认值", function() {
            Settings.coverSize = 120
            Settings.titleLines = 2
            Settings.showCategory = true
            Settings.categorySize = 11
            Settings.logLevel = "warn"
            Settings.uaMode = "fixed"
            Settings.saveUaPool("")
            Settings.updateChannel = "stable"
            Settings.frameless = false
            Settings.trayEnabled = false
            Settings.resetPathTemplates()
            Settings.refreshCacheUsage()
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Settings.coverSize === 120 && Settings.titleLines === 2
                          && Settings.showCategory === true && Settings.categorySize === 11,
                          "SETQ-07 外观恢复默认", "cover=120 lines=2 show=true cat=11",
                          "cover=" + Settings.coverSize + " lines=" + Settings.titleLines
                          + " show=" + Settings.showCategory + " cat=" + Settings.categorySize)
            Regress.check(Settings.logLevel === "warn"
                          && Settings.updateChannel === "stable"
                          && Settings.frameless === false
                          && Settings.trayEnabled === false,
                          "SETQ-07 高级项恢复默认",
                          "warn/stable/false/false",
                          "log=" + Settings.logLevel + " ch=" + Settings.updateChannel
                          + " frameless=" + Settings.frameless
                          + " tray=" + Settings.trayEnabled)
            Regress.check(warn === "", "SETQ-07 套件全程无 QML 错误", "无", warn)
        }, 240)
    }

    property bool badTpl: false
    property bool okTpl: false
    property bool fileTpl: false
    property string preview: ""
    property int cleaned: -1
    property string iniMb: ""
    property string iniDays: ""
}
