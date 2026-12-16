// 作品详情：封面 / 标题 / 作者 / 标签 / 简介 + 章节网格 + 下载与收藏动作。
//
// 相对旧层的改动：
//   * 章节支持「自选多选」下载（旧层只有 本话 / 最新 5 话 / 全部 三档预设）；
//   * 入队后不再强制跳转到下载页，只给一条带「查看」动作的 Toast。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "detail"
    property string pageTitle: Detail.title !== "" ? Detail.title : qsTr("作品详情")

    property bool selecting: false
    property var selected: ({})

    // 窄屏（<600dp）单列布局：封面在上、信息在下；宽屏保持左右两栏
    readonly property bool narrow: width < 600
    readonly property int coverWidth: Math.round(120 * Theme.fontScale)
    readonly property int coverHeight: Math.round(160 * Theme.fontScale)

    Component.onCompleted: {
        if (params && params.id)
            Detail.open(params.id)
        if (params && params.openDownload)
            downloadSheet.open()
    }

    readonly property int selectedCount: Object.keys(selected).length

    // 回归套件（api-parity-ui）用的无网络入口：只打开「收藏到」弹层。
    function openFavoriteSheetForTest(id) {
        favFolderSheet.albumId = id
        favFolderSheet.open()
        return favFolderSheet.visible
    }
    function closeFavoriteSheetForTest() {
        favFolderSheet.close()
    }

    // ---------------------------------------------------------------- 主体
    Flickable {
        id: flick
        objectName: "detailFlick"
        anchors.fill: parent
        contentHeight: body.implicitHeight + Theme.spaceXxl
        clip: true

        Column {
            id: body
            objectName: "detailBody"
            width: flick.width
            spacing: Theme.spaceMd

            // 用 Flow 而不是 Row：窄屏下信息列整宽放不下，会自动换到封面下面一行，
            // 不需要为两种布局各写一份。
            Flow {
                x: Theme.spaceMd
                width: parent.width - Theme.spaceMd * 2
                spacing: Theme.spaceLg

                Rectangle {
                    width: page.coverWidth
                    height: page.coverHeight
                    radius: Theme.radiusMd
                    color: Theme.surfaceAlt
                    clip: true

                    Image {
                        anchors.fill: parent
                        source: Detail.coverSource
                        fillMode: Image.PreserveAspectCrop
                        asynchronous: true
                    }
                }

                Column {
                    width: page.narrow ? parent.width
                                       : parent.width - page.coverWidth - Theme.spaceLg
                    spacing: Theme.spaceXs

                    AppText {
                        width: parent.width
                        text: Detail.title
                        variant: "title"
                        wrap: true
                    }
                    AppText {
                        width: parent.width
                        text: Detail.author
                        tone: "dim"
                        visible: Detail.author !== ""
                    }

                    Flow {
                        width: parent.width
                        spacing: Theme.spaceXs
                        visible: Detail.tags.length > 0

                        Repeater {
                            model: Detail.tags
                            delegate: AppChip {
                                required property string modelData
                                text: modelData
                                onClicked: Nav.push("search", { keyword: modelData })
                            }
                        }
                    }

                    // 扩展信息：/album 的 likes / total_views / comment_total / price
                    Flow {
                        width: parent.width
                        spacing: Theme.spaceSm
                        visible: Detail.likes > 0 || Detail.views > 0
                                 || Detail.commentTotal > 0 || Detail.price > 0

                        AppText {
                            text: qsTr("点赞 %1").arg(Detail.likes)
                            variant: "caption"
                            tone: "dim"
                        }
                        AppText {
                            text: qsTr("浏览 %1").arg(Detail.views)
                            variant: "caption"
                            tone: "dim"
                        }
                        AppText {
                            text: qsTr("评论 %1").arg(Detail.commentTotal)
                            variant: "caption"
                            tone: "dim"
                        }
                        AppText {
                            text: Detail.price > 0 ? qsTr("Jcoin %1").arg(Detail.price)
                                                   : qsTr("免费")
                            variant: "caption"
                            tone: "dim"
                        }
                        AppText {
                            text: qsTr("已购买")
                            variant: "caption"
                            tone: "accent"
                            visible: Detail.purchased
                        }
                        AppText {
                            text: qsTr("已赞")
                            variant: "caption"
                            tone: "accent"
                            visible: Detail.liked
                        }
                    }

                    Flow {
                        width: parent.width
                        spacing: Theme.spaceXs
                        visible: Detail.works.length > 0 || Detail.actors.length > 0

                        Repeater {
                            model: Detail.works
                            delegate: AppChip {
                                required property string modelData
                                text: modelData
                                onClicked: Nav.push("search", { keyword: modelData })
                            }
                        }
                        Repeater {
                            model: Detail.actors
                            delegate: AppChip {
                                required property string modelData
                                text: modelData
                                onClicked: Nav.push("search", { keyword: modelData })
                            }
                        }
                    }

                    Flow {
                        width: parent.width
                        spacing: Theme.spaceSm

                        AppButton {
                            text: qsTr("收藏")
                            iconName: "heart"
                            variant: "secondary"
                            onClicked: {
                                if (Detail.albumId === "")
                                    return
                                // 有收藏夹时先选收藏夹（上游 2.7.15 add_favorite_album
                                // 的 folder_id 语义）；没有就直接收藏到默认。
                                if (Library.folders.length > 0) {
                                    favFolderSheet.albumId = Detail.albumId
                                    favFolderSheet.open()
                                } else {
                                    ComicActions.addFavorite(Detail.albumId)
                                }
                            }
                        }

                        AppButton {
                            text: Library.isLocalFavorite(Detail.albumId) ? qsTr("已本地收藏")
                                                                          : qsTr("本地收藏")
                            iconName: "bookmark"
                            variant: "secondary"
                            enabled: Detail.albumId !== ""
                            onClicked: {
                                if (Library.isLocalFavorite(Detail.albumId))
                                    Library.removeLocalFavorite(Detail.albumId)
                                else
                                    Library.addLocalFavorite(Detail.albumId, Detail.title,
                                                             Detail.author, Detail.coverSource,
                                                             "", "")
                            }
                        }

                        AppButton {
                            text: page.selecting ? qsTr("取消选择") : qsTr("选择章节")
                            variant: "ghost"
                            onClicked: {
                                page.selecting = !page.selecting
                                page.selected = ({})
                            }
                        }

                        AppButton {
                            text: Detail.buying ? qsTr("购买中…") : qsTr("购买")
                            variant: "secondary"
                            visible: Detail.price > 0 && !Detail.purchased
                            enabled: !Detail.buying && Detail.albumId !== ""
                            onClicked: buyConfirm.open()
                        }

                        AppButton {
                            text: qsTr("清缓存")
                            variant: "ghost"
                            enabled: Detail.chapters.length > 0
                            onClicked: cacheConfirm.open()
                        }
                    }
                }
            }

            AppText {
                objectName: "detailDescription"
                x: Theme.spaceMd
                width: parent.width - Theme.spaceMd * 2
                text: Detail.description
                tone: "dim"
                wrap: true
                visible: Detail.description !== ""
            }

            SectionHeader {
                objectName: "detailChapterHeader"
                width: parent.width
                text: qsTr("章节（%1）").arg(Detail.chapters.length)
                actionText: page.selecting ? qsTr("全选") : ""
                onActionClicked: {
                    var all = {}
                    for (var i = 0; i < Detail.chapters.length; ++i)
                        all[Detail.chapters[i].id] = true
                    page.selected = all
                }
            }

            // 章节网格 + 它的滚动条必须包在一个普通 Item 里：滚动条用了
            // anchors.fill，直接放在 Column 里会让 Qt 报
            // "Cannot specify ... anchors for items inside Column. Column will not function"，
            // 整个 Column 从此不再排版——章节网格与操作按钮就会盖在详情正文上
            // （只在章节多到网格可滚、滚动条可见时触发，所以单章节作品看不出来）。
            Item {
                objectName: "chapterBox"
                width: parent.width
                height: Math.min(chapterGrid.contentHeight, 420)

                GridView {
                    id: chapterGrid
                    objectName: "chapterGrid"
                    anchors.fill: parent
                    model: Detail.chapters
                    clip: true
                    interactive: contentHeight > height
                    cellWidth: Math.floor(width / Math.max(2, Math.floor(width / 140)))
                    cellHeight: Theme.touchMin + Theme.spaceXs

                delegate: Item {
                    required property var modelData
                    required property int index
                    width: chapterGrid.cellWidth
                    height: chapterGrid.cellHeight

                    readonly property bool isSelected: page.selected[modelData.id] === true

                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: 2
                        radius: Theme.radiusSm
                        color: isSelected ? Theme.accentSoft : Theme.surface
                        border.width: 1
                        border.color: isSelected ? Theme.accent : Theme.divider
                    }

                    AppText {
                        objectName: "chapterTitle"
                        anchors.centerIn: parent
                        width: parent.width - Theme.spaceMd
                        // 显示名由 ComicFacts::ChapterTitle 统一生成（接口 name 常为空，
                        // 直接渲染会让卡片一片空白）；这里只做「没有 title 就退回 name」。
                        text: modelData.title !== undefined ? modelData.title
                                                            : modelData.name
                        horizontalAlignment: Text.AlignHCenter
                        tone: isSelected ? "accent" : "text"
                    }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            if (page.selecting) {
                                var s = page.selected
                                if (s[modelData.id])
                                    delete s[modelData.id]
                                else
                                    s[modelData.id] = true
                                page.selected = s
                            } else {
                                Nav.push("reader", { chapterId: modelData.id,
                                          label: modelData.title !== undefined ? modelData.title
                                                                               : modelData.name,
                                          albumId: Detail.albumId, albumTitle: Detail.title })
                            }
                        }
                    }
                }
                }

                AppScrollBar {
                    objectName: "chapterScrollBar"
                    anchors.fill: chapterGrid
                    target: chapterGrid
                    horizontal: false
                }
            }


            Flow {
                objectName: "detailActions"
                x: Theme.spaceMd
                width: parent.width - Theme.spaceMd * 2
                spacing: Theme.spaceSm

                AppButton {
                    text: qsTr("开始阅读")
                    iconName: "play"
                    enabled: Detail.chapters.length > 0
                    onClicked: {
                        var first = Detail.chapters[0]
                        Nav.push("reader", { chapterId: first.id,
                                      label: first.title !== undefined ? first.title : first.name,
                                      albumId: Detail.albumId, albumTitle: Detail.title })
                    }
                }

                AppButton {
                    text: qsTr("下载…")
                    iconName: "download"
                    variant: "secondary"
                    enabled: Detail.chapters.length > 0
                    onClicked: downloadSheet.open()
                }

                AppButton {
                    text: qsTr("评论")
                    iconName: "comment"
                    variant: "ghost"
                    onClicked: Nav.push("comments", { id: Detail.albumId })
                }
            }
        }
    }

    // 选择模式下的批量下载条
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: Theme.touchMin + Theme.spaceMd
        color: Theme.overlay
        border.width: 1
        border.color: Theme.divider
        opacity: page.selecting ? 1 : 0
        visible: opacity > 0
        Behavior on opacity {
            enabled: Theme.motionEnabled
            NumberAnimation { duration: Theme.durationBase; easing.type: Easing.OutCubic }
        }

        Row {
            anchors.centerIn: parent
            spacing: Theme.spaceMd

            AppText {
                text: qsTr("已选 %1 话").arg(page.selectedCount)
                anchors.verticalCenter: parent.verticalCenter
            }

            AppButton {
                text: qsTr("下载所选")
                enabled: page.selectedCount > 0
                onClicked: {
                    var list = []
                    for (var i = 0; i < Detail.chapters.length; ++i) {
                        if (page.selected[Detail.chapters[i].id])
                            list.push(Detail.chapters[i])
                    }
                    Detail.download(list)
                    page.selecting = false
                    page.selected = ({})
                }
            }
        }
    }

    // ---------------------------------------------------------------- 下载面板
    Dialog {
        enter: AppPopupEnter {}
        exit: AppPopupExit {}
        id: downloadSheet
        modal: true
        anchors.centerIn: Overlay.overlay
        width: Math.min(380, page.width - Theme.spaceXxl)
        standardButtons: Dialog.NoButton

        background: Rectangle {
            radius: Theme.radiusLg
            color: Theme.overlay
            border.width: 1
            border.color: Theme.divider
        }

        contentItem: Column {
            spacing: Theme.spaceSm

            AppText { text: qsTr("下载"); variant: "subtitle" }

            AppButton {
                width: parent.width
                text: qsTr("下载全部（%1 话）").arg(Detail.chapters.length)
                onClicked: { Detail.downloadAll(); downloadSheet.close() }
            }
            AppButton {
                width: parent.width
                text: qsTr("下载最新 5 话")
                variant: "secondary"
                onClicked: { Detail.downloadLatest(5); downloadSheet.close() }
            }
            AppButton {
                width: parent.width
                text: qsTr("自己选择章节")
                variant: "secondary"
                onClicked: {
                    downloadSheet.close()
                    page.selecting = true
                    page.selected = ({})
                }
            }
            AppButton {
                width: parent.width
                text: qsTr("取消")
                variant: "ghost"
                onClicked: downloadSheet.close()
            }
        }
    }

    // ---------------------------------------------------------------- 收藏到指定收藏夹
    Dialog {
        enter: AppPopupEnter {}
        exit: AppPopupExit {}
        id: favFolderSheet
        property string albumId: ""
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
            spacing: Theme.spaceSm

            AppText {
                width: parent.width
                text: qsTr("收藏到")
                variant: "subtitle"
            }

            AppButton {
                width: parent.width
                text: qsTr("默认收藏（全部）")
                iconName: "heart"
                onClicked: {
                    ComicActions.addFavorite(favFolderSheet.albumId)
                    favFolderSheet.close()
                }
            }

            Repeater {
                id: favFolderRepeater
                model: Library.folders
                delegate: AppButton {
                    required property var modelData
                    width: parent.width
                    text: modelData.name
                    iconName: "folder"
                    variant: "secondary"
                    onClicked: {
                        ComicActions.addFavorite(favFolderSheet.albumId, modelData.id)
                        favFolderSheet.close()
                    }
                }
            }

            AppButton {
                width: parent.width
                text: qsTr("取消")
                variant: "ghost"
                onClicked: favFolderSheet.close()
            }
        }
    }

    // ---------------------------------------------------------------- 状态
    Item {
        anchors.fill: parent
        opacity: Detail.loading ? 1 : 0
        visible: opacity > 0
        property bool regressIgnore: true
        Behavior on opacity {
            enabled: Theme.motionEnabled
            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
        }

        Item {
            anchors.fill: parent
            clip: true

            Column {
                width: parent.width
                spacing: Theme.spaceMd

                Flow {
                    x: Theme.spaceMd
                    width: parent.width - Theme.spaceMd * 2
                    spacing: Theme.spaceLg

                    Skeleton {
                        width: page.coverWidth
                        height: page.coverHeight
                        radius: Theme.radiusMd
                    }

                    Column {
                        width: page.narrow ? parent.width
                                           : parent.width - page.coverWidth - Theme.spaceLg
                        spacing: Theme.spaceSm

                        Skeleton {
                            width: Math.min(parent.width, Math.round(220 * Theme.fontScale))
                            height: Theme.fontTitle
                        }
                        Skeleton {
                            width: Math.round(96 * Theme.fontScale)
                            height: Theme.fontBody
                        }
                        Flow {
                            width: parent.width
                            spacing: Theme.spaceXs
                            Repeater {
                                model: 3
                                delegate: Skeleton {
                                    width: Math.round(68 * Theme.fontScale)
                                    height: Theme.touchMin - 8
                                    radius: Theme.radiusSm
                                }
                            }
                        }
                        Flow {
                            width: parent.width
                            spacing: Theme.spaceSm
                            Repeater {
                                model: 4
                                delegate: Skeleton {
                                    width: Math.round(52 * Theme.fontScale)
                                    height: Theme.fontCaption
                                }
                            }
                        }
                        Flow {
                            width: parent.width
                            spacing: Theme.spaceXs
                            Repeater {
                                model: 4
                                delegate: Skeleton {
                                    width: Math.round(88 * Theme.fontScale)
                                    height: Theme.touchMin
                                    radius: Theme.radiusMd
                                }
                            }
                        }
                    }
                }

                Column {
                    x: Theme.spaceMd
                    width: parent.width - Theme.spaceMd * 2
                    spacing: Theme.spaceXs

                    Skeleton { width: parent.width; height: Theme.fontBody }
                    Skeleton {
                        width: Math.round(parent.width * 0.72)
                        height: Theme.fontBody
                    }
                }

                Item {
                    x: Theme.spaceMd
                    width: parent.width - Theme.spaceMd * 2
                    height: Theme.touchMin

                    Skeleton {
                        width: Math.round(72 * Theme.fontScale)
                        height: Theme.fontSubtitle
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Skeleton {
                        width: Math.round(40 * Theme.fontScale)
                        height: Theme.fontBody
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }

                Flow {
                    id: chapterSkeletonFlow
                    x: Theme.spaceMd
                    width: parent.width - Theme.spaceMd * 2
                    spacing: Theme.spaceXs

                    readonly property int cols: Math.max(
                        2, Math.floor(width / Math.round(140 * Theme.fontScale)))
                    readonly property int cellW: Math.floor(
                        (width - spacing * (cols - 1)) / cols)

                    Repeater {
                        model: 8
                        delegate: Skeleton {
                            width: chapterSkeletonFlow.cellW
                            height: Theme.touchMin
                            radius: Theme.radiusSm
                        }
                    }
                }
            }
        }

        AppBusy {
            running: page.visible && Detail.loading
            announceChanges: true
            anchors.centerIn: parent
        }
    }

    EmptyState {
        anchors.centerIn: parent
        width: parent.width
        opacity: !Detail.loading && Detail.error !== "" ? 1 : 0
        visible: opacity > 0
        Behavior on opacity {
            enabled: Theme.motionEnabled
            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
        }
        iconName: "info"
        title: qsTr("作品信息加载失败")
        description: Detail.error
        tone: "danger"
        actionText: qsTr("重试")
        onActionClicked: Detail.open(page.params.id)
    }

    // 屏蔽词命中：默认盖一层「已屏蔽」，点「仍然查看」才放行（不破坏用户的屏蔽意图）
    Rectangle {
        anchors.fill: parent
        color: Theme.bg
        visible: Detail.hidden && !Detail.revealed
        z: 10

        EmptyState {
            anchors.centerIn: parent
            width: parent.width
            iconName: "info"
            title: qsTr("已按屏蔽词隐藏")
            description: qsTr("这部作品命中了你设置的屏蔽词。")
            actionText: qsTr("仍然查看")
            onActionClicked: Detail.reveal()
        }
    }

    ConfirmDialog {
        id: buyConfirm
        title: qsTr("购买本作品")
        message: qsTr("将花费 %1 Jcoin 购买《%2》，购买后即可阅读全部章节。")
                 .arg(Detail.price).arg(Detail.title)
        confirmText: qsTr("购买")
        onConfirmed: Detail.buy()
    }

    ConfirmDialog {
        id: cacheConfirm
        title: qsTr("清理本作品缓存")
        message: qsTr("将删除本作品全部章节的页缓存，下次阅读时重新下载。")
        confirmText: qsTr("清理")
        onConfirmed: Detail.clearCache()
    }

    Connections {
        target: Detail
        function onToast(text, tone) {
            Toasts.show(text, {
                tone: tone,
                actionText: qsTr("查看下载"),
                onAction: function() { Nav.push("downloads", {}) }
            })
        }
    }

    Connections {
        target: ComicActions
        function onLoginRequired() {
            Toasts.show(qsTr("请先登录"), { tone: "danger" })
            Nav.push("account", {})
        }
    }
}
