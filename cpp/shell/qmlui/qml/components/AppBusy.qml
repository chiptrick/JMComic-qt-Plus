// 加载指示器。
//
// 系统「减少动效」、用户关闭动效或低性能档时，Qt Basic 的 BusyIndicator 会把
// contentItem 的 opacity 置 0（等于加载态消失）。这里用静态圆环保底，并把停止
// 过程改成 Theme 管辖的淡出，避免「瞬灭」。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: root

    property bool running: false
    property int size: Math.round(32 * Theme.fontScale)
    property string label: qsTr("加载中")
    // 整页加载才播报，按钮内的小 spinner 不打断读屏。
    property bool announceChanges: false

    readonly property bool showing: running || opacity > 0.001

    implicitWidth: size
    implicitHeight: size

    // 淡出期间保持 children 可见，直到 opacity 真正到 0。
    opacity: running ? 1 : 0
    visible: opacity > 0
    Behavior on opacity {
        enabled: Theme.motionEnabled
        NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
    }

    Accessible.role: Accessible.ProgressBar
    Accessible.name: label
    onRunningChanged: {
        if (announceChanges)
            Accessible.announce(running ? qsTr("开始加载") : qsTr("加载结束"))
    }

    BusyIndicator {
        anchors.fill: parent
        visible: Theme.motionEnabled && !Theme.lowPerformance
        running: root.showing && Theme.motionEnabled && !Theme.lowPerformance
    }

    Rectangle {
        anchors.centerIn: parent
        width: Math.max(12, Math.round(root.size * 0.55))
        height: width
        radius: width / 2
        color: "transparent"
        border.width: Math.max(1, Math.round(root.size / 12))
        border.color: Theme.accent
        visible: root.showing && (!Theme.motionEnabled || Theme.lowPerformance)
    }
}
