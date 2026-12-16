// 搜索框。旧层搜索页进入时不自动聚焦输入框，且清空按钮未接信号。
import QtQuick
import QtQuick.Controls
import JmUi

TextField {
    id: control

    property string placeholder: qsTr("搜索")
    property bool autoFocusOnShow: false

    Accessible.role: Accessible.EditableText
    Accessible.name: placeholder
    Accessible.description: qsTr("输入关键词后按回车搜索")
    Accessible.focusable: true

    signal submitted(string text)
    signal cleared

    implicitHeight: Theme.touchMin
    leftPadding: Theme.touchMin
    rightPadding: Theme.touchMin
    selectByMouse: true
    color: Theme.text
    placeholderText: control.placeholder
    font.pixelSize: Theme.fontBody
    font.family: Theme.fontFamily
    focusPolicy: Qt.StrongFocus

    onAccepted: control.submitted(text)

    background: Rectangle {
        radius: Theme.radiusMd
        color: Theme.surface
        border.width: 1
        border.color: control.activeFocus ? Theme.accent : Theme.divider
    }

    AppIcon {
        name: "search"
        size: Theme.fontBody + 2
        color: Theme.textDim
        x: Theme.spaceMd
        anchors.verticalCenter: parent.verticalCenter
    }

    AppIconButton {
        iconName: "close"
        accessibleName: qsTr("清除搜索")
        iconSize: Theme.fontBody
        iconColor: Theme.textDim
        // 不进焦点链：否则输入框有文字后 Android IME 的完成键会变成“下一项”，
        // 按下只是把焦点移到清除按钮，onAccepted 根本不触发，搜索看起来“无效”。
        focusPolicy: Qt.NoFocus
        visible: control.text.length > 0
        width: Theme.touchMin - 8
        height: Theme.touchMin - 8
        anchors.right: parent.right
        anchors.rightMargin: 4
        anchors.verticalCenter: parent.verticalCenter
        onClicked: {
            control.text = ""
            control.cleared()
            control.forceActiveFocus()
        }
    }

    onVisibleChanged: {
        if (visible && autoFocusOnShow)
            forceActiveFocus()
    }
}
