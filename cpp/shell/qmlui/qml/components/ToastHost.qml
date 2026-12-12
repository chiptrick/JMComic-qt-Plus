// Toast 呈现层：渲染 Toasts 单例的 ListModel 队列。
import QtQuick
import JmUi

Item {
    id: root

    Column {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: Theme.spaceXxl + Theme.touchMin + Theme.spaceLg
        spacing: Theme.spaceSm

        Repeater {
            model: Toasts.model

            delegate: Rectangle {
                id: toast
                required property var id
                required property string text
                required property string tone
                required property string actionText
                required property int duration

                property bool closing: false

                width: Math.min(row.implicitWidth + Theme.spaceLg * 2, root.width - Theme.spaceXxl)
                height: Theme.touchMin
                radius: Theme.radiusMd
                color: Theme.overlay
                border.width: 1
                border.color: tone === "danger" ? Theme.danger : Theme.divider
                opacity: 0
                visible: opacity > 0

                transform: Translate { id: shift; y: 12 }

                // Qt 6.12 QML Accessible 支持 AlertMessage；Toast 是页面上方的即时提示。
                Accessible.role: tone === "danger" ? Accessible.AlertMessage
                                                    : Accessible.StaticText
                Accessible.name: text
                Component.onCompleted: {
                    Accessible.announce(text)
                    if (Theme.motionEnabled)
                        enterAnim.start()
                    else {
                        toast.opacity = 1
                        shift.y = 0
                    }
                }

                ParallelAnimation {
                    id: enterAnim
                    NumberAnimation { target: toast; property: "opacity"; from: 0; to: 1
                                      duration: Theme.durationBase; easing.type: Easing.OutCubic }
                    NumberAnimation { target: shift; property: "y"; from: 12; to: 0
                                      duration: Theme.durationBase; easing.type: Easing.OutCubic }
                }

                ParallelAnimation {
                    id: exitAnim
                    NumberAnimation { target: toast; property: "opacity"; to: 0
                                      duration: Theme.durationFast; easing.type: Easing.InCubic }
                    NumberAnimation { target: shift; property: "y"; to: 8
                                      duration: Theme.durationFast; easing.type: Easing.InCubic }
                    onFinished: Toasts.dismiss(toast.id)
                }

                function closeAnimated() {
                    if (closing)
                        return
                    closing = true
                    if (Theme.motionEnabled) {
                        exitAnim.start()
                        // 兜底：动画的 onFinished 在部分平台/合成器下可能被推迟，
                        // 到点后无论如何都要把这条从 ListModel 移除。
                        removeTimer.start()
                    } else {
                        Toasts.dismiss(id)
                    }
                }

                Timer {
                    id: removeTimer
                    interval: Theme.durationFast + 60
                    onTriggered: Toasts.dismiss(toast.id)
                }

                Row {
                    id: row
                    anchors.centerIn: parent
                    spacing: Theme.spaceMd

                    AppText {
                        text: toast.text
                        tone: toast.tone === "danger" ? "danger"
                              : (toast.tone === "success" ? "success" : "text")
                        anchors.verticalCenter: parent.verticalCenter
                    }

                    AppButton {
                        text: toast.actionText
                        variant: "ghost"
                        visible: toast.actionText !== ""
                        anchors.verticalCenter: parent.verticalCenter
                        onClicked: {
                            Toasts.invokeAction(toast.id)
                            toast.closeAnimated()
                        }
                    }

                    AppIconButton {
                        iconName: "close"
                        accessibleName: qsTr("关闭通知")
                        iconSize: Theme.fontCaption
                        iconColor: Theme.textDim
                        width: Theme.spaceXl
                        height: Theme.spaceXl
                        anchors.verticalCenter: parent.verticalCenter
                        onClicked: toast.closeAnimated()
                    }
                }

                Timer {
                    interval: Math.max(500, toast.duration)
                    running: !toast.closing
                    onTriggered: toast.closeAnimated()
                }
            }
        }
    }
}
