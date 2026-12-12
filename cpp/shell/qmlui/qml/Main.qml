import QtQuick
import QtQuick.Controls
import JmUi

ApplicationWindow {
    id: root
    width: 1280
    height: 800
    visible: true
    // RTL 基础：根窗口按应用布局方向镜像，子项继承。main.cpp 在语言切换时
    // 更新 QGuiApplication::layoutDirection，Qt.application.layoutDirection 随之变化。
    LayoutMirroring.enabled: Qt.application.layoutDirection === Qt.RightToLeft
    LayoutMirroring.childrenInherit: true
    title: qsTr("JMComic")
    color: Theme.bg

    AppShell {
        id: shell
        anchors.fill: parent
    }

    // ------------------------------------------------------------ 回归入口
    // 由 main.cpp 通过 QMetaObject::invokeMethod 调用（--page / --smoke / --shot）。
    function openPage(page) {
        Nav.reset(page, {})
    }

    function pageIds() {
        return shell.pageIds()
    }

    function currentPageItem() {
        return shell.currentPageItem()
    }

    // 逐页导航一遍并可选截图：任何页面的 QML 错误都会出现在 stderr，
    // 走完全部页面后退出。
    function runSmoke(shotDir) {
        smoke.ids = root.pageIds()
        smoke.idx = 0
        smoke.shotDir = shotDir || ""
        smoke.next()
    }

    Timer {
        id: smoke
        property var ids: []
        property int idx: 0
        property string shotDir: ""

        interval: 350
        repeat: false

        function next() {
            if (idx >= ids.length) {
                Qt.quit()
                return
            }
            root.openPage(ids[idx])
            restart()
        }

        onTriggered: {
            if (shotDir !== "") {
                var name = shotDir + "/" + ids[idx] + ".jpg"
                var pageId = ids[idx]
                shell.grabToImage(function(result) {
                    result.saveToFile(name)
                    idx += 1
                    next()
                })
            } else {
                idx += 1
                next()
            }
        }
    }
}
