// 可选标签（筛选、批量选择、标签跳转）。
import QtQuick
import JmUi

Rectangle {
    id: root

    property string text: ""
    property bool selected: false
    property bool interactive: true

    signal clicked

    implicitHeight: Theme.touchMin - 8
    implicitWidth: label.implicitWidth + Theme.spaceLg * 2

    color: selected ? Theme.accentSoft : Theme.surfaceAlt
    radius: Theme.radiusSm
    border.width: 1
    border.color: selected ? Theme.accent : Theme.divider

    AppText {
        id: label
        text: root.text
        tone: selected ? "accent" : "text"
        anchors.centerIn: parent
    }

    MouseArea {
        anchors.fill: parent
        enabled: root.interactive
        onClicked: root.clicked()
    }
}
