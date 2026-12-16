// 搜索：关键词 + 排序 + 高级筛选（类型 / 年 / 月）+ 分页 + 常驻的最近搜索。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "search"
    property string pageTitle: qsTr("搜索")

    // 高级筛选区默认收起：绝大多数搜索只需要关键词
    property bool filtersOpen: false

    // 与 Python search_view.py 的 sortList / searchTypeList 逐项对齐
    readonly property var orders: [
        { label: qsTr("最新"), value: "mr" },
        { label: qsTr("最多点击"), value: "mv" },
        { label: qsTr("最多图片"), value: "mp" },
        { label: qsTr("最多收藏"), value: "tf" }
    ]
    readonly property var types: [
        { label: qsTr("全部"), value: "" },
        { label: qsTr("全站"), value: "site" },
        { label: qsTr("作品"), value: "work" },
        { label: qsTr("作者"), value: "author" },
        { label: qsTr("标签"), value: "tag" },
        { label: qsTr("登场角色"), value: "character" }
    ]
    // 年份从 2012 到今年（与 Python 的 range(2012, now.year+1) 一致）
    readonly property var years: {
        var now = new Date().getFullYear()
        var list = [{ label: qsTr("不限"), value: "" }]
        for (var y = now; y >= 2012; --y)
            list.push({ label: String(y), value: String(y) })
        return list
    }
    readonly property var months: {
        var list = [{ label: qsTr("不限"), value: "" }]
        for (var m = 1; m <= 12; ++m)
            list.push({ label: qsTr("%1 月").arg(m), value: String(m) })
        return list
    }

    // 改了任一筛选就重新搜一次；没有关键词时什么都不做（Search.search 会忽略空词）
    function applyFilter() {
        if (Search.query !== "")
            Search.search(Search.query)
    }

    function submitSearch() {
        Search.search(field.text)
    }

    // 再次进入搜索页：回到初始态（关键词清空、显示最近搜索），不残留上次结果
    function resetSearchPage() {
        field.text = ""
        Search.reset()
        field.forceActiveFocus()
    }

    function startKeywordSearch(keyword) {
        field.text = keyword
        Search.search(keyword)
    }

    Component.onCompleted: {
        if (params && params.keyword) {
            field.text = params.keyword
            Search.reset()
            Search.search(params.keyword)
        } else {
            field.text = ""
            Search.reset()
        }
        if (params && params.autoFocus)
            field.forceActiveFocus()
    }

    Column {
        anchors.fill: parent
        anchors.margins: Theme.spaceMd
        spacing: Theme.spaceMd

        Row {
            width: parent.width
            spacing: Theme.spaceSm

            AppSearchField {
                id: field
                width: parent.width - searchBtn.width - Theme.spaceSm
                placeholder: qsTr("搜索作品 / 作者 / 标签")
                autoFocusOnShow: page.params && page.params.autoFocus === true
                onSubmitted: page.submitSearch()
                onCleared: Search.reset()
            }

            // 明确的搜索按钮：移动端软键盘的完成键常被系统当作“下一项”，
            // 不能只依赖回车/IME action 触发。
            AppButton {
                id: searchBtn
                text: qsTr("搜索")
                focusPolicy: Qt.NoFocus
                onClicked: page.submitSearch()
            }
        }

        Flow {
            width: parent.width
            spacing: Theme.spaceSm
            visible: Search.results.count > 0 || Search.query !== ""

            Repeater {
                model: page.orders
                delegate: AppChip {
                    required property var modelData
                    text: modelData.label
                    selected: Search.order === modelData.value
                    onClicked: { Search.order = modelData.value; page.applyFilter() }
                }
            }

            AppButton {
                text: page.filtersOpen ? qsTr("收起筛选") : qsTr("高级筛选")
                variant: "ghost"
                focusPolicy: Qt.NoFocus
                onClicked: page.filtersOpen = !page.filtersOpen
            }

            AppText {
                text: qsTr("共 %1 个结果").arg(Search.total)
                variant: "caption"
                tone: "dim"
            }
        }

        // 高级筛选：搜索类型 + 年 / 月（与 Python 的 typeBox / yearBox / monthBox 对应）
        Column {
            width: parent.width
            spacing: Theme.spaceSm
            visible: page.filtersOpen

            Flow {
                width: parent.width
                spacing: Theme.spaceSm

                Repeater {
                    model: page.types
                    delegate: AppChip {
                        required property var modelData
                        text: modelData.label
                        selected: Search.searchType === modelData.value
                        onClicked: { Search.searchType = modelData.value; page.applyFilter() }
                    }
                }
            }

            Row {
                spacing: Theme.spaceSm

                AppText {
                    text: qsTr("年份")
                    variant: "caption"
                    tone: "dim"
                    anchors.verticalCenter: parent.verticalCenter
                }
                AppCombo {
                    id: yearCombo
                    objectName: "searchYearCombo"
                    width: 120
                    focusPolicy: Qt.NoFocus
                    options: page.years
                    optionValue: Search.year
                    onValuePicked: function(v) { Search.year = v === null ? "" : v; page.applyFilter() }
                }

                AppText {
                    text: qsTr("月份")
                    variant: "caption"
                    tone: "dim"
                    anchors.verticalCenter: parent.verticalCenter
                }
                AppCombo {
                    id: monthCombo
                    objectName: "searchMonthCombo"
                    width: 120
                    focusPolicy: Qt.NoFocus
                    options: page.months
                    optionValue: Search.month
                    onValuePicked: function(v) { Search.month = v === null ? "" : v; page.applyFilter() }
                }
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
                actionFocusable: false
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
        SkeletonGrid {
            anchors.fill: parent
            count: 8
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
