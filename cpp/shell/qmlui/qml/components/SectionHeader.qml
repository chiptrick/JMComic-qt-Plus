// 分组标题。旧层的分组标题比正文高一倍（用户反馈「34px 仍比文字高一倍」）。
import QtQuick
import JmUi

Item {
    id: root

    property string text: ""
    property string actionText: ""
    // 某些页（如搜索页）只有输入框需要保留在焦点链里，避免 Android IME 的完成键
    // 变成“下一项”把焦点移走而不是提交搜索。
    property bool actionFocusable: true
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
            focusPolicy: root.actionFocusable ? Qt.StrongFocus : Qt.NoFocus
            onClicked: root.actionClicked()
            anchors.verticalCenter: parent.verticalCenter
        }
    }
}
