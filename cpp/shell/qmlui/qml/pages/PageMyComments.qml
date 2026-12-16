// 我的评论：本人在全站发过的评论，点一条可回到对应作品。
//
// 接口 GET /forum?mode=undefined&uid=<uid>&page=N（Python GetMyCommentReq2）。
// 服务端没有「删除自己的评论」与「点赞」接口，因此这里不放这两个按钮。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "myComments"
    property string pageTitle: qsTr("我的评论")

    Component.onCompleted: MyComments.load()

    // 秒级时间戳 → 本地日期时间；0（服务端没给）时返回空串
    function timeText(sec) {
        if (!sec || sec <= 0)
            return ""
        return Qt.formatDateTime(new Date(sec * 1000), "yyyy-MM-dd HH:mm")
    }

    Column {
        anchors.fill: parent
        anchors.margins: Theme.spaceMd
        spacing: Theme.spaceMd

        AppText {
            text: qsTr("共 %1 条").arg(MyComments.total)
            tone: "dim"
            visible: MyComments.total > 0
        }

        Item {
            width: parent.width
            height: parent.height - y

            SkeletonCommentList {
                anchors.fill: parent
                count: 4
                withAlbum: true
                withActions: false
                visible: MyComments.loading && MyComments.comments.length === 0
            }

            AppBusy {
                running: page.visible && MyComments.loading && MyComments.comments.length === 0
                announceChanges: true
                anchors.centerIn: parent
            }

            EmptyState {
                anchors.centerIn: parent
                width: parent.width
                opacity: !App.loggedIn ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                iconName: "user"
                title: qsTr("未登录")
                description: qsTr("登录后才能看到你发过的评论。")
                actionText: qsTr("去登录")
                onActionClicked: Nav.push("account", {})
            }

            EmptyState {
                anchors.centerIn: parent
                width: parent.width
                opacity: App.loggedIn && !MyComments.loading
                         && MyComments.comments.length === 0 ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                iconName: MyComments.error !== "" ? "info" : "comment"
                title: MyComments.error !== "" ? qsTr("评论加载失败") : qsTr("还没有发过评论")
                description: MyComments.error
                tone: MyComments.error !== "" ? "danger" : "text"
                actionText: MyComments.error !== "" ? qsTr("重试") : ""
                onActionClicked: MyComments.load()
            }

            ListView {
                id: list
                anchors.fill: parent
                opacity: MyComments.comments.length > 0 ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                model: MyComments.comments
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

                        // 关联作品：服务端带 AID / name，点进去回到那部作品
                        AppListRow {
                            width: col.width
                            iconName: "bookmark"
                            title: modelData.albumName !== "" ? modelData.albumName
                                                              : qsTr("作品 %1").arg(modelData.albumId)
                            clickable: modelData.albumId !== ""
                            onClicked: Nav.push("detail", { id: modelData.albumId })
                        }

                        Column {
                            width: col.width
                            spacing: Theme.spaceXs
                            visible: modelData.replies && modelData.replies.length > 0

                            Rectangle {
                                width: parent.width
                                height: 1
                                color: Theme.divider
                            }

                            Repeater {
                                model: modelData.replies ? modelData.replies : []
                                delegate: Column {
                                    required property var modelData
                                    width: col.width
                                    spacing: 2

                                    AppText {
                                        width: parent.width
                                        text: modelData.user
                                        variant: "caption"
                                        tone: "accent"
                                    }
                                    AppText {
                                        width: parent.width
                                        text: modelData.content
                                        variant: "caption"
                                        tone: "dim"
                                        wrap: true
                                    }
                                }
                            }
                        }
                    }
                }

                onContentYChanged: {
                    if (contentHeight > 0 && contentY + height >= contentHeight - 240)
                        MyComments.loadMore()
                }
            }

            Item {
                width: parent.width
                height: Theme.touchMin
                anchors.bottom: parent.bottom
                opacity: MyComments.loadingMore ? 1 : 0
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
}
