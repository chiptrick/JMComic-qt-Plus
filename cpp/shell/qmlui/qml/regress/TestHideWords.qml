// P2 #20 屏蔽词 的回归套件。
//
// 测试目标：
//   1. 保存屏蔽词后 Settings.hideWordsText 与 ui.ini 一致（去重、去空）；
//   2. 三个粒度开关各自落库；
//   3. 详情页命中屏蔽词时 Detail.hidden 为真，点「仍然查看」后 revealed 为真；
//   4. 清空后详情页不再被屏蔽。
//
// 运行：jmcomic_qml.exe --regress-suite hide-words
import QtQuick
import JmUi

Item {
    id: suite

    property var ctx: null

    function build(ctx) {
        suite.ctx = ctx

        ctx.addStep("HWQ-01 保存屏蔽词（去重去空）", function() {
            Regress.blockNetwork()
            Settings.saveHideWords("屏蔽测试\n屏蔽测试\n  \n另一个词")
        }, function() {
            var text = Settings.hideWordsText
            Regress.check(text.indexOf("屏蔽测试") >= 0 && text.indexOf("另一个词") >= 0,
                          "HWQ-01 屏蔽词写回", "包含两个词", text)
            Regress.check(text.split("\n").length === 2,
                          "HWQ-01 去重去空后剩 2 个词", "2",
                          String(text.split("\n").length))
        }, 160)

        ctx.addStep("HWQ-02 落库与三粒度开关", function() {
            // 单个词时 ini 值能直接 toString 读回（多元素列表 QSettings 读出来是空串）
            Settings.saveHideWords("屏蔽测试")
            Settings.hideCategory = true
            Settings.hideTag = false
            Settings.hideTitle = true
        }, function() {
            Regress.check(Regress.iniValue("ui/hideWords") === "屏蔽测试",
                          "HWQ-02 屏蔽词落盘到 ui.ini", "屏蔽测试",
                          Regress.iniValue("ui/hideWords"))
            Regress.check(Settings.hideCategory === true && Settings.hideTag === false
                          && Settings.hideTitle === true,
                          "HWQ-02 开关写回", "category=true tag=false title=true",
                          "category=" + Settings.hideCategory + " tag=" + Settings.hideTag
                          + " title=" + Settings.hideTitle)
            Regress.check(Regress.iniValue("ui/hideTitle") === "true"
                          && Regress.iniValue("ui/hideTag") === "false",
                          "HWQ-02 开关落盘", "hideTitle=true hideTag=false",
                          "hideTitle=" + Regress.iniValue("ui/hideTitle")
                          + " hideTag=" + Regress.iniValue("ui/hideTag"))
        }, 160)

        ctx.addStep("HWQ-03 详情页命中屏蔽词", function() {
            Regress.blockNetwork()
            Detail.open("hw-album")
            Detail.simulateAlbumReadyForTest("hw-album", "屏蔽测试作品")
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Detail.hidden === true && Detail.revealed === false,
                          "HWQ-03 命中标题屏蔽词时 hidden=true", "hidden=true revealed=false",
                          "hidden=" + Detail.hidden + " revealed=" + Detail.revealed)
            Regress.check(warn === "", "HWQ-03 无 QML 错误", "无", warn)
        }, 220)

        ctx.addStep("HWQ-04 点「仍然查看」", function() {
            Detail.reveal()
        }, function() {
            Regress.check(Detail.hidden === true && Detail.revealed === true,
                          "HWQ-04 reveal 后仍然标记为命中但已放行",
                          "hidden=true revealed=true",
                          "hidden=" + Detail.hidden + " revealed=" + Detail.revealed)
        }, 140)

        ctx.addStep("HWQ-05 清空后不再屏蔽", function() {
            Settings.resetHideWords()
            Detail.open("hw-album-2")
            Detail.simulateAlbumReadyForTest("hw-album-2", "屏蔽测试作品")
        }, function() {
            Regress.check(Settings.hideWordsText === "" && Detail.hidden === false,
                          "HWQ-05 清空后详情不再被屏蔽", "词表空 hidden=false",
                          "词表=" + Settings.hideWordsText + " hidden=" + Detail.hidden)
        }, 200)

        ctx.addStep("HWQ-06 收尾", function() {
            Settings.hideCategory = true
            Settings.hideTag = false
            Settings.hideTitle = false
            Detail.open("hw-done")
            Nav.go("home", {})
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Settings.hideWordsText === "" && Settings.hideTitle === false,
                          "HWQ-06 收尾恢复默认粒度", "词表空 title=false",
                          "词表=" + Settings.hideWordsText + " title=" + Settings.hideTitle)
            Regress.check(warn === "", "HWQ-06 套件全程无 QML 错误", "无", warn)
        }, 220)
    }
}
