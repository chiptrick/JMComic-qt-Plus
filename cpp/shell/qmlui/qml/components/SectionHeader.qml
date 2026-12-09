// 分组标题。旧层的分组标题比正文高一倍（用户反馈「34px 仍比文字高一倍」）。
import QtQuick
import JmUi

Item {
    id: root

    property string text: ""
    property string actionText: ""
    signal actionClicked

    implicitHeight: Math.max(Theme.touchMin, content.implicitHeight + Theme.spaceSm * 2)
    implicitWidth: content.implicitWidth

    Row {
        id: content
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        spacing: Theme.spaceSm

        AppText {
            text: root.text
            variant: "subtitle"
            anchors.verticalCenter: parent.verticalCenter
        }

        Item { width: Theme.spaceSm; height: 1 }

        AppButton {
            text: root.actionText
            variant: "ghost"
            visible: root.actionText !== ""
            onClicked: root.actionClicked()
            anchors.verticalCenter: parent.verticalCenter
        }
    }
}
