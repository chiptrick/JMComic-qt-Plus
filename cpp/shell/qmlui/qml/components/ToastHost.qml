// Toast 呈现层：渲染 Toasts 单例的队列。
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
            model: Toasts.items

            delegate: Rectangle {
                id: toast
                required property var modelData
                required property int index

                width: Math.min(row.implicitWidth + Theme.spaceLg * 2, root.width - Theme.spaceXxl)
                height: Theme.touchMin
                radius: Theme.radiusMd
                color: Theme.overlay
                border.width: 1
                border.color: modelData.tone === "danger" ? Theme.danger : Theme.divider

                // Qt 6.12 QML Accessible 支持 AlertMessage；Toast 是页面上方的即时提示。
                Accessible.role: toast.modelData.tone === "danger" ? Accessible.AlertMessage
                                                                    : Accessible.StaticText
                Accessible.name: toast.modelData.text

                Row {
                    id: row
                    anchors.centerIn: parent
                    spacing: Theme.spaceMd

                    AppText {
                        text: toast.modelData.text
                        tone: toast.modelData.tone === "danger" ? "danger"
                              : (toast.modelData.tone === "success" ? "success" : "text")
                        anchors.verticalCenter: parent.verticalCenter
                    }

                    AppButton {
                        text: toast.modelData.actionText
                        variant: "ghost"
                        visible: toast.modelData.actionText !== ""
                        anchors.verticalCenter: parent.verticalCenter
                        onClicked: {
                            if (toast.modelData.onAction)
                                toast.modelData.onAction()
                            Toasts.dismiss(toast.modelData.id)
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
                        onClicked: Toasts.dismiss(toast.modelData.id)
                    }
                }

                Timer {
                    interval: toast.modelData.duration
                    running: true
                    onTriggered: Toasts.dismiss(toast.modelData.id)
                }
            }
        }
    }
}
