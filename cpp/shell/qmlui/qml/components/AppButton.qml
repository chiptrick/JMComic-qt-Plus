// 按钮。旧层的按钮高度在基座 qss（34px）与 C++ setFixedHeight 之间来回打架，
// 这里只认 Theme：最小命中区 44dp，尺寸与圆角全部走令牌。
import QtQuick
import QtQuick.Controls
import JmUi

Button {
    id: control

    // primary | secondary | ghost | danger
    property string variant: "primary"
    property string iconName: ""
    property bool busy: false

    implicitHeight: Theme.touchMin
    leftPadding: Theme.spaceLg
    rightPadding: Theme.spaceLg
    focusPolicy: Qt.StrongFocus
    enabled: !busy

    readonly property color _contentColor: {
        if (!control.enabled)
            return Theme.textFaint
        switch (control.variant) {
        case "primary":
        case "danger":
            return Theme.onAccent
        default:
            return Theme.text
        }
    }

    background: Rectangle {
        radius: Theme.radiusMd
        color: {
            if (!control.enabled)
                return Theme.surfaceAlt
            switch (control.variant) {
            case "primary":
                return control.down ? Theme.accentHover : Theme.accent
            case "danger":
                return control.down ? Theme.danger.darker(110) : Theme.danger
            case "secondary":
                return control.down ? Theme.surfaceHover : Theme.surface
            default:
                return control.down ? Theme.surfaceHover : "transparent"
            }
        }
        border.width: control.variant === "secondary" ? 1 : 0
        border.color: Theme.dividerStrong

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

    contentItem: Row {
        spacing: Theme.spaceSm

        BusyIndicator {
            running: control.busy
            visible: control.busy
            implicitWidth: Theme.fontBody + 4
            implicitHeight: Theme.fontBody + 4
            anchors.verticalCenter: parent.verticalCenter
        }

        AppIcon {
            name: control.iconName
            size: Theme.fontBody + 2
            color: control._contentColor
            visible: control.iconName !== "" && !control.busy
            anchors.verticalCenter: parent.verticalCenter
        }

        Text {
            text: control.text
            color: control._contentColor
            font.pixelSize: Theme.fontBody
            font.family: Theme.fontFamily
            verticalAlignment: Text.AlignVCenter
            anchors.verticalCenter: parent.verticalCenter
        }
    }
}
