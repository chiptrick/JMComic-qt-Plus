// 搜索：关键词 + 排序 + 分页 + 常驻的最近搜索。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "search"
    property string pageTitle: qsTr("搜索")

    Component.onCompleted: {
        if (params && params.keyword) {
            field.text = params.keyword
            Search.search(params.keyword)
        }
        if (params && params.autoFocus)
            field.forceActiveFocus()
    }

    Column {
        anchors.fill: parent
        anchors.margins: Theme.spaceMd
        spacing: Theme.spaceMd

        AppSearchField {
            id: field
            width: parent.width
            placeholder: qsTr("搜索作品 / 作者 / 标签")
            autoFocusOnShow: page.params && page.params.autoFocus === true
            onSubmitted: function(text) { Search.search(text) }
            onCleared: Search.search("")
        }

        Row {
            spacing: Theme.spaceSm
            visible: Search.results.count > 0 || Search.query !== ""

            AppChip {
                text: qsTr("最新")
                selected: Search.order === "mr"
                onClicked: { Search.order = "mr"; Search.search(Search.query) }
            }
            AppChip {
                text: qsTr("最多点击")
                selected: Search.order === "mv"
                onClicked: { Search.order = "mv"; Search.search(Search.query) }
            }
            AppChip {
                text: qsTr("最多收藏")
                selected: Search.order === "tf"
                onClicked: { Search.order = "tf"; Search.search(Search.query) }
            }

            Item { width: Theme.spaceSm; height: 1 }

            AppText {
                text: qsTr("共 %1 个结果").arg(Search.total)
                variant: "caption"
                tone: "dim"
                anchors.verticalCenter: parent.verticalCenter
            }
        }

        // 最近搜索：常驻（已取证的行为），点击直接搜
        Column {
            width: parent.width
            spacing: Theme.spaceSm
            opacity: Search.results.count === 0 && !Search.loading ? 1 : 0
            visible: opacity > 0
            Behavior on opacity {
                enabled: Theme.motionEnabled
                NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
            }
            SectionHeader {
                width: parent.width
                text: qsTr("最近搜索")
                actionText: Search.history.length > 0 ? qsTr("清空") : ""
                onActionClicked: page.confirmClearHistory()
            }

            Flow {
                width: parent.width
                spacing: Theme.spaceSm

                Repeater {
                    model: Search.history
                    delegate: AppChip {
                        required property string modelData
                        text: modelData
                        onClicked: {
                            field.text = modelData
                            Search.search(modelData)
                        }
                    }
                }
            }

            AppText {
                text: qsTr("还没有搜索记录")
                variant: "caption"
                tone: "faint"
                visible: Search.history.length === 0
            }
        }

        ComicGrid {
            id: grid
            width: parent.width
            height: parent.height - y
            opacity: Search.results.count > 0 ? 1 : 0
            visible: opacity > 0
            Behavior on opacity {
                enabled: Theme.motionEnabled
                NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
            }
            model: Search.results
            onActivated: function(comicId) { Nav.push("detail", { id: comicId }) }
            onLongPressed: function(comicId, gx, gy) { page.openCardMenu(comicId, gx, gy) }
            onReachedBottom: Search.loadMore()
        }

        Item {
            width: parent.width
            height: Theme.touchMin
            opacity: Search.loadingMore ? 1 : 0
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

    Item {
        anchors.fill: parent
        opacity: Search.loading ? 1 : 0
        visible: opacity > 0
        Behavior on opacity {
            enabled: Theme.motionEnabled
            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
        }
        SkeletonList {
            anchors.fill: parent
            anchors.margins: Theme.spaceMd
            count: 6
        }
        Column {
            anchors.centerIn: parent
            spacing: Theme.spaceMd

            AppBusy {
                running: page.visible && Search.loading
                announceChanges: true
                anchors.horizontalCenter: parent.horizontalCenter
            }
            AppText {
                text: qsTr("正在搜索…")
                tone: "dim"
                anchors.horizontalCenter: parent.horizontalCenter
            }
        }
    }

    EmptyState {
        anchors.centerIn: parent
        width: parent.width
        opacity: !Search.loading && Search.query !== "" && Search.results.count === 0 ? 1 : 0
        visible: opacity > 0
        Behavior on opacity {
            enabled: Theme.motionEnabled
            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
        }
        iconName: "search"
        title: Search.error !== "" ? qsTr("搜索失败") : qsTr("没有找到相关作品")
        description: Search.error
        tone: Search.error !== "" ? "danger" : "text"
    }

    Menu {

        enter: AppPopupEnter {}

        exit: AppPopupExit {}
        id: cardMenu
        property string comicId: ""

        MenuItem {
            text: qsTr("查看详情")
            onTriggered: Nav.push("detail", { id: cardMenu.comicId })
        }
        MenuItem {
            text: qsTr("加入收藏")
            onTriggered: ComicActions.addFavorite(cardMenu.comicId)
        }
    }

    function openCardMenu(comicId, gx, gy) {
        cardMenu.comicId = comicId
        cardMenu.popup(gx, gy)
    }

    ConfirmDialog {
        id: clearConfirm
        title: qsTr("清空搜索历史")
        message: qsTr("将删除全部最近搜索记录。")
        confirmText: qsTr("清空")
        danger: true
        onConfirmed: {
            Search.clearHistory()
            Toasts.show(qsTr("搜索历史已清空"), {})
        }
    }

    function confirmClearHistory() { clearConfirm.open() }

    Connections {
        target: ComicActions
        function onLoginRequired() {
            Toasts.show(qsTr("请先登录"), { tone: "danger" })
            Nav.push("account", {})
        }
    }
}
