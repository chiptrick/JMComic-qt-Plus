// 空态 / 错误态 / 未登录态的统一呈现。
// 旧层三套前缀并存（「暂无」/「还没有」/「尚未」），这里由调用方给完整文案，
// 组件只负责版式；三种语义用 iconName 与 tone 区分。
import QtQuick
import JmUi

Item {
    id: root

    property string iconName: "info"
    property string title: ""
    property string description: ""
    property string actionText: ""
    // text | danger
    property string tone: "text"

    signal actionClicked

    implicitWidth: Math.max(240, column.implicitWidth + Theme.spaceXxl * 2)
    implicitHeight: column.implicitHeight + Theme.spaceXxl * 2

    Column {
        id: column
        anchors.centerIn: parent
        width: Math.min(parent.width - Theme.spaceXxl * 2, 360)
        spacing: Theme.spaceMd

        AppIcon {
            name: root.iconName
            size: 40
            color: root.tone === "danger" ? Theme.danger : Theme.textFaint
            anchors.horizontalCenter: parent.horizontalCenter
        }

        AppText {
            text: root.title
            variant: "subtitle"
            tone: root.tone === "danger" ? "danger" : "text"
            wrap: true
            horizontalAlignment: Text.AlignHCenter
            width: parent.width
        }

        AppText {
            text: root.description
            variant: "caption"
            tone: "dim"
            wrap: true
            horizontalAlignment: Text.AlignHCenter
            width: parent.width
            visible: root.description !== ""
        }

        AppButton {
            text: root.actionText
            variant: "secondary"
            visible: root.actionText !== ""
            onClicked: root.actionClicked()
            anchors.horizontalCenter: parent.horizontalCenter
        }
    }
}
