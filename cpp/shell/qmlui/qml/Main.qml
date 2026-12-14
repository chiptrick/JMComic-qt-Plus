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
    // 无边框标题栏（设置里打开，重启后生效）：Android 没有桌面装饰，始终用系统窗口。
    readonly property bool desktopChrome: Qt.platform.os !== "android"
    flags: desktopChrome && Settings.frameless ? Qt.FramelessWindowHint : Qt.Window

    // 自绘标题栏：左键按下走 startSystemMove（系统级拖动，不自己算窗口位置），
    // 双击最大化/还原。默认关闭时高度为 0，不占布局。
    Rectangle {
        id: titleBar
        visible: root.desktopChrome && Settings.frameless
        height: visible ? 32 : 0
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        color: Theme.bgAlt
        z: 2000

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
            onPressed: function(mouse) {
                if (mouse.button === Qt.LeftButton)
                    root.startSystemMove()
            }
            onDoubleClicked: root.visibility === Window.Maximized ? root.showNormal()
                                                                 : root.showMaximized()
        }

        AppText {
            text: root.title
            variant: "caption"
            anchors.left: parent.left
            anchors.leftMargin: Theme.spaceMd
            anchors.verticalCenter: parent.verticalCenter
        }

        Row {
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            spacing: 0

            AppIconButton {
                iconName: "minimize"
                accessibleName: qsTr("最小化")
                onClicked: root.showMinimized()
            }
            AppIconButton {
                iconName: "maximize"
                accessibleName: qsTr("最大化")
                onClicked: root.visibility === Window.Maximized ? root.showNormal()
                                                               : root.showMaximized()
            }
            AppIconButton {
                iconName: "close"
                accessibleName: qsTr("关闭窗口")
                onClicked: root.close()
            }
        }
    }

    AppShell {
        id: shell
        anchors.top: titleBar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
    }

    // V-04：主题/强调色/系统深浅切换时，先用新主题的底色盖住整棵树，再淡出。
    // 避免整树瞬时重排出现「半新半旧」的闪烁。
    Rectangle {
        id: themeVeil
        anchors.fill: parent
        z: 1000
        color: Theme.bg
        opacity: 0
        visible: opacity > 0
        Accessible.ignored: true
    }

    NumberAnimation {
        id: themeVeilFade
        target: themeVeil
        property: "opacity"
        from: 1
        to: 0
        duration: Theme.durationBase
        easing.type: Easing.OutCubic
    }

    property string lastThemeName: Theme.themeName

    Connections {
        target: Theme
        function onChanged() {
            if (Theme.themeName === root.lastThemeName)
                return
            root.lastThemeName = Theme.themeName
            if (!Theme.motionEnabled)
                return
            themeVeil.opacity = 1
            themeVeilFade.restart()
        }
    }

    Component.onCompleted: {
        lastThemeName = Theme.themeName
        // /setting 只影响后续请求的 tokenparam 版本，不是首页渲染的前置条件；
        // 等首屏页面（Home）完成自己的首屏请求入队后再预热，避免单通道队列
        // 被一个无关的启动请求挡住。
        Qt.callLater(App.startupWarmup)
    }

    // V-03：启动 4s 后采样 2s 帧率；持续低于约 42fps 时运行期降档。
    // --regress 下 autoDegradeEnabled=false，避免测试机负载影响断言。
    Timer {
        id: perfProbeStart
        interval: 4000
        running: Theme.autoDegradeEnabled && Theme.motionEnabled && !Theme.lowPerformance
        onTriggered: {
            perfProbe.samples = 0
            perfProbe.restart()
        }
    }

    FrameAnimation {
        id: perfProbe
        property int samples: 0
        running: false
        onTriggered: {
            samples += 1
            if (samples < 120)
                return
            running = false
            if (Theme.autoDegradeEnabled && Theme.motionEnabled && !Theme.lowPerformance
                    && smoothFrameTime > 24.0) {
                Theme.EnableLowPerformance()
            }
        }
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

    function themeVeilOpacity() {
        return themeVeil.opacity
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
