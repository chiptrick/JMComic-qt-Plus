// API 对齐（P0/P1/P2）引入的两个新界面弹层：详情页「收藏到」与书架「重命名收藏夹」，
// 以及会话落盘/恢复的真实链路（401 → MarkExpired 保留 AVS、成功探测恢复清标记）。
//
// 会话用例不再直写 UserState / 直发 FavoriteFolderListReady：持久化走真实
// SessionStore::Save → MarkExpired → Load，响应走 JmApi 的真实 Unwrap（HTTP 401 /
// 坏 envelope / 加密成功信封）→ 解析 → FavoriteFolderListReady，由 AppVm / LibraryVm
// 的真实 Wire 处理；断言同时覆盖内存属性与 session.ini 落盘。
// 接口语义由 host_test_api_parity（C++）覆盖。
//
// 运行：jmcomic_qml.exe --regress-suite api-parity-ui
import QtQuick
import JmUi

Item {
    id: suite

    property var ctx: null

    // 固定 ts 下的真实 /favorite 加密成功信封（AES-256-ECB，key=md5(ts+kDataSecret)）：
    // 明文 {"list":[{id:"1001",...}],"total":1,"folder_list":[{"FID":"fid-1","name":"默认收藏夹"}]}
    readonly property string fixtureTs: "regress-ts-1"
    readonly property string okEnvelope: '{"code":200,"data":"mtNh/2G0q0bOrPjhRezgpUemzUZ55GgC3jIv7y0vA9UxEy7O2E+vn/BMugYPw8jMO1K5Yuu88BKrlHTtZDqKBMGh1m10yn9muU3bJXoJDWM/kOaaHMDtrfP/y8u+fZMJqDas//uROEDpNFh4RvVWojyvPFtajVxNM9mZk4lBFgjTLPT1xjxUtEajXR9Oqn8rO6tMiEKrFQhnBJOp/HuD5+KMvo7Md4QneGK/4I/ywJIfE1qwkEHVtyb2qDQP9JH5rlJuDPv8KZcSXKsifd34SA=="}'

    function build(ctx) {
        suite.ctx = ctx

        ctx.addStep("APU-01 详情页「收藏到」弹层", function() {
            Regress.blockNetwork()
            Regress.fakeSession("avs-apu", "对齐用户")
            Detail.open("apu-album")
            Detail.simulateAlbumChaptersForTest("apu-album", "API 对齐作品", 2)
            Nav.go("detail", { id: "apu-album" })
        }, function() {
            var item = ctx.host.currentPageItem()
            var okPage = item !== null && item.pageId === "detail"
            var opened = okPage && item.openFavoriteSheetForTest
                       ? item.openFavoriteSheetForTest("apu-album") : false
            Regress.check(okPage, "APU-01 进入详情页", "page=detail",
                          item === null ? "页面为空" : item.pageId)
            Regress.check(opened === true, "APU-01 收藏夹选择弹层打开", "true",
                          String(opened))
            Regress.check(Detail.liked === false,
                          "APU-01 liked 默认 false", "false", String(Detail.liked))
            var warn = Regress.takeWarnings()
            Regress.check(warn === "", "APU-01 无 QML 错误", "无", warn)
            if (okPage && item.closeFavoriteSheetForTest)
                item.closeFavoriteSheetForTest()
        }, 450)

        ctx.addStep("APU-02 收藏夹重命名弹层", function() {
            Nav.go("library", {})
        }, function() {
            var item = ctx.host.currentPageItem()
            var okPage = item !== null && item.pageId === "library"
            var opened = okPage && item.openRenameDialogForTest
                       ? item.openRenameDialogForTest("fid-test", "旧名字") : false
            Regress.check(okPage, "APU-02 进入书架页", "page=library",
                          item === null ? "页面为空" : item.pageId)
            Regress.check(opened === true, "APU-02 重命名弹层打开", "true",
                          String(opened))
            var warn = Regress.takeWarnings()
            Regress.check(warn === "", "APU-02 无 QML 错误", "无", warn)
            if (okPage && item.closeRenameDialogForTest)
                item.closeRenameDialogForTest()
        }, 550)

        ctx.addStep("APU-03 持久化失效会话（真实 SessionStore 落盘 + Load）", function() {
            Regress.blockNetwork()
            suite.prepared = Regress.prepareExpiredSessionForTest("avs-apu-401", "失效用户")
        }, function() {
            Regress.check(suite.prepared === true,
                          "APU-03 失效会话可从 session.ini 加载", "true",
                          String(suite.prepared))
            Regress.check(App.loggedIn === false && Regress.apiLoggedIn() === true
                          && Regress.apiAvs() === "avs-apu-401",
                          "APU-03 启动按未登录，但 JmApi 仍持有待确认的 AVS",
                          "loggedIn=false apiLoggedIn=true avs=avs-apu-401",
                          "loggedIn=" + App.loggedIn + " apiLoggedIn="
                          + Regress.apiLoggedIn() + " avs=" + Regress.apiAvs())
            Regress.check(Regress.sessionValue("session/loggedIn") === "false"
                          && Regress.sessionValue("session/avs") === "avs-apu-401"
                          && Regress.sessionValue("session/expiredReason") !== ""
                          && Regress.sessionValue("session/expiredAt") !== "",
                          "APU-03 session.ini 落盘：loggedIn=false、保留 AVS、记录失效原因与时间",
                          "loggedIn=false avs=avs-apu-401 expiredReason/expiredAt 非空",
                          "loggedIn=" + Regress.sessionValue("session/loggedIn")
                          + " avs=" + Regress.sessionValue("session/avs")
                          + " reason=" + Regress.sessionValue("session/expiredReason")
                          + " at=" + Regress.sessionValue("session/expiredAt"))
        }, 120)

        ctx.addStep("APU-04 真实 401 响应经 Unwrap → SessionExpired → MarkExpired 落盘", function() {
            // HTTP 401：Unwrap 返回 code=401 → JmApi 清进程内 AVS 并发 SessionExpired
            // → AppVm 调 SessionStore::MarkExpired（保留 UserSession 里的 AVS/uid 写盘）。
            Regress.deliverFavoriteResponseForTest(401,
                '{"code":401,"errorMsg":"unauthorized"}', suite.fixtureTs)
        }, function() {
            Regress.check(App.loggedIn === false && App.expiredReason !== ""
                          && Regress.apiLoggedIn() === false && Regress.apiAvs() === "",
                          "APU-04 401 后 UI 未登录且进程内 AVS 已清空，失效原因已记录",
                          "loggedIn=false expiredReason!='' apiLoggedIn=false avs=''",
                          "loggedIn=" + App.loggedIn + " reason=" + App.expiredReason
                          + " apiLoggedIn=" + Regress.apiLoggedIn()
                          + " avs='" + Regress.apiAvs() + "'")
            Regress.check(Regress.sessionValue("session/loggedIn") === "false"
                          && Regress.sessionValue("session/avs") === "avs-apu-401"
                          && Regress.sessionValue("session/expiredReason") !== ""
                          && Regress.sessionValue("session/expiredAt") !== "",
                          "APU-04 MarkExpired 落盘：保留 AVS，写入失效原因与时间",
                          "loggedIn=false avs=avs-apu-401 expiredReason/expiredAt 非空",
                          "loggedIn=" + Regress.sessionValue("session/loggedIn")
                          + " avs=" + Regress.sessionValue("session/avs")
                          + " reason=" + Regress.sessionValue("session/expiredReason")
                          + " at=" + Regress.sessionValue("session/expiredAt"))
        }, 120)

        ctx.addStep("APU-05 坏 envelope 走 ok=false 分支：不恢复登录、保留失效标记", function() {
            suite.preparedBad = Regress.prepareExpiredSessionForTest("avs-apu-bad",
                                                                     "失败探测用户")
            Regress.deliverFavoriteResponseForTest(200, "not-json-envelope", suite.fixtureTs)
        }, function() {
            Regress.check(suite.preparedBad === true && App.loggedIn === false
                          && App.expiredReason !== "",
                          "APU-05 坏 envelope 的失败响应不恢复登录，失效标记保留",
                          "prepared=true loggedIn=false expiredReason!=''",
                          "prepared=" + suite.preparedBad + " loggedIn=" + App.loggedIn
                          + " reason=" + App.expiredReason)
            Regress.check(Regress.apiLoggedIn() === true
                          && Regress.apiAvs() === "avs-apu-bad",
                          "APU-05 非 401 失败不清进程内 AVS",
                          "apiLoggedIn=true avs=avs-apu-bad",
                          "apiLoggedIn=" + Regress.apiLoggedIn()
                          + " avs=" + Regress.apiAvs())
            Regress.check(Regress.sessionValue("session/loggedIn") === "false"
                          && Regress.sessionValue("session/avs") === "avs-apu-bad"
                          && Regress.sessionValue("session/expiredReason") !== ""
                          && Regress.sessionValue("session/expiredAt") !== "",
                          "APU-05 session.ini 保持未登录、AVS 与失效标记不变",
                          "loggedIn=false avs=avs-apu-bad expiredReason/expiredAt 非空",
                          "loggedIn=" + Regress.sessionValue("session/loggedIn")
                          + " avs=" + Regress.sessionValue("session/avs")
                          + " reason=" + Regress.sessionValue("session/expiredReason")
                          + " at=" + Regress.sessionValue("session/expiredAt"))
        }, 120)

        ctx.addStep("APU-06 真实加密成功信封经 Unwrap 恢复登录并清 expired 标记落盘", function() {
            suite.preparedOk = Regress.prepareExpiredSessionForTest("avs-apu-ok", "恢复用户")
            Regress.deliverFavoriteResponseForTest(200, suite.okEnvelope, suite.fixtureTs)
        }, function() {
            Regress.check(suite.preparedOk === true && App.loggedIn === true
                          && App.expiredReason === "",
                          "APU-06 探测成功后恢复登录并清失效标记",
                          "prepared=true loggedIn=true expiredReason=''",
                          "prepared=" + suite.preparedOk + " loggedIn=" + App.loggedIn
                          + " reason='" + App.expiredReason + "'")
            Regress.check(Regress.apiLoggedIn() === true
                          && Regress.apiAvs() === "avs-apu-ok",
                          "APU-06 JmApi 会话保持可用", "apiLoggedIn=true avs=avs-apu-ok",
                          "apiLoggedIn=" + Regress.apiLoggedIn()
                          + " avs=" + Regress.apiAvs())
            Regress.check(Regress.sessionValue("session/loggedIn") === "true"
                          && Regress.sessionValue("session/avs") === "avs-apu-ok"
                          && !Regress.sessionHasKey("session/expiredReason")
                          && !Regress.sessionHasKey("session/expiredAt"),
                          "APU-06 session.ini 恢复 loggedIn=true 且移除 expired 标记",
                          "loggedIn=true avs=avs-apu-ok 无 expiredReason/expiredAt",
                          "loggedIn=" + Regress.sessionValue("session/loggedIn")
                          + " avs=" + Regress.sessionValue("session/avs")
                          + " hasReason=" + Regress.sessionHasKey("session/expiredReason")
                          + " hasAt=" + Regress.sessionHasKey("session/expiredAt"))
            Regress.check(Library.folders.length === 1
                          && Library.folders[0].id === "fid-1"
                          && Library.folders[0].name === "默认收藏夹"
                          && Library.favoritesTotal === 1,
                          "APU-06 真实解析 folder_list/list 后由 LibraryVm 接收",
                          "folders=[fid-1 默认收藏夹] favoritesTotal=1",
                          "folders=" + Library.folders.length
                          + (Library.folders.length > 0
                             ? (" [" + Library.folders[0].id + " " + Library.folders[0].name + "]")
                             : "")
                          + " favoritesTotal=" + Library.favoritesTotal)
        }, 120)

        ctx.addStep("APU-07 HTTP 200 + code 401 同样识别为失效并落盘", function() {
            Regress.deliverFavoriteResponseForTest(200,
                '{"code":401,"errorMsg":"expired"}', suite.fixtureTs)
        }, function() {
            Regress.check(App.loggedIn === false && App.expiredReason !== ""
                          && Regress.apiLoggedIn() === false && Regress.apiAvs() === "",
                          "APU-07 信封 code=401 触发 SessionExpired",
                          "loggedIn=false reason!='' apiLoggedIn=false avs=''",
                          "loggedIn=" + App.loggedIn + " reason=" + App.expiredReason
                          + " apiLoggedIn=" + Regress.apiLoggedIn()
                          + " avs='" + Regress.apiAvs() + "'")
            Regress.check(Regress.sessionValue("session/loggedIn") === "false"
                          && Regress.sessionValue("session/avs") === "avs-apu-ok"
                          && Regress.sessionValue("session/expiredReason") !== ""
                          && Regress.sessionValue("session/expiredAt") !== "",
                          "APU-07 code=401 同样保留 AVS 并写入失效标记",
                          "loggedIn=false avs=avs-apu-ok expiredReason/expiredAt 非空",
                          "loggedIn=" + Regress.sessionValue("session/loggedIn")
                          + " avs=" + Regress.sessionValue("session/avs")
                          + " reason=" + Regress.sessionValue("session/expiredReason")
                          + " at=" + Regress.sessionValue("session/expiredAt"))
        }, 120)

        ctx.addStep("APU-08 收尾：注销清空会话，网络仍阻断", function() {
            App.logout()
            Nav.go("home", {})
        }, function() {
            Regress.check(App.loggedIn === false && Regress.apiLoggedIn() === false
                          && Regress.apiAvs() === "",
                          "APU-08 主动 logout 后内存与进程内凭据清空",
                          "loggedIn=false apiLoggedIn=false avs=''",
                          "loggedIn=" + App.loggedIn + " apiLoggedIn="
                          + Regress.apiLoggedIn() + " avs='" + Regress.apiAvs() + "'")
            Regress.check(Regress.sessionValue("session/loggedIn") === "false"
                          && Regress.sessionValue("session/avs") === ""
                          && Regress.sessionValue("session/expiredReason") === "",
                          "APU-08 session.ini 注销后清空 AVS 与失效标记",
                          "loggedIn=false avs='' expiredReason=''",
                          "loggedIn=" + Regress.sessionValue("session/loggedIn")
                          + " avs='" + Regress.sessionValue("session/avs") + "'"
                          + " reason='" + Regress.sessionValue("session/expiredReason") + "'")
            Regress.check(Regress.apiDomain() === ctx.deadHost,
                          "APU-08 网络阻断仍然生效", ctx.deadHost,
                          Regress.apiDomain())
            var warn = Regress.takeWarnings()
            Regress.check(warn === "", "APU-08 无 QML 错误", "无", warn)
        }, 250)
    }

    property bool prepared: false
    property bool preparedBad: false
    property bool preparedOk: false
}
