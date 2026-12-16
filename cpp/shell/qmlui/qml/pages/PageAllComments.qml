// 全站评论：GET /forum?mode=<all|manhua|chat>&page&lang（不带 aid）。
//
// 与作品评论页的区别：这里的每条评论都带 albumId / albumName，点进去能回到对应作品；
// 没有发送框——全站评论没有"回复到哪部作品"的上下文，Python 版同样不提供发送。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "allComments"
    property string pageTitle: qsTr("全站评论")

    // 与 Python comment_widget 的 readMode 列表一致
    readonly property var modes: [
        { label: qsTr("所有"), value: "all" },
        { label: qsTr("漫画"), value: "manhua" },
        { label: qsTr("闲聊"), value: "chat" }
    ]

    function timeText(sec) {
        if (!sec || sec <= 0)
            return ""
        return Qt.formatDateTime(new Date(sec * 1000), "yyyy-MM-dd HH:mm")
    }

    Component.onCompleted: Comments.loadForum(Comments.forumMode, 1)

    Column {
        anchors.fill: parent
        anchors.margins: Theme.spaceMd
        spacing: Theme.spaceMd

        Row {
            spacing: Theme.spaceSm
            Repeater {
                model: page.modes
                delegate: AppChip {
                    required property var modelData
                    text: modelData.label
                    selected: Comments.forumMode === modelData.value
                    onClicked: Comments.loadForum(modelData.value, 1)
                }
            }
        }

        AppText {
            text: qsTr("共 %1 条").arg(Comments.forumTotal)
            tone: "dim"
            visible: Comments.forumTotal > 0
        }

        Item {
            width: parent.width
            height: parent.height - y

            SkeletonCommentList {
                anchors.fill: parent
                count: 4
                withAlbum: true
                withActions: false
                visible: Comments.forumLoading && Comments.forumComments.length === 0
            }

            AppBusy {
                running: page.visible && Comments.forumLoading
                         && Comments.forumComments.length === 0
                announceChanges: true
                anchors.centerIn: parent
            }

            EmptyState {
                anchors.centerIn: parent
                width: parent.width
                opacity: !Comments.forumLoading && Comments.forumComments.length === 0 ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                iconName: Comments.forumError !== "" ? "info" : "comment"
                title: Comments.forumError !== "" ? qsTr("评论加载失败") : qsTr("还没有评论")
                description: Comments.forumError
                tone: Comments.forumError !== "" ? "danger" : "text"
                actionText: Comments.forumError !== "" ? qsTr("重试") : ""
                onActionClicked: Comments.loadForum(Comments.forumMode, 1)
            }

            ListView {
                id: list
                anchors.fill: parent
                opacity: Comments.forumComments.length > 0 ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                model: Comments.forumComments
                clip: true
                spacing: Theme.spaceSm

                onContentYChanged: {
                    if (contentHeight > 0 && contentY + height >= contentHeight - 240)
                        Comments.loadMoreForum()
                }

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

                        AppListRow {
                            width: col.width
                            iconName: "bookmark"
                            title: modelData.albumName !== "" ? modelData.albumName
                                                              : qsTr("作品 %1").arg(modelData.albumId)
                            clickable: modelData.albumId !== ""
                            onClicked: Nav.push("detail", { id: modelData.albumId })
                        }

                        AppButton {
                            text: qsTr("查看 %1 条回复").arg(modelData.replies
                                                            ? modelData.replies.length : 0)
                            variant: "ghost"
                            iconName: "comment"
                            visible: modelData.replies && modelData.replies.length > 0
                            onClicked: Nav.push("subComments", { commentId: modelData.id })
                        }
                    }
                }
            }

            Item {
                width: parent.width
                height: Theme.touchMin
                anchors.bottom: parent.bottom
                opacity: Comments.forumLoadingMore ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                AppBusy {
                    running: true
                    anchors.centerIn: parent
                }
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

    Connections {
        target: Comments
        function onToast(text, tone) { Toasts.show(text, { tone: tone }) }
    }
}
