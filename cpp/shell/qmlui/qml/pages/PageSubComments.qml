// 子评论独立页：父评论 + 它的全部回复 + 回复输入框。
//
// 服务端没有「按父评论拉子评论」的接口（Python 的 sub_comment_view 也是直接渲染
// 父评论里已经带回来的 replys），所以这里从已加载的评论里按 id 取，不发请求。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "subComments"
    property string pageTitle: qsTr("子评论")

    function timeText(sec) {
        if (!sec || sec <= 0)
            return ""
        return Qt.formatDateTime(new Date(sec * 1000), "yyyy-MM-dd HH:mm")
    }

    Component.onCompleted: {
        if (params && params.commentId)
            Comments.loadSub(params.commentId)
    }

    Component.onDestruction: Comments.clearSub()

    Column {
        anchors.fill: parent
        anchors.margins: Theme.spaceMd
        spacing: Theme.spaceMd

        EmptyState {
            width: parent.width
            opacity: Comments.subError !== "" ? 1 : 0
            visible: opacity > 0
            Behavior on opacity {
                enabled: Theme.motionEnabled
                NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
            }
            iconName: "info"
            title: qsTr("找不到这条评论")
            description: Comments.subError
            tone: "danger"
        }

        AppCard {
            width: parent.width
            height: parentCol.implicitHeight + Theme.spaceLg * 2
            opacity: Comments.subError === "" && Comments.subParent.id !== undefined ? 1 : 0
            visible: opacity > 0
            Behavior on opacity {
                enabled: Theme.motionEnabled
                NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
            }

            Column {
                id: parentCol
                anchors.fill: parent
                anchors.margins: Theme.spaceLg
                spacing: Theme.spaceXs

                Row {
                    spacing: Theme.spaceSm
                    AppText {
                        text: Comments.subParent.user !== undefined ? Comments.subParent.user : ""
                        variant: "caption"
                    }
                    AppText {
                        text: Comments.subParent.levelName !== undefined
                              ? Comments.subParent.levelName : ""
                        variant: "caption"
                        tone: "faint"
                        visible: Comments.subParent.levelName !== undefined
                                 && Comments.subParent.levelName !== ""
                    }
                    AppText {
                        text: page.timeText(Comments.subParent.addTime)
                        variant: "caption"
                        tone: "faint"
                        visible: page.timeText(Comments.subParent.addTime) !== ""
                    }
                }

                AppText {
                    width: parentCol.width
                    text: Comments.subParent.content !== undefined ? Comments.subParent.content : ""
                    wrap: true
                }

                AppListRow {
                    width: parentCol.width
                    iconName: "bookmark"
                    title: Comments.subParent.albumName !== undefined
                           && Comments.subParent.albumName !== ""
                           ? Comments.subParent.albumName
                           : qsTr("作品 %1").arg(Comments.subParent.albumId !== undefined
                                                 ? Comments.subParent.albumId : "")
                    clickable: Comments.subParent.albumId !== undefined
                               && Comments.subParent.albumId !== ""
                    onClicked: Nav.push("detail", { id: Comments.subParent.albumId })
                }
            }
        }

        SectionHeader {
            width: parent.width
            text: qsTr("回复（%1）").arg(Comments.subReplies.length)
            visible: Comments.subError === ""
        }

        Item {
            width: parent.width
            height: parent.height - y - composer.height - Theme.spaceMd

            EmptyState {
                anchors.centerIn: parent
                width: parent.width
                opacity: Comments.subError === "" && Comments.subReplies.length === 0 ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                iconName: "comment"
                title: qsTr("还没有回复")
                description: qsTr("在下面输入内容就能回复这条评论。")
            }

            ListView {
                id: list
                anchors.fill: parent
                opacity: Comments.subReplies.length > 0 ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                model: Comments.subReplies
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
                            AppText {
                                text: page.timeText(modelData.addTime)
                                variant: "caption"
                                tone: "faint"
                                visible: page.timeText(modelData.addTime) !== ""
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
            visible: Comments.subError === ""

            TextField {
                id: input
                Accessible.name: qsTr("回复内容")
                width: parent.width - sendBtn.width - Theme.spaceSm
                height: Theme.touchMin
                placeholderText: !App.loggedIn ? qsTr("登录后才能回复")
                                               : qsTr("回复 @%1…").arg(Comments.subParent.user !== undefined
                                                                       ? Comments.subParent.user : "")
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
                text: Comments.sending ? qsTr("发送中…") : qsTr("回复")
                busy: Comments.sending
                enabled: input.text.trim() !== "" && App.loggedIn
                onClicked: page.submit()
            }
        }
    }

    AppScrollBar {
        target: list
        x: list.mapToItem(page, 0, 0).x
        y: list.mapToItem(page, 0, 0).y
        width: list.width
        height: list.height
        z: 50
    }

    function submit() {
        if (Comments.sendSubReply(input.text))
            input.text = ""
    }

    Connections {
        target: Comments
        function onToast(text, tone) { Toasts.show(text, { tone: tone }) }
    }
}
