// 书架：收藏 / 本地（已下载）/ 历史。
//
// 旧层五个近义入口（「我的收藏 / 本地收藏 / 我的评论 / 本地记录 / 观看记录」）在这里
// 合并成三个语义明确的页签；「本地收藏」这个误导性入口不再存在。
//
// 多收藏夹（接口与 Python 版逐字对齐，见 jm_api.h）：
//   新建 POST /favorite_folder type=add · 删除 type=del · 移动作品 type=move
//   列表来自 GET /favorite 的 folder_list。
// 旧层那个「多收藏夹管理尚未接入」的说明性弹窗换成了真实管理面板。
// 收藏夹重命名走 POST /favorite_folder type=edit（上游 2.7.15 的
// rename_favorite_folder；2.7.7 时代确实没有，旧注释已过期）。
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "library"
    property string pageTitle: qsTr("书架")

    property int tab: 0
    readonly property var tabTitles: [qsTr("收藏"), qsTr("本地"), qsTr("观看记录"),
                                       qsTr("本地收藏"), qsTr("历史")]

    // Qt 在 Android 上没有目录 / 文件选择器：不给点不动的按钮，改成手填路径
    readonly property bool noFilePicker: Qt.platform.os === "android"

    // 本地收藏的多选模式（批量移动 / 批量移除）
    property bool localSelecting: false
    property var localSelected: ({})
    readonly property int localSelectedCount: Object.keys(localSelected).length

    // 收藏夹选项：「全部」由界面补，folder_id 传 "0"（与 Python GetFavoritesReq2 一致）
    readonly property var folderItems: {
        var list = [{ id: "0", name: qsTr("全部") }]
        for (var i = 0; i < Library.folders.length; ++i)
            list.push({ id: Library.folders[i].id, name: Library.folders[i].name })
        return list
    }

    // 本地收藏夹选项：本地没有「全部」这个服务端 folder，id 传空串
    readonly property var localFolderItems: {
        var list = [{ id: "", name: qsTr("全部") }]
        for (var i = 0; i < Library.localFolders.length; ++i)
            list.push({ id: Library.localFolders[i].id, name: Library.localFolders[i].name })
        return list
    }

    property string deleteTargetId: ""
    property string deleteTargetName: ""
    property string renameTargetId: ""
    property string renameTargetName: ""

    // 回归套件（api-parity-ui）用的无网络入口：只打开重命名弹层。
    function openRenameDialogForTest(id, name) {
        page.renameTargetId = id
        page.renameTargetName = name
        renameName.text = name
        renameDialog.open()
        return renameDialog.visible
    }
    function closeRenameDialogForTest() {
        renameDialog.close()
    }
    property string localDeleteTargetId: ""
    property string localDeleteTargetName: ""
    property string localMoveTargetId: ""

    FolderDialog {
        id: importDirDialog
        title: qsTr("选择要导入的目录")
        onAccepted: Library.importDir(Library.urlToPath(selectedFolder.toString()))
    }

    FileDialog {
        id: importZipDialog
        title: qsTr("选择要导入的 zip")
        nameFilters: [qsTr("漫画压缩包 (*.zip *.cbz)")]
        onAccepted: Library.importZip(Library.urlToPath(selectedFile.toString()))
    }

    Component.onCompleted: {
        Library.reloadLocal()
        if (App.loggedIn) {
            Library.loadFavorites()
            Library.loadWatchList()
        }
    }

    onTabChanged: {
        if (tab === 0 && App.loggedIn && Library.favorites.count === 0)
            Library.loadFavorites()
        if (tab === 2 && App.loggedIn && Library.watchList.count === 0)
            Library.loadWatchList()
        if (tab !== 3) {
            page.localSelecting = false
            page.localSelected = ({})
        }
    }
    Column {
        anchors.fill: parent
        anchors.margins: Theme.spaceMd
        spacing: Theme.spaceMd

        Flow {
            width: parent.width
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
            opacity: page.tab === 0 ? 1 : 0
            visible: opacity > 0
            Behavior on opacity {
                enabled: Theme.motionEnabled
                NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
            }
            Column {
                anchors.fill: parent
                spacing: Theme.spaceSm

                // 收藏夹切换 + 管理入口（未登录时整行不出现，避免点了没反应）
                Row {
                    width: parent.width
                    spacing: Theme.spaceSm
                    visible: App.loggedIn

                    ListView {
                        id: folderRow
                        width: parent.width - manageBtn.width - Theme.spaceSm
                        height: Theme.touchMin
                        orientation: ListView.Horizontal
                        spacing: Theme.spaceSm
                        clip: true
                        model: page.folderItems

                        delegate: AppButton {
                            required property var modelData
                            text: modelData.name
                            variant: Library.folderId === modelData.id ? "primary" : "secondary"
                            onClicked: Library.selectFolder(modelData.id)
                        }
                    }

                    AppButton {
                        id: manageBtn
                        text: qsTr("管理")
                        variant: "ghost"
                        iconName: "folder"
                        onClicked: manageSheet.open()
                    }
                }

                AppText {
                    width: parent.width
                    text: qsTr("长按作品可移动到其它收藏夹")
                    variant: "caption"
                    tone: "faint"
                    opacity: App.loggedIn && Library.favorites.count > 0 ? 1 : 0
                    visible: opacity > 0
                    Behavior on opacity {
                        enabled: Theme.motionEnabled
                        NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                    }
                }

                Item {
                    width: parent.width
                    height: parent.height - y

                    SkeletonGrid {
                        anchors.fill: parent
                        count: 8
                        visible: Library.loading && Library.favorites.count === 0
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
                        description: qsTr("登录后才能看到云端收藏。")
                        actionText: qsTr("去登录")
                        onActionClicked: Nav.push("account", {})
                    }

                    EmptyState {
                        anchors.centerIn: parent
                        width: parent.width
                        opacity: App.loggedIn && !Library.loading && Library.favorites.count === 0 ? 1 : 0
                        visible: opacity > 0
                        Behavior on opacity {
                            enabled: Theme.motionEnabled
                            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                        }
                        iconName: "heart"
                        title: qsTr("还没有收藏")
                        description: qsTr("在作品详情页点「收藏」就会出现在这里。")
                    }

                    ComicGrid {
                        anchors.fill: parent
                        opacity: App.loggedIn && Library.favorites.count > 0 ? 1 : 0
                        visible: opacity > 0
                        Behavior on opacity {
                            enabled: Theme.motionEnabled
                            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                        }
                        model: Library.favorites
                        onActivated: function(comicId) { Nav.push("detail", { id: comicId }) }
                        onLongPressed: function(comicId, gx, gy) {
                            if (!App.loggedIn)
                                return
                            moveSheet.albumId = comicId
                            moveSheet.open()
                        }
                    }

                    AppBusy {
                        running: page.visible && Library.loading
                        announceChanges: true
                        anchors.centerIn: parent
                    }
                }
            }
        }

        // ---------------------------------------------------------- 本地
        Item {
            width: parent.width
            height: parent.height - y
            opacity: page.tab === 1 ? 1 : 0
            visible: opacity > 0
            Behavior on opacity {
                enabled: Theme.motionEnabled
                NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
            }

            // 导入区：目录 / zip / 拖放。没有选择器的平台改用手填路径。
            Column {
                id: importCol
                width: parent.width
                spacing: Theme.spaceSm

                Row {
                    width: parent.width
                    spacing: Theme.spaceSm

                    AppButton {
                        text: qsTr("导入目录")
                        iconName: "folder"
                        variant: "secondary"
                        visible: !page.noFilePicker
                        onClicked: importDirDialog.open()
                    }
                    AppButton {
                        text: qsTr("导入 zip")
                        iconName: "plus"
                        variant: "secondary"
                        visible: !page.noFilePicker
                        onClicked: importZipDialog.open()
                    }
                    AppButton {
                        text: qsTr("重新扫描")
                        variant: "ghost"
                        onClicked: Library.reloadLocal()
                    }
                }

                Row {
                    width: parent.width
                    spacing: Theme.spaceSm
                    visible: page.noFilePicker

                    TextField {
                        id: importPathField
                        Accessible.name: qsTr("导入路径")
                        width: parent.width - importPathBtn.width - Theme.spaceSm
                        height: Theme.touchMin
                        placeholderText: qsTr("本地目录或 zip 的完整路径")
                        color: Theme.text
                        font.pixelSize: Theme.fontBody
                        background: Rectangle {
                            radius: Theme.radiusMd
                            color: Theme.surface
                            border.width: 1
                            border.color: importPathField.activeFocus ? Theme.accent : Theme.divider
                        }
                        onAccepted: page.importFromField()
                    }

                    AppButton {
                        id: importPathBtn
                        text: qsTr("导入")
                        enabled: importPathField.text.trim() !== ""
                        onClicked: page.importFromField()
                    }
                }

                AppText {
                    width: parent.width
                    text: qsTr("也可以把目录或 zip 直接拖到这里。")
                    variant: "caption"
                    tone: "faint"
                    wrap: true
                    visible: !page.noFilePicker
                }
            }

            Item {
                id: localBox
                width: parent.width
                height: parent.height - importCol.height - Theme.spaceSm
                anchors.top: importCol.bottom
                anchors.topMargin: Theme.spaceSm

                EmptyState {
                    anchors.centerIn: parent
                    width: parent.width
                    opacity: Library.local.length === 0 ? 1 : 0
                    visible: opacity > 0
                    Behavior on opacity {
                        enabled: Theme.motionEnabled
                        NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                    }
                    iconName: "folder"
                    title: qsTr("没有已下载的作品")
                    description: qsTr("在作品详情页点「下载」后会出现在这里；也可以用上面的入口导入。")
                }

                ListView {
                    id: localList
                    anchors.fill: parent
                    opacity: Library.local.length > 0 ? 1 : 0
                    visible: opacity > 0
                    Behavior on opacity {
                        enabled: Theme.motionEnabled
                        NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                    }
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

            // 拖放导入：drop.urls 是 file:// URL 列表，交给 Library 逐个判断目录 / zip
            DropArea {
                anchors.fill: parent
                onDropped: function(drop) {
                    if (drop.hasUrls)
                        Library.importPaths(drop.urls.map(function(u) { return u.toString() }))
                }
            }
        }

        // ---------------------------------------------------------- 观看记录（云端）
        Item {
            width: parent.width
            height: parent.height - y
            opacity: page.tab === 2 ? 1 : 0
            visible: opacity > 0
            Behavior on opacity {
                enabled: Theme.motionEnabled
                NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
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
                description: qsTr("登录后才能看到云端观看记录。")
                actionText: qsTr("去登录")
                onActionClicked: Nav.push("account", {})
            }

            EmptyState {
                anchors.centerIn: parent
                width: parent.width
                opacity: App.loggedIn && !Library.watchLoading
                         && Library.watchList.count === 0 ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                iconName: Library.watchError !== "" ? "info" : "clock"
                title: Library.watchError !== "" ? qsTr("观看记录加载失败") : qsTr("还没有观看记录")
                description: Library.watchError
                tone: Library.watchError !== "" ? "danger" : "text"
                actionText: Library.watchError !== "" ? qsTr("重试") : ""
                onActionClicked: Library.loadWatchList()
            }

            SkeletonGrid {
                anchors.fill: parent
                count: 8
                visible: App.loggedIn && Library.watchLoading && Library.watchList.count === 0
            }

            ComicGrid {
                anchors.fill: parent
                opacity: App.loggedIn && Library.watchList.count > 0 ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                model: Library.watchList
                onActivated: function(comicId) { Nav.push("detail", { id: comicId }) }
                onReachedBottom: Library.loadMoreWatchList()
            }

            AppBusy {
                running: page.visible && Library.watchLoading
                announceChanges: true
                anchors.centerIn: parent
            }
        }

        // ---------------------------------------------------------- 本地收藏（本机收藏夹）
        Item {
            width: parent.width
            height: parent.height - y
            opacity: page.tab === 3 ? 1 : 0
            visible: opacity > 0
            Behavior on opacity {
                enabled: Theme.motionEnabled
                NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
            }

            Column {
                anchors.fill: parent
                spacing: Theme.spaceSm

                Row {
                    width: parent.width
                    spacing: Theme.spaceSm

                    ListView {
                        id: localFolderRow
                        width: parent.width - localManageBtn.width - Theme.spaceSm
                        height: Theme.touchMin
                        orientation: ListView.Horizontal
                        spacing: Theme.spaceSm
                        clip: true
                        model: page.localFolderItems

                        delegate: AppButton {
                            required property var modelData
                            text: modelData.name
                            variant: Library.localFolderId === modelData.id ? "primary"
                                                                             : "secondary"
                            onClicked: Library.selectLocalFolder(modelData.id)
                        }
                    }

                    AppButton {
                        id: localManageBtn
                        text: qsTr("管理")
                        variant: "ghost"
                        iconName: "folder"
                        onClicked: localManageSheet.open()
                    }
                }

                // 多选模式：批量移动 / 批量移出（单条操作仍然保留在每一行上）
                Row {
                    width: parent.width
                    spacing: Theme.spaceSm
                    visible: Library.localFavorites.length > 0

                    AppButton {
                        text: page.localSelecting ? qsTr("取消选择") : qsTr("选择")
                        variant: "ghost"
                        onClicked: {
                            page.localSelecting = !page.localSelecting
                            page.localSelected = ({})
                        }
                    }
                    AppButton {
                        text: qsTr("移动所选（%1）").arg(page.localSelectedCount)
                        variant: "secondary"
                        visible: page.localSelecting
                        enabled: page.localSelectedCount > 0
                        onClicked: localBatchMoveSheet.open()
                    }
                    AppButton {
                        text: qsTr("移出所选（%1）").arg(page.localSelectedCount)
                        variant: "danger"
                        visible: page.localSelecting
                        enabled: page.localSelectedCount > 0
                        onClicked: localBatchRemoveConfirm.open()
                    }
                }

                Item {
                    width: parent.width
                    height: parent.height - y

                    EmptyState {
                        anchors.centerIn: parent
                        width: parent.width
                        opacity: Library.localFavorites.length === 0 ? 1 : 0
                        visible: opacity > 0
                        Behavior on opacity {
                            enabled: Theme.motionEnabled
                            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                        }
                        iconName: "heart"
                        title: qsTr("还没有本地收藏")
                        description: qsTr("在作品详情页点「本地收藏」就会出现在这里；"
                                          + "本地收藏不依赖账号，也不占云端收藏数。")
                    }

                    ListView {
                        id: localFavList
                        anchors.fill: parent
                        opacity: Library.localFavorites.length > 0 ? 1 : 0
                        visible: opacity > 0
                        Behavior on opacity {
                            enabled: Theme.motionEnabled
                            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                        }
                        model: Library.localFavorites
                        clip: true
                        spacing: Theme.spaceXs

                        delegate: AppListRow {
                            required property var modelData
                            width: ListView.view.width
                            readonly property bool isSelected: page.localSelected[modelData.id] === true
                            iconName: page.localSelecting
                                      ? (isSelected ? "check" : "plus")
                                      : "bookmark"
                            title: modelData.title !== "" ? modelData.title
                                                          : qsTr("作品 %1").arg(modelData.id)
                            subtitle: modelData.author
                            clickable: true
                            onClicked: {
                                if (page.localSelecting) {
                                    var s = page.localSelected
                                    if (s[modelData.id])
                                        delete s[modelData.id]
                                    else
                                        s[modelData.id] = true
                                    page.localSelected = s
                                } else {
                                    Nav.push("detail", { id: modelData.id })
                                }
                            }

                            AppIconButton {
                                iconName: "folder"
                                accessibleName: qsTr("移动到收藏夹")
                                visible: !page.localSelecting
                                onClicked: {
                                    page.localMoveTargetId = modelData.id
                                    localMoveSheet.open()
                                }
                            }

                            AppIconButton {
                                iconName: "trash"
                                accessibleName: qsTr("移出本地收藏")
                                iconColor: Theme.danger
                                visible: !page.localSelecting
                                onClicked: Library.removeLocalFavorite(modelData.id)
                            }
                        }
                    }
                }
            }
        }

        // ---------------------------------------------------------- 历史
        Item {
            width: parent.width
            height: parent.height - y
            opacity: page.tab === 4 ? 1 : 0
            visible: opacity > 0
            Behavior on opacity {
                enabled: Theme.motionEnabled
                NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
            }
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
                    opacity: Library.history.length === 0 ? 1 : 0
                    visible: opacity > 0
                    Behavior on opacity {
                        enabled: Theme.motionEnabled
                        NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                    }
                    iconName: "clock"
                    title: qsTr("暂无阅读记录")
                    description: qsTr("打开任意章节后，这里会按时间倒序记录。")
                }

                ListView {
                    id: historyList
                    width: parent.width
                    height: parent.height - y
                    opacity: Library.history.length > 0 ? 1 : 0
                    visible: opacity > 0
                    Behavior on opacity {
                        enabled: Theme.motionEnabled
                        NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                    }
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

    // ListView 在 Column 内，滚动条用页面级覆盖层按 mapToItem 定位，避免被 Column 布局改位。
    AppScrollBar {
        target: localList
        x: localList.mapToItem(page, 0, 0).x
        y: localList.mapToItem(page, 0, 0).y
        width: localList.width
        height: localList.height
        z: 50
    }
    AppScrollBar {
        target: historyList
        x: historyList.mapToItem(page, 0, 0).x
        y: historyList.mapToItem(page, 0, 0).y
        width: historyList.width
        height: historyList.height
        z: 50
    }

    AppScrollBar {
        target: localFavList
        x: localFavList.mapToItem(page, 0, 0).x
        y: localFavList.mapToItem(page, 0, 0).y
        width: localFavList.width
        height: localFavList.height
        z: 50
    }

    function openLocalAlbum(album) {
        localSheet.album = album
        localSheet.open()
    }

    function importFromField() {
        var p = importPathField.text.trim()
        if (p === "")
            return
        Library.importPaths([p])
    }

    function createFolder() {
        if (Library.createFolder(newName.text))
            newName.text = ""
    }

    function createLocalFolder() {
        if (Library.createLocalFolder(localNewName.text))
            localNewName.text = ""
    }

    Dialog {

        enter: AppPopupEnter {}

        exit: AppPopupExit {}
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

            // 全部阅读：把这一部的所有章节目录串成一章连续读
            AppButton {
                width: parent.width
                text: qsTr("全部阅读（%1 话）").arg(localSheet.album
                                                  ? localSheet.album.chapters.length : 0)
                enabled: localSheet.album && localSheet.album.chapters.length > 0
                onClicked: {
                    var album = localSheet.album
                    var dirs = []
                    for (var i = 0; i < album.chapters.length; ++i)
                        dirs.push({ dir: album.dir + "/" + album.chapters[i],
                                    name: album.chapters[i] })
                    localSheet.close()
                    Nav.push("reader", { localDirs: dirs, label: album.title })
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

    // ------------------------------------------------------------ 收藏夹管理
    Dialog {
        enter: AppPopupEnter {}
        exit: AppPopupExit {}
        id: manageSheet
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
            width: manageSheet.availableWidth
            spacing: Theme.spaceSm

            AppText {
                width: parent.width
                text: qsTr("管理收藏夹")
                variant: "subtitle"
            }

            Row {
                width: parent.width
                spacing: Theme.spaceSm

                TextField {
                    id: newName
                    Accessible.name: qsTr("新收藏夹名称")
                    width: parent.width - createBtn.width - Theme.spaceSm
                    height: Theme.touchMin
                    placeholderText: qsTr("新收藏夹名称")
                    color: Theme.text
                    font.pixelSize: Theme.fontBody
                    background: Rectangle {
                        radius: Theme.radiusMd
                        color: Theme.surface
                        border.width: 1
                        border.color: newName.activeFocus ? Theme.accent : Theme.divider
                    }
                    onAccepted: page.createFolder()
                }

                AppButton {
                    id: createBtn
                    text: qsTr("新建")
                    iconName: "plus"
                    busy: Library.folderBusy
                    enabled: newName.text.trim() !== "" && !Library.folderBusy
                    onClicked: page.createFolder()
                }
            }

            EmptyState {
                width: parent.width
                opacity: Library.folders.length === 0 ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                iconName: "folder"
                title: qsTr("还没有收藏夹")
                description: qsTr("在上面输入名称就能新建一个。")
            }

            ListView {
                width: parent.width
                height: Math.min(240, contentHeight)
                opacity: Library.folders.length > 0 ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                model: Library.folders
                clip: true
                spacing: Theme.spaceXs

                delegate: AppListRow {
                    required property var modelData
                    width: ListView.view.width
                    iconName: "folder"
                    title: modelData.name

                    AppIconButton {
                        iconName: "pencil"
                        accessibleName: qsTr("重命名收藏夹")
                        enabled: !Library.folderBusy
                        onClicked: {
                            page.renameTargetId = modelData.id
                            page.renameTargetName = modelData.name
                            renameName.text = modelData.name
                            renameDialog.open()
                        }
                    }

                    AppIconButton {
                        iconName: "trash"
                        accessibleName: qsTr("删除收藏夹")
                        iconColor: Theme.danger
                        enabled: !Library.folderBusy
                        onClicked: {
                            page.deleteTargetId = modelData.id
                            page.deleteTargetName = modelData.name
                            deleteConfirm.open()
                        }
                    }
                }
            }

            AppButton {
                width: parent.width
                text: qsTr("关闭")
                variant: "ghost"
                onClicked: manageSheet.close()
            }
        }
    }

    // ------------------------------------------------------------ 移动到收藏夹
    Dialog {
        enter: AppPopupEnter {}
        exit: AppPopupExit {}
        id: moveSheet
        property string albumId: ""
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
            width: moveSheet.availableWidth
            spacing: Theme.spaceSm

            AppText {
                width: parent.width
                text: qsTr("移动到收藏夹")
                variant: "subtitle"
            }

            ListView {
                width: parent.width
                height: Math.min(280, contentHeight)
                model: page.folderItems
                clip: true
                spacing: Theme.spaceXs

                delegate: AppListRow {
                    required property var modelData
                    width: ListView.view.width
                    iconName: "folder"
                    title: modelData.name
                    clickable: true
                    onClicked: {
                        moveSheet.close()
                        // 「全部」= 移出收藏夹：Python 版移动时给「全部」那一行发的
                        // folder_id 是空串，不是 "0"。
                        Library.moveToFolder(moveSheet.albumId,
                                              modelData.id === "0" ? "" : modelData.id)
                    }
                }
            }

            AppButton {
                width: parent.width
                text: qsTr("取消")
                variant: "ghost"
                onClicked: moveSheet.close()
            }
        }
    }

    // ------------------------------------------------------------ 本地收藏夹管理
    Dialog {
        enter: AppPopupEnter {}
        exit: AppPopupExit {}
        id: localManageSheet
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
            width: localManageSheet.availableWidth
            spacing: Theme.spaceSm

            AppText {
                width: parent.width
                text: qsTr("管理本地收藏夹")
                variant: "subtitle"
            }

            Row {
                width: parent.width
                spacing: Theme.spaceSm

                TextField {
                    id: localNewName
                    Accessible.name: qsTr("新收藏夹名称")
                    width: parent.width - localCreateBtn.width - Theme.spaceSm
                    height: Theme.touchMin
                    placeholderText: qsTr("新收藏夹名称")
                    color: Theme.text
                    font.pixelSize: Theme.fontBody
                    background: Rectangle {
                        radius: Theme.radiusMd
                        color: Theme.surface
                        border.width: 1
                        border.color: localNewName.activeFocus ? Theme.accent : Theme.divider
                    }
                    onAccepted: page.createLocalFolder()
                }

                AppButton {
                    id: localCreateBtn
                    text: qsTr("新建")
                    iconName: "plus"
                    enabled: localNewName.text.trim() !== ""
                    onClicked: page.createLocalFolder()
                }
            }

            EmptyState {
                width: parent.width
                opacity: Library.localFolders.length === 0 ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                iconName: "folder"
                title: qsTr("还没有本地收藏夹")
                description: qsTr("在上面输入名称就能新建一个。")
            }

            ListView {
                width: parent.width
                height: Math.min(240, contentHeight)
                opacity: Library.localFolders.length > 0 ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                model: Library.localFolders
                clip: true
                spacing: Theme.spaceXs

                delegate: AppListRow {
                    required property var modelData
                    width: ListView.view.width
                    iconName: "folder"
                    title: modelData.name

                    AppIconButton {
                        iconName: "trash"
                        accessibleName: qsTr("删除收藏夹")
                        iconColor: Theme.danger
                        onClicked: {
                            page.localDeleteTargetId = modelData.id
                            page.localDeleteTargetName = modelData.name
                            localDeleteConfirm.open()
                        }
                    }
                }
            }

            AppButton {
                width: parent.width
                text: qsTr("关闭")
                variant: "ghost"
                onClicked: localManageSheet.close()
            }
        }
    }

    // ------------------------------------------------------------ 移动本地收藏
    Dialog {
        enter: AppPopupEnter {}
        exit: AppPopupExit {}
        id: localMoveSheet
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
            width: localMoveSheet.availableWidth
            spacing: Theme.spaceSm

            AppText {
                width: parent.width
                text: qsTr("移动到收藏夹")
                variant: "subtitle"
            }

            ListView {
                width: parent.width
                height: Math.min(280, contentHeight)
                model: page.localFolderItems
                clip: true
                spacing: Theme.spaceXs

                delegate: AppListRow {
                    required property var modelData
                    width: ListView.view.width
                    iconName: "folder"
                    title: modelData.name
                    clickable: true
                    onClicked: {
                        localMoveSheet.close()
                        Library.moveLocalFavorite(page.localMoveTargetId, modelData.id)
                    }
                }
            }

            AppButton {
                width: parent.width
                text: qsTr("取消")
                variant: "ghost"
                onClicked: localMoveSheet.close()
            }
        }
    }

    // ------------------------------------------------------------ 批量移动本地收藏
    Dialog {
        enter: AppPopupEnter {}
        exit: AppPopupExit {}
        id: localBatchMoveSheet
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
            width: localBatchMoveSheet.availableWidth
            spacing: Theme.spaceSm

            AppText {
                width: parent.width
                text: qsTr("把所选 %1 本移动到").arg(page.localSelectedCount)
                variant: "subtitle"
            }

            ListView {
                width: parent.width
                height: Math.min(280, contentHeight)
                model: page.localFolderItems
                clip: true
                spacing: Theme.spaceXs

                delegate: AppListRow {
                    required property var modelData
                    width: ListView.view.width
                    iconName: "folder"
                    title: modelData.name
                    clickable: true
                    onClicked: {
                        localBatchMoveSheet.close()
                        Library.moveLocalFavorites(Object.keys(page.localSelected), modelData.id)
                        page.localSelected = ({})
                        page.localSelecting = false
                    }
                }
            }

            AppButton {
                width: parent.width
                text: qsTr("取消")
                variant: "ghost"
                onClicked: localBatchMoveSheet.close()
            }
        }
    }

    ConfirmDialog {
        id: localBatchRemoveConfirm
        title: qsTr("移出本地收藏")
        message: qsTr("将把所选 %1 本移出本地收藏，此操作无法撤销。")
                 .arg(page.localSelectedCount)
        confirmText: qsTr("移出")
        danger: true
        onConfirmed: {
            Library.removeLocalFavorites(Object.keys(page.localSelected))
            page.localSelected = ({})
            page.localSelecting = false
        }
    }

    ConfirmDialog {
        id: localDeleteConfirm
        title: qsTr("删除本地收藏夹")
        message: qsTr("将删除本地收藏夹「%1」，其中的作品会回到「全部」。此操作无法撤销。")
                 .arg(page.localDeleteTargetName)
        confirmText: qsTr("删除")
        danger: true
        onConfirmed: Library.deleteLocalFolder(page.localDeleteTargetId)
    }

    Dialog {
        enter: AppPopupEnter {}
        exit: AppPopupExit {}
        id: renameDialog
        modal: true
        anchors.centerIn: Overlay.overlay
        width: Math.min(360, page.width - Theme.spaceXxl)
        standardButtons: Dialog.NoButton

        background: Rectangle {
            radius: Theme.radiusLg
            color: Theme.overlay
            border.width: 1
            border.color: Theme.divider
        }

        contentItem: Column {
            width: renameDialog.availableWidth
            spacing: Theme.spaceSm

            AppText {
                width: parent.width
                text: qsTr("重命名收藏夹")
                variant: "subtitle"
            }

            TextField {
                id: renameName
                Accessible.name: qsTr("收藏夹新名称")
                width: parent.width
                height: Theme.touchMin
                placeholderText: qsTr("收藏夹新名称")
                color: Theme.text
                font.pixelSize: Theme.fontBody
                background: Rectangle {
                    radius: Theme.radiusMd
                    color: Theme.surface
                    border.width: 1
                    border.color: renameName.activeFocus ? Theme.accent : Theme.divider
                }
                onAccepted: {
                    if (renameName.text.trim() !== ""
                        && Library.renameFolder(page.renameTargetId, renameName.text))
                        renameDialog.close()
                }
            }

            Row {
                width: parent.width
                spacing: Theme.spaceSm

                AppButton {
                    id: renameConfirmBtn
                    width: (parent.width - Theme.spaceSm) / 2
                    text: qsTr("保存")
                    busy: Library.folderBusy
                    enabled: renameName.text.trim() !== "" && !Library.folderBusy
                    onClicked: {
                        if (Library.renameFolder(page.renameTargetId, renameName.text))
                            renameDialog.close()
                    }
                }

                AppButton {
                    width: (parent.width - Theme.spaceSm) / 2
                    text: qsTr("取消")
                    variant: "ghost"
                    onClicked: renameDialog.close()
                }
            }
        }
    }

    ConfirmDialog {
        id: deleteConfirm
        title: qsTr("删除收藏夹")
        message: qsTr("将删除收藏夹「%1」，其中的作品会回到「全部」。此操作无法撤销。")
                 .arg(page.deleteTargetName)
        confirmText: qsTr("删除")
        danger: true
        onConfirmed: Library.deleteFolder(page.deleteTargetId)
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

    Connections {
        target: Library
        function onToast(text, tone) { Toasts.show(text, { tone: tone }) }
    }
}
