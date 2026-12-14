// P2 #19 / #21 代理类型、自定义域名、节点筛选与优选 的回归套件。
//
// 测试目标：
//   1. 代理类型校验：HTTP / Socks5 缺主机或端口必须拒绝，非法 mode 必须拒绝；
//   2. 应用后 Proxy 的属性与 ui.ini 落盘一致；
//   3. 自定义域名：格式非法拒绝，合法时接口/图床域名被覆盖；
//   4. 节点地区 / ASN 筛选只影响显示，优选保留写回结果。
//
// 注意：改代理会走 AppContext::ApplyProxySettings()（重设接口域名），所以每个
// 改动的步骤之后都要重新 Regress.blockNetwork()，否则门禁会真的联网。
//
// 运行：jmcomic_qml.exe --regress-suite proxy-type
import QtQuick
import JmUi

Item {
    id: suite

    property var ctx: null
    property int toastCount: 0

    function build(ctx) {
        suite.ctx = ctx
        suite.toastCount = 0

        ctx.addStep("PXT-01 代理入参校验", function() {
            Regress.blockNetwork()
            Proxy.refresh()
        }, function() {
            var bad1 = Proxy.applyProxy(1, "", 0, "", "")
            var bad2 = Proxy.applyProxy(2, "127.0.0.1", 0, "", "")
            var bad3 = Proxy.applyProxy(9, "h", 1, "", "")
            Regress.check(bad1 === false, "PXT-01 HTTP 缺主机端口被拒绝", "false",
                          String(bad1))
            Regress.check(bad2 === false, "PXT-01 Socks5 缺端口被拒绝", "false",
                          String(bad2))
            Regress.check(bad3 === false, "PXT-01 非法代理类型被拒绝", "false",
                          String(bad3))
            Regress.check(Proxy.proxyMode === 0, "PXT-01 校验失败不改变当前代理类型",
                          "mode=0", "mode=" + Proxy.proxyMode)
            Regress.check(Proxy.dohEnabled === true,
                          "PXT-01 DoH 默认开启", "true", String(Proxy.dohEnabled))
            var l5 = ""
            var l6 = ""
            for (var li = 0; li < Proxy.lines.length; ++li) {
                if (Proxy.lines[li].index === 5)
                    l5 = Proxy.lines[li].name
                else if (Proxy.lines[li].index === 6)
                    l6 = Proxy.lines[li].name
            }
            Regress.check(l5 === "IP分流" && l6 === "US反代分流",
                          "PXT-01 线路 5/6 使用真实名称",
                          "IP分流 / US反代分流", l5 + " / " + l6)
        }, 120)

        ctx.addStep("PXT-02 应用 HTTP 代理并落盘", function() {
            var ok = Proxy.applyProxy(1, "127.0.0.1", 1080, "u", "p")
            suite.toastCount = 0
            Regress.blockNetwork()
        }, function() {
            Regress.check(Proxy.proxyMode === 1 && Proxy.proxyHost === "127.0.0.1"
                          && Proxy.proxyPort === 1080 && Proxy.proxyUser === "u"
                          && Proxy.proxyPass === "p",
                          "PXT-02 代理属性写回",
                          "mode=1 host=127.0.0.1 port=1080",
                          "mode=" + Proxy.proxyMode + " host=" + Proxy.proxyHost
                          + " port=" + Proxy.proxyPort)
            Regress.check(Proxy.proxySummary.indexOf("127.0.0.1") >= 0,
                          "PXT-02 摘要包含代理主机", "包含 127.0.0.1",
                          Proxy.proxySummary)
            Regress.check(Regress.iniValue("proxy/proxyHost") === "127.0.0.1"
                          && Regress.iniValue("proxy/proxyPort") === "1080"
                          && Regress.iniValue("proxy/mode") === "1",
                          "PXT-02 落盘到 ui.ini 的 proxy/ 分组",
                          "host=127.0.0.1 port=1080 mode=1",
                          "host=" + Regress.iniValue("proxy/proxyHost")
                          + " port=" + Regress.iniValue("proxy/proxyPort")
                          + " mode=" + Regress.iniValue("proxy/mode"))
        }, 200)

        ctx.addStep("PXT-03 恢复直连", function() {
            Proxy.applyProxy(0, "", 0, "", "")
            Regress.blockNetwork()
        }, function() {
            Regress.check(Proxy.proxyMode === 0 && Proxy.proxySummary === "直连",
                          "PXT-03 恢复直连", "mode=0 摘要=直连",
                          "mode=" + Proxy.proxyMode + " 摘要=" + Proxy.proxySummary)
        }, 160)

        ctx.addStep("PXT-04 自定义域名校验与生效", function() {
            var bad = Proxy.applyCustomDomains("bad domain/x", "")
            var ok = Proxy.applyCustomDomains("jm.example.com", "img.example.com")
            suite.badDomain = bad
            suite.okDomain = ok
            Regress.blockNetwork()
        }, function() {
            Regress.check(suite.badDomain === false, "PXT-04 非法域名被拒绝", "false",
                          String(suite.badDomain))
            Regress.check(suite.okDomain === true && Proxy.customApiDomain === "jm.example.com"
                          && Proxy.customImgDomain === "img.example.com",
                          "PXT-04 合法域名写回",
                          "api=jm.example.com img=img.example.com",
                          "api=" + Proxy.customApiDomain + " img=" + Proxy.customImgDomain)
            Regress.check(App.proxyName === "自定义域名",
                          "PXT-04 侧栏显示自定义域名", "自定义域名", App.proxyName)
        }, 200)

        ctx.addStep("PXT-05 恢复线路域名", function() {
            Proxy.applyCustomDomains("", "")
            Regress.blockNetwork()
        }, function() {
            Regress.check(Proxy.customApiDomain === "" && Proxy.customImgDomain === "",
                          "PXT-05 自定义域名已清空", "空串",
                          "api=" + Proxy.customApiDomain + " img=" + Proxy.customImgDomain)
            Regress.check(App.proxyName !== "自定义域名",
                          "PXT-05 侧栏恢复线路名", "非自定义域名", App.proxyName)
        }, 160)

        ctx.addStep("PXT-06 筛选与优选（无节点时如实返回 0）", function() {
            Proxy.setRegionFilter("")
            Proxy.setAsnFilter("")
            suite.kept = Proxy.keepBest(3)
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(suite.kept === 0,
                          "PXT-06 没有测速结果时优选返回 0（不假装成功）", "0",
                          String(suite.kept))
            // Android 全新配置没有 proxy/results：节点区也必须展示内置 +
            // 自定义 + 优选全量，而不是空列表（本轮修复的回归点）。
            Regress.check(Proxy.nodes.length > 0 && Proxy.nodeTotal > 0,
                          "PXT-06 未测速时也展示内置节点", "nodes>0",
                          "nodes=" + Proxy.nodes.length + " total=" + Proxy.nodeTotal)
            Regress.check(warn === "", "PXT-06 无 QML 错误", "无", warn)
        }, 160)

        ctx.addStep("PXT-07 收尾", function() {
            Proxy.applyProxy(0, "", 0, "", "")
            Proxy.applyCustomDomains("", "")
            Regress.blockNetwork()
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Regress.apiDomain() === ctx.deadHost,
                          "PXT-07 收尾后网络仍然阻断", ctx.deadHost,
                          Regress.apiDomain())
            Regress.check(warn === "", "PXT-07 套件全程无 QML 错误", "无", warn)
        }, 200)
    }

    property bool badDomain: false
    property bool okDomain: false
    property int kept: -1
}
