// 登录请求构造的回归套件（/login 不带旧会话 + 失败不清会话 + 防连点）。
//
// 测试目标：
//   1. 登录请求必须**不带**已有的会话 Cookie：带着一个已失效的 AVS 去登录，边缘节点
//      会直接回 HTTP 401（Python 的 LoginReq2 在发 /login 前同样显式 pop 掉
//      authorization）。回归缺陷：登录账号报 "http 401"。
//   2. 登录失败不得清掉现有会话（失败只是这一次没登上，不是把用户踢下线）。
//   3. 登录进行中重复提交只发一次请求（AppVm 的 busy 防连点）。
//
// 夹具：全程离线（域名指向本机死端口），登录必然失败——失败路径本身就是被测对象；
// 请求侧的行为通过 Regress.takeApiLogs() 抓到的接口日志行断言（每行带 cookie=yes/no）。
// 登录是插队入队（EnqueueFront），只要在途的那条请求结束就会发出，所以等 20s 足够；
// 「普通接口仍然带会话」这条判定是纯函数，由宿主测试 test_login_request 覆盖
// （JmApi::ShouldSendSession），不在这里靠队列时序去碰。
//
// 覆盖场景：
//   正常   LG-01 建立旧会话并确认接口侧真的持有 AVS
//   正常   LG-02 带旧会话登录：请求行 cookie=no，失败后会话仍在
//   极端   LG-02 登录进行中重复提交只发一次请求（防连点）
//   极端   LG-03 收尾后无残留会话、无 QML 错误
//
// 前置条件：
//   * 以门禁方式启动（配置/数据目录已隔离、网络已阻断）：
//       cpp\shell\qmlui\build\jmcomic_qml.exe --regress
//       cpp\shell\qmlui\build\jmcomic_qml.exe --regress-suite login-request
//
// 运行命令：
//   单独跑：jmcomic_qml.exe --regress-suite login-request
//   整轮跑：jmcomic_qml.exe --regress
import QtQuick
import JmUi

Item {
    id: suite

    property var ctx: null
    property string logs: ""

    // 接口日志行形如 "api POST https://127.0.0.1:1/login cookie=no"，
    // 所以按「路径 + 方法」两个子串一起匹配。
    function linesOf(logs, path, method) {
        var out = []
        var all = logs.split(" | ")
        for (var i = 0; i < all.length; ++i) {
            if (all[i].indexOf(path) >= 0 && all[i].indexOf(method) >= 0)
                out.push(all[i])
        }
        return out
    }

    function build(ctx) {
        suite.ctx = ctx

        ctx.addStep("LG-01 建立旧会话", function() {
            Regress.blockNetwork()
            Regress.takeApiLogs()
            Regress.fakeSession("stale-avs", "旧用户")
        }, function() {
            Regress.check(Regress.apiAvs() === "stale-avs"
                          && Regress.apiLoggedIn() === true,
                          "LG-01 接口侧持有旧会话", "avs=stale-avs loggedIn=true",
                          "avs=" + Regress.apiAvs() + " loggedIn="
                          + Regress.apiLoggedIn())
        }, 1500)

        ctx.addStep("LG-02 带旧会话登录（重复提交两次）", function() {
            Regress.takeApiLogs()
            App.login("regress-user", "regress-pass")
            // 登录还在进行中：第二次提交必须被 busy 挡掉，不能再发一条请求。
            App.login("regress-user", "regress-pass")
        }, function() {
            var warn = Regress.takeWarnings()
            suite.logs = Regress.takeApiLogs()
            var lines = suite.linesOf(suite.logs, "/login", "POST")
            Regress.check(lines.length === 1 && lines[0].indexOf("cookie=no") >= 0,
                          "LG-02 登录请求不带旧会话 Cookie，且重复提交只发一次",
                          "恰好 1 条 POST /login 且 cookie=no",
                          lines.join(" | ") + " || 全部日志: " + suite.logs)
            Regress.check(lines.length === 1 && lines[0].indexOf("token=login") >= 0,
                          "LG-02 登录请求用登录专用 token 密钥（不是普通接口那把）",
                          "token=login",
                          lines.join(" | ") + " || 全部日志: " + suite.logs)
            Regress.check(Regress.apiAvs() === "stale-avs",
                          "LG-02 登录失败后旧会话仍然保留", "stale-avs",
                          Regress.apiAvs())
            Regress.check(warn === "", "LG-02 登录失败路径无 QML 错误", "无", warn)
        }, 20000)

        ctx.addStep("LG-03 收尾：清理会话", function() {
            App.logout()
            Regress.takeApiLogs()
        }, function() {
            var warn = Regress.takeWarnings()
            Regress.check(Regress.apiAvs() === "" && Regress.apiLoggedIn() === false,
                          "LG-03 收尾后无残留会话", "avs='' loggedIn=false",
                          "avs=" + Regress.apiAvs() + " loggedIn="
                          + Regress.apiLoggedIn())
            Regress.check(warn === "", "LG-03 套件全程无 QML 错误", "无", warn)
        }, 300)
    }
}
