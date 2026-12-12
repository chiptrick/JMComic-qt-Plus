// 纯图标按钮：命中区固定不小于 44dp（旧层的图标按钮命中区只有几个字宽）。
import QtQuick
import QtQuick.Controls
import JmUi

Button {
    id: control

    property string iconName: ""
    property int iconSize: Theme.fontBody + 4
    property color iconColor: Theme.text
    // 选中态用 selected：Button 的 checked 是 FINAL，不能覆盖
    property bool selected: false

    property string accessibleName: ""
    Accessible.role: Accessible.Button
    Accessible.name: accessibleName
    Accessible.focusable: true

    implicitWidth: Theme.touchMin
    implicitHeight: Theme.touchMin
    padding: 0
    focusPolicy: Qt.StrongFocus

    background: Rectangle {
        radius: Theme.radiusMd
        color: control.down || control.selected ? Theme.surfaceHover : "transparent"

        Rectangle {
            anchors.fill: parent
            anchors.margins: -3
            radius: parent.radius + 3
            color: "transparent"
            border.width: 2
            border.color: Theme.accent
            visible: control.visualFocus
        }
    }

    contentItem: AppIcon {
        name: control.iconName
        size: control.iconSize
        color: control.enabled ? control.iconColor : Theme.textFaint
        anchors.centerIn: parent
    }
}
