// API 对齐（P0/P1/P2）引入的两个新界面弹层：详情页「收藏到」与书架「重命名收藏夹」。
//
// 只验证 UI 结构：网络被 blockNetwork 指向死端口，弹层打开/关闭不产生 QML 错误。
// 接口语义由 host_test_api_parity（C++）覆盖。
//
// 运行：jmcomic_qml.exe --regress-suite api-parity-ui
import QtQuick
import JmUi

Item {
    id: suite

    property var ctx: null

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

        ctx.addStep("APU-03 保存的会话能恢复登录态", function() {
            Regress.fakeExpiredSession("avs-persist", "持久化用户")
        }, function() {
            Regress.check(App.loggedIn === false,
                          "APU-03 启动先按未登录", "false", String(App.loggedIn))
            Regress.check(App.expiredReason !== "",
                          "APU-03 失效标记保留", "非空", App.expiredReason)
            // 模拟启动探测 /favorite 成功（AVS 仍有效）
            Regress.emitFavoriteFolderReadyForTest(true)
        }, 120)

        ctx.addStep("APU-04 恢复成功后落盘", function() {}, function() {
            Regress.check(App.loggedIn === true,
                          "APU-04 探测成功后恢复登录", "true", String(App.loggedIn))
            Regress.check(App.expiredReason === "",
                          "APU-04 清除失效标记", "空", App.expiredReason)
            var warn = Regress.takeWarnings()
            Regress.check(warn === "", "APU-04 无 QML 错误", "无", warn)
        }, 200)

        ctx.addStep("APU-05 收尾（网络仍阻断）", function() {
            Nav.go("home", {})
        }, function() {
            Regress.check(Regress.apiDomain() === ctx.deadHost,
                          "APU-03 网络阻断仍然生效", ctx.deadHost,
                          Regress.apiDomain())
            var warn = Regress.takeWarnings()
            Regress.check(warn === "", "APU-03 无 QML 错误", "无", warn)
        }, 250)
    }
}
