// 加载指示器。
//
// 系统「减少动效」或用户关闭动效时，Qt Basic 的 BusyIndicator 会把 contentItem
// 的 opacity 置 0（等于加载态消失）。这里用一个静态圆环保底：动效关闭时仍能
// 看出「正在进行」，但不自旋、不循环。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: root

    property bool on: false
    property int size: 32

    implicitWidth: size
    implicitHeight: size
    visible: on

    BusyIndicator {
        anchors.fill: parent
        visible: Theme.motionEnabled
        running: root.on && Theme.motionEnabled
    }

    Rectangle {
        anchors.centerIn: parent
        width: Math.max(12, Math.round(root.size * 0.55))
        height: width
        radius: width / 2
        color: "transparent"
        border.width: Math.max(1, Math.round(root.size / 12))
        border.color: Theme.accent
        visible: root.on && !Theme.motionEnabled
    }
}
