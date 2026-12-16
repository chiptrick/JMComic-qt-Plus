// 开关。旧层的开关命中区 44x24 太窄（用户反馈「开关与文字同一高度」且误触）。
// 这里命中区固定 44x44，轨道视觉尺寸独立于命中区。
import QtQuick
import QtQuick.Controls
import JmUi

Switch {
    id: control

    implicitWidth: Theme.touchMin
    implicitHeight: Theme.touchMin
    focusPolicy: Qt.StrongFocus
    hoverEnabled: true

    indicator: Rectangle {
        implicitWidth: Math.round(44 * Theme.fontScale)
        implicitHeight: Math.round(24 * Theme.fontScale)
        x: (control.width - width) / 2
        y: (control.height - height) / 2
        radius: height / 2
        color: control.checked
               ? (control.hovered ? Theme.accentHover : Theme.accent)
               : Theme.dividerStrong
        opacity: control.enabled ? 1 : 0.5
        Behavior on color {
            enabled: Theme.motionEnabled
            ColorAnimation { duration: Theme.durationFast }
        }

        Rectangle {
            width: Math.round(18 * Theme.fontScale)
            height: width
            radius: height / 2
            y: (parent.height - height) / 2
            x: control.checked ? parent.width - width - Math.round(3 * Theme.fontScale)
                               : Math.round(3 * Theme.fontScale)
            color: Theme.surface

            Behavior on x {
                enabled: control.enabled && Theme.motionEnabled
                NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
            }
        }

        Rectangle {
            anchors.fill: parent
            anchors.margins: -4
            radius: height / 2
            color: "transparent"
            border.width: 2
            border.color: Theme.accent
            opacity: control.visualFocus ? 1 : 0
            visible: opacity > 0
            Behavior on opacity {
                enabled: Theme.motionEnabled
                NumberAnimation { duration: Theme.durationFast }
            }
        }
    }

    contentItem: Item {}
}
