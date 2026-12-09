// 作品评论：列表 + 发送。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "comments"
    property string pageTitle: qsTr("评论")

    Component.onCompleted: {
        if (params && params.id)
            Comments.load(params.id, 1)
    }

    Column {
        anchors.fill: parent
        anchors.margins: Theme.spaceMd
        spacing: Theme.spaceMd

        AppText {
            text: qsTr("共 %1 条").arg(Comments.total)
            tone: "dim"
            visible: Comments.total > 0
        }

        Item {
            width: parent.width
            height: parent.height - y - composer.height - Theme.spaceMd

            BusyIndicator {
                anchors.centerIn: parent
                running: Comments.loading
                visible: Comments.loading && Comments.comments.length === 0
            }

            EmptyState {
                anchors.centerIn: parent
                width: parent.width
                visible: !Comments.loading && Comments.comments.length === 0
                iconName: Comments.error !== "" ? "info" : "comment"
                title: Comments.error !== "" ? qsTr("评论加载失败") : qsTr("还没有评论")
                description: Comments.error
                tone: Comments.error !== "" ? "danger" : "text"
            }

            ListView {
                anchors.fill: parent
                visible: Comments.comments.length > 0
                model: Comments.comments
                clip: true
                spacing: Theme.spaceSm

                delegate: AppCard {
                    required property var modelData
                    width: ListView.view.width
                    height: col.implicitHeight + Theme.spaceLg * 2

                    Column {
                        id: col
                        anchors.fill: parent
                        anchors.margins: Theme.spaceLg
                        spacing: Theme.spaceXs

                        Row {
                            spacing: Theme.spaceSm
                            AppText { text: modelData.user; variant: "caption" }
                            AppText {
                                text: modelData.levelName
                                variant: "caption"
                                tone: "faint"
                                visible: modelData.levelName !== ""
                            }
                        }

                        AppText {
                            width: col.width
                            text: modelData.content
                            wrap: true
                        }
                    }
                }
            }
        }

        Row {
            id: composer
            width: parent.width
            spacing: Theme.spaceSm

            TextField {
                id: input
                width: parent.width - sendBtn.width - Theme.spaceSm
                height: Theme.touchMin
                placeholderText: App.loggedIn ? qsTr("说点什么…") : qsTr("登录后才能评论")
                enabled: App.loggedIn
                color: Theme.text
                font.pixelSize: Theme.fontBody
                background: Rectangle {
                    radius: Theme.radiusMd
                    color: Theme.surface
                    border.width: 1
                    border.color: input.activeFocus ? Theme.accent : Theme.divider
                }
                onAccepted: page.submit()
            }

            AppButton {
                id: sendBtn
                text: Comments.sending ? qsTr("发送中…") : qsTr("发送")
                busy: Comments.sending
                enabled: input.text.trim() !== "" && App.loggedIn
                onClicked: page.submit()
            }
        }
    }

    function submit() {
        if (Comments.send(input.text))
            input.text = ""
    }

    Connections {
        target: Comments
        function onToast(text, tone) { Toasts.show(text, { tone: tone }) }
    }
}
