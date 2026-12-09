// 书架：收藏 / 本地（已下载）/ 历史。
//
// 旧层五个近义入口（「我的收藏 / 本地收藏 / 我的评论 / 本地记录 / 观看记录」）在这里
// 合并成三个语义明确的页签；「本地收藏」这个误导性入口不再存在。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "library"
    property string pageTitle: qsTr("书架")

    property int tab: 0
    readonly property var tabTitles: [qsTr("收藏"), qsTr("本地"), qsTr("历史")]

    Component.onCompleted: {
        Library.reloadLocal()
        if (App.loggedIn)
            Library.loadFavorites()
    }

    onTabChanged: {
        if (tab === 0 && App.loggedIn && Library.favorites.count === 0)
            Library.loadFavorites()
    }

    Column {
        anchors.fill: parent
        anchors.margins: Theme.spaceMd
        spacing: Theme.spaceMd

        Row {
            spacing: Theme.spaceSm
            Repeater {
                model: page.tabTitles
                delegate: AppChip {
                    required property int index
                    required property string modelData
                    text: modelData
                    selected: page.tab === index
                    onClicked: page.tab = index
                }
            }
        }

        // ---------------------------------------------------------- 收藏
        Item {
            width: parent.width
            height: parent.height - y
            visible: page.tab === 0

            EmptyState {
                anchors.centerIn: parent
                width: parent.width
                visible: !App.loggedIn
                iconName: "user"
                title: qsTr("未登录")
                description: qsTr("登录后才能看到云端收藏。")
                actionText: qsTr("去登录")
                onActionClicked: Nav.push("account", {})
            }

            EmptyState {
                anchors.centerIn: parent
                width: parent.width
                visible: App.loggedIn && !Library.loading && Library.favorites.count === 0
                iconName: "heart"
                title: qsTr("还没有收藏")
                description: qsTr("在作品详情页点「收藏」就会出现在这里。")
            }

            ComicGrid {
                anchors.fill: parent
                visible: App.loggedIn && Library.favorites.count > 0
                model: Library.favorites
                onActivated: function(comicId) { Nav.push("detail", { id: comicId }) }
            }

            BusyIndicator {
                anchors.centerIn: parent
                running: Library.loading
                visible: Library.loading
            }
        }

        // ---------------------------------------------------------- 本地
        Item {
            width: parent.width
            height: parent.height - y
            visible: page.tab === 1

            EmptyState {
                anchors.centerIn: parent
                width: parent.width
                visible: Library.local.length === 0
                iconName: "folder"
                title: qsTr("没有已下载的作品")
                description: qsTr("在作品详情页点「下载」后会出现在这里。")
            }

            ListView {
                anchors.fill: parent
                visible: Library.local.length > 0
                model: Library.local
                clip: true
                spacing: Theme.spaceXs

                delegate: AppListRow {
                    required property var modelData
                    width: ListView.view.width
                    iconName: "folder"
                    title: modelData.title
                    subtitle: qsTr("%1 话").arg(modelData.chapters.length)
                    clickable: true
                    onClicked: page.openLocalAlbum(modelData)
                }
            }
        }

        // ---------------------------------------------------------- 历史
        Item {
            width: parent.width
            height: parent.height - y
            visible: page.tab === 2

            Column {
                anchors.fill: parent
                spacing: Theme.spaceSm

                SectionHeader {
                    width: parent.width
                    text: qsTr("阅读记录")
                    actionText: Library.history.length > 0 ? qsTr("清空") : ""
                    onActionClicked: clearConfirm.open()
                }

                EmptyState {
                    width: parent.width
                    visible: Library.history.length === 0
                    iconName: "clock"
                    title: qsTr("暂无阅读记录")
                    description: qsTr("打开任意章节后，这里会按时间倒序记录。")
                }

                ListView {
                    width: parent.width
                    height: parent.height - y
                    visible: Library.history.length > 0
                    model: Library.history
                    clip: true
                    spacing: Theme.spaceXs

                    delegate: AppListRow {
                        required property var modelData
                        width: ListView.view.width
                        iconName: "clock"
                        title: modelData.albumTitle !== "" ? modelData.albumTitle
                                                           : modelData.chapterName
                        subtitle: modelData.chapterName
                        clickable: true
                        onClicked: {
                            if (modelData.albumId !== "")
                                Nav.push("detail", { id: modelData.albumId })
                        }
                    }
                }
            }
        }
    }

    function openLocalAlbum(album) {
        localSheet.album = album
        localSheet.open()
    }

    Dialog {
        id: localSheet
        property var album: null
        modal: true
        anchors.centerIn: Overlay.overlay
        width: Math.min(420, page.width - Theme.spaceXxl)
        standardButtons: Dialog.NoButton

        background: Rectangle {
            radius: Theme.radiusLg
            color: Theme.overlay
            border.width: 1
            border.color: Theme.divider
        }

        contentItem: Column {
            spacing: Theme.spaceSm

            AppText {
                text: localSheet.album ? localSheet.album.title : ""
                variant: "subtitle"
            }

            ListView {
                width: parent.width
                height: Math.min(320, contentHeight)
                model: localSheet.album ? localSheet.album.chapters : []
                clip: true
                spacing: Theme.spaceXs

                delegate: AppListRow {
                    required property string modelData
                    width: ListView.view.width
                    title: modelData
                    iconName: "play"
                    clickable: true
                    onClicked: {
                        var dir = localSheet.album.dir + "/" + modelData
                        localSheet.close()
                        Nav.push("reader", { localDir: dir, label: modelData })
                    }
                }
            }

            AppButton {
                width: parent.width
                text: qsTr("关闭")
                variant: "ghost"
                onClicked: localSheet.close()
            }
        }
    }

    ConfirmDialog {
        id: clearConfirm
        title: qsTr("清空历史")
        message: qsTr("将删除全部本地阅读记录，且无法恢复。")
        confirmText: qsTr("清空")
        danger: true
        onConfirmed: {
            Library.clearHistory()
            Toasts.show(qsTr("历史已清空"), {})
        }
    }
}
