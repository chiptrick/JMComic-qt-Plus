// 列表行：标题 + 副标题 + 右侧控件。
// 旧层的 SettingRow 构造只接受一个 control，27 行全部是「单字段一行」；
// 这里一行可以放任意控件，并且支持整行点击。
import QtQuick
import JmUi

Item {
    id: root

    property string title: ""
    property string subtitle: ""
    property string iconName: ""
    property bool clickable: false
    property bool danger: false
    default property alias content: slot.data

    signal clicked

    implicitHeight: Math.max(Theme.touchMin + Theme.spaceMd,
                            textColumn.implicitHeight + Theme.spaceMd * 2)
    implicitWidth: 320

    Rectangle {
        anchors.fill: parent
        color: mouse.containsMouse || mouse.containsPress ? Theme.surfaceHover : "transparent"
        radius: Theme.radiusMd
        visible: root.clickable
        Behavior on color {
            enabled: Theme.motionEnabled
            ColorAnimation { duration: Theme.durationFast }
        }
    }

    Row {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.leftMargin: Theme.spaceMd
        anchors.rightMargin: Theme.spaceMd
        spacing: Theme.spaceMd

        AppIcon {
            name: root.iconName
            size: Theme.fontBody + 4
            color: root.danger ? Theme.danger : Theme.textDim
            visible: root.iconName !== ""
            anchors.verticalCenter: parent.verticalCenter
        }

        Column {
            id: textColumn
            width: parent.width - (root.iconName !== "" ? Theme.fontBody + 4 + Theme.spaceMd : 0) - slot.width - Theme.spaceMd
            spacing: 2
            anchors.verticalCenter: parent.verticalCenter

            AppText {
                text: root.title
                tone: root.danger ? "danger" : "text"
                width: parent.width
            }

            AppText {
                text: root.subtitle
                variant: "caption"
                tone: "dim"
                width: parent.width
                visible: root.subtitle !== ""
            }
        }

        Item {
            id: slot
            width: childrenRect.width
            height: parent.height
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        enabled: root.clickable
        hoverEnabled: true
        onClicked: root.clicked()
    }
}
