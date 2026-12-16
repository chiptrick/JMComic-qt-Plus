// 作品评论：列表 + 发送 + 回复。
//
// 点赞与删除评论**没有入口**：Python 版（src/server/req.py）里不存在对应接口，
// 旧 widget 层的 starButton / KillComment 只是本地状态与一个从未赋值的回调。
// 宁可不放按钮，也不放一个点了没反应的按钮。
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

            SkeletonCommentList {
                anchors.fill: parent
                count: 4
                withAlbum: false
                withActions: true
                visible: Comments.loading && Comments.comments.length === 0
            }

            AppBusy {
                running: page.visible && Comments.loading && Comments.comments.length === 0
                announceChanges: true
                anchors.centerIn: parent
            }

            EmptyState {
                anchors.centerIn: parent
                width: parent.width
                opacity: !Comments.loading && Comments.comments.length === 0 ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                iconName: Comments.error !== "" ? "info" : "comment"
                title: Comments.error !== "" ? qsTr("评论加载失败") : qsTr("还没有评论")
                description: Comments.error
                tone: Comments.error !== "" ? "danger" : "text"
            }

            ListView {
                id: commentList
                anchors.fill: parent
                opacity: Comments.comments.length > 0 ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                model: Comments.comments
                clip: true
                spacing: Theme.spaceSm

                // 滚到底加载下一页（之前只拉第 1 页）
                onContentYChanged: {
                    if (contentHeight > 0 && contentY + height >= contentHeight - 240)
                        Comments.loadMore()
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
                        }

                        AppText {
                            width: col.width
                            text: modelData.content
                            wrap: true
                        }

                        // 回复：走 POST /comment 的 comment_id 分支（真实接口）
                        Row {
                            spacing: Theme.spaceSm

                            AppButton {
                                text: qsTr("回复")
                                variant: "ghost"
                                iconName: "comment"
                                enabled: App.loggedIn && !Comments.sending
                                onClicked: {
                                    Comments.setReplyTarget(modelData.id, modelData.user)
                                    input.forceActiveFocus()
                                }
                            }

                            // 子评论独立页：点进去看全部回复（内联只显示前几条）
                            AppButton {
                                text: qsTr("查看 %1 条回复").arg(modelData.replies
                                                                ? modelData.replies.length : 0)
                                variant: "ghost"
                                iconName: "layers"
                                visible: modelData.replies && modelData.replies.length > 0
                                onClicked: Nav.push("subComments", { commentId: modelData.id })
                            }
                        }

                        // 子评论（/forum 的 replys）：回复成功后服务端把它挂在父评论下，
                        // 不渲染出来用户会看不到自己刚发的回复。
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
                                    readonly property var reply: modelData
                                    width: col.width
                                    spacing: 2

                                    AppText {
                                        width: parent.width
                                        text: reply.user
                                        variant: "caption"
                                        tone: "accent"
                                    }
                                    AppText {
                                        width: parent.width
                                        text: reply.content
                                        variant: "caption"
                                        tone: "dim"
                                        wrap: true
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // 加载更多的转圈：与骨架屏分开（骨架只在首屏空列表时出现）
            Item {
                width: parent.width
                height: Theme.touchMin
                anchors.bottom: parent.bottom
                opacity: Comments.loadingMore ? 1 : 0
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

        Column {
            id: composer
            width: parent.width
            spacing: Theme.spaceXs

            Row {
                width: parent.width
                spacing: Theme.spaceSm
                visible: Comments.replyToId !== ""

                AppText {
                    width: parent.width - cancelReply.width - Theme.spaceSm
                    text: qsTr("回复 @%1").arg(Comments.replyToUser)
                    variant: "caption"
                    tone: "accent"
                    anchors.verticalCenter: parent.verticalCenter
                }

                AppIconButton {
                    id: cancelReply
                    iconName: "close"
                    accessibleName: qsTr("取消回复")
                    onClicked: Comments.clearReplyTarget()
                }
            }

            Row {
                width: parent.width
                spacing: Theme.spaceSm

                TextField {
                    id: input
                    Accessible.name: qsTr("评论内容")
                    width: parent.width - sendBtn.width - Theme.spaceSm
                    height: Theme.touchMin
                    placeholderText: !App.loggedIn ? qsTr("登录后才能评论")
                                                   : (Comments.replyToId !== ""
                                                      ? qsTr("回复 @%1…").arg(Comments.replyToUser)
                                                      : qsTr("说点什么…"))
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
    }

    AppScrollBar {
        target: commentList
        x: commentList.mapToItem(page, 0, 0).x
        y: commentList.mapToItem(page, 0, 0).y
        width: commentList.width
        height: commentList.height
        z: 50
    }

    function submit() {
        // 回复目标由 Comments 在发送结束后自动清掉（成功/失败都清）
        var ok = Comments.replyToId !== "" ? Comments.sendReply(input.text, Comments.replyToId)
                                           : Comments.send(input.text)
        if (ok)
            input.text = ""
    }

    Connections {
        target: Comments
        function onToast(text, tone) { Toasts.show(text, { tone: tone }) }
    }
}
