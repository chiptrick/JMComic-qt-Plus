// 分类与排行：真实分类树 + 分类筛选 + 每周必看。
//
// 分类树来自 GET /categories（categories[] 含 sub_categories[]，blocks[] 是关键词组）。
// 分类筛选走 GET /categories/filter?c=<slug>&o=<sort>&page=N，与 Python
// CategoryView 的「主分类页签 + 子分类下拉 + 排序 + 加载更多」一一对应。
// 原来的 6 个写死题材不再出现：它们只是转发到搜索，并不是分类。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "category"
    property string pageTitle: qsTr("分类与排行")

    // 0 = 分类 / 1 = 每周必看
    property int tab: 0

    readonly property var days: [
        { label: qsTr("全部"), value: 0 }, { label: qsTr("周一"), value: 1 },
        { label: qsTr("周二"), value: 2 }, { label: qsTr("周三"), value: 3 },
        { label: qsTr("周四"), value: 4 }, { label: qsTr("周五"), value: 5 },
        { label: qsTr("周六"), value: 6 }, { label: qsTr("周日"), value: 7 }
    ]

    // 排序枚举与 Python GetSearchCategoryReq2 注释里的 o 取值一致
    readonly property var orders: [
        { label: qsTr("最新"), value: "mr" },
        { label: qsTr("总排行"), value: "mv" },
        { label: qsTr("月排行"), value: "mv_m" },
        { label: qsTr("周排行"), value: "mv_w" },
        { label: qsTr("日排行"), value: "mv_t" },
        { label: qsTr("最多图片"), value: "mp" },
        { label: qsTr("最多爱心"), value: "tf" }
    ]

    // 当前主分类的子分类（界面补「全部」）
    readonly property var subItems: {
        if (Category.categoryIndex < 0 || Category.categoryIndex >= Category.categories.length)
            return []
        var list = [{ name: qsTr("全部"), index: -1 }]
        var subs = Category.categories[Category.categoryIndex].subs
        for (var i = 0; i < subs.length; ++i)
            list.push({ name: subs[i].name, index: i })
        return list
    }

    Component.onCompleted: {
        Category.loadTree()
        Category.loadWeekly(0)
    }

    Column {
        anchors.fill: parent
        anchors.margins: Theme.spaceMd
        spacing: Theme.spaceMd

        Row {
            spacing: Theme.spaceSm
            Repeater {
                model: [qsTr("分类"), qsTr("每周必看")]
                delegate: AppChip {
                    required property int index
                    required property string modelData
                    text: modelData
                    selected: page.tab === index
                    onClicked: page.tab = index
                }
            }
        }

        // ---------------------------------------------------------- 分类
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

                // 主分类页签（服务端真实分类树）
                ListView {
                    id: catRow
                    width: parent.width
                    height: Theme.touchMin
                    orientation: ListView.Horizontal
                    spacing: Theme.spaceSm
                    clip: true
                    model: Category.categories
                    visible: Category.categories.length > 0

                    delegate: AppButton {
                        required property var modelData
                        required property int index
                        text: modelData.name
                        variant: Category.categoryIndex === index ? "primary" : "secondary"
                        onClicked: Category.selectCategory(index, -1)
                    }
                }

                // 关键词组（/categories 的 blocks[]）：点击等价于按关键词搜索
                Flickable {
                    width: parent.width
                    height: Math.min(blockCol.implicitHeight, 180)
                    contentHeight: blockCol.implicitHeight
                    clip: true
                    visible: Category.categoryIndex < 0 && Category.blocks.length > 0

                    Column {
                        id: blockCol
                        width: parent.width
                        spacing: Theme.spaceSm

                        Repeater {
                            model: Category.blocks
                            delegate: Column {
                                required property var modelData
                                width: blockCol.width
                                spacing: Theme.spaceXs

                                SectionHeader { width: parent.width; text: modelData.title }

                                Flow {
                                    width: parent.width
                                    spacing: Theme.spaceSm
                                    Repeater {
                                        model: modelData.keywords
                                        delegate: AppChip {
                                            required property string modelData
                                            text: modelData
                                            onClicked: Nav.push("search", { keyword: modelData })
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                // 子分类 + 排序：只在选中主分类后出现
                Flow {
                    width: parent.width
                    spacing: Theme.spaceSm
                    visible: Category.categoryIndex >= 0

                    Repeater {
                        model: page.subItems
                        delegate: AppChip {
                            required property var modelData
                            text: modelData.name
                            selected: Category.subIndex === modelData.index
                            onClicked: Category.selectSub(modelData.index)
                        }
                    }
                }

                Flow {
                    width: parent.width
                    spacing: Theme.spaceSm
                    visible: Category.categoryIndex >= 0

                    Repeater {
                        model: page.orders
                        delegate: AppChip {
                            required property var modelData
                            text: modelData.label
                            selected: Category.order === modelData.value
                            onClicked: Category.setOrder(modelData.value)
                        }
                    }

                    AppText {
                        text: qsTr("共 %1 个结果").arg(Category.resultTotal)
                        variant: "caption"
                        tone: "dim"
                        visible: Category.resultTotal > 0
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }

                Item {
                    width: parent.width
                    height: parent.height - y

                    SkeletonList {
                        anchors.fill: parent
                        anchors.margins: Theme.spaceMd
                        count: 5
                        visible: Category.treeLoading || Category.resultLoading
                    }

                    AppBusy {
                        running: page.visible && (Category.treeLoading || Category.resultLoading)
                        announceChanges: true
                        anchors.centerIn: parent
                    }

                    // 分类树没拿到：如实报错并给重试
                    EmptyState {
                        anchors.centerIn: parent
                        width: parent.width
                        opacity: !Category.treeLoading && Category.treeError !== "" ? 1 : 0
                        visible: opacity > 0
                        Behavior on opacity {
                            enabled: Theme.motionEnabled
                            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                        }
                        iconName: "info"
                        title: qsTr("分类加载失败")
                        description: Category.treeError
                        tone: "danger"
                        actionText: qsTr("重试")
                        onActionClicked: Category.loadTree()
                    }

                    // 分类树拿到了但还没选分类：引导用户点上面的页签
                    EmptyState {
                        anchors.centerIn: parent
                        width: parent.width
                        opacity: !Category.treeLoading && Category.treeError === ""
                                 && Category.categoryIndex < 0 ? 1 : 0
                        visible: opacity > 0
                        Behavior on opacity {
                            enabled: Theme.motionEnabled
                            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                        }
                        iconName: "grid"
                        title: qsTr("选一个分类")
                        description: qsTr("点上面的分类页签开始浏览；关键词组可直接搜索。")
                    }

                    EmptyState {
                        anchors.centerIn: parent
                        width: parent.width
                        opacity: Category.categoryIndex >= 0 && !Category.resultLoading
                                 && Category.results.count === 0 ? 1 : 0
                        visible: opacity > 0
                        Behavior on opacity {
                            enabled: Theme.motionEnabled
                            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                        }
                        iconName: Category.resultError !== "" ? "info" : "grid"
                        title: Category.resultError !== "" ? qsTr("加载失败") : qsTr("这个分类没有内容")
                        description: Category.resultError
                        tone: Category.resultError !== "" ? "danger" : "text"
                        actionText: Category.resultError !== "" ? qsTr("重试") : ""
                        onActionClicked: Category.reload()
                    }

                    ComicGrid {
                        anchors.fill: parent
                        opacity: Category.results.count > 0 ? 1 : 0
                        visible: opacity > 0
                        Behavior on opacity {
                            enabled: Theme.motionEnabled
                            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                        }
                        model: Category.results
                        onActivated: function(comicId) { Nav.push("detail", { id: comicId }) }
                        onReachedBottom: Category.loadMore()
                    }

                    Item {
                        width: parent.width
                        height: Theme.touchMin
                        anchors.bottom: parent.bottom
                        opacity: Category.resultLoadingMore ? 1 : 0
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
        }

        // ---------------------------------------------------------- 每周必看
        Item {
            width: parent.width
            height: parent.height - y
            opacity: page.tab === 1 ? 1 : 0
            visible: opacity > 0
            Behavior on opacity {
                enabled: Theme.motionEnabled
                NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
            }

            Column {
                anchors.fill: parent
                spacing: Theme.spaceSm

                Flow {
                    width: parent.width
                    spacing: Theme.spaceSm

                    Repeater {
                        model: page.days
                        delegate: AppChip {
                            required property var modelData
                            text: modelData.label
                            selected: Category.day === modelData.value
                            onClicked: Category.loadWeekly(modelData.value)
                        }
                    }
                }

                Item {
                    width: parent.width
                    height: parent.height - y

                    SkeletonList {
                        anchors.fill: parent
                        anchors.margins: Theme.spaceMd
                        count: 5
                        visible: Category.loading
                    }

                    AppBusy {
                        running: page.visible && Category.loading
                        announceChanges: true
                        anchors.centerIn: parent
                    }

                    EmptyState {
                        anchors.centerIn: parent
                        width: parent.width
                        opacity: !Category.loading && Category.weekly.count === 0 ? 1 : 0
                        visible: opacity > 0
                        Behavior on opacity {
                            enabled: Theme.motionEnabled
                            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                        }
                        iconName: Category.error !== "" ? "info" : "calendar"
                        title: Category.error !== "" ? qsTr("加载失败") : qsTr("这一档没有内容")
                        description: Category.error
                        tone: Category.error !== "" ? "danger" : "text"
                        actionText: qsTr("重试")
                        onActionClicked: Category.loadWeekly(Category.day)
                    }

                    ComicGrid {
                        anchors.fill: parent
                        opacity: Category.weekly.count > 0 ? 1 : 0
                        visible: opacity > 0
                        Behavior on opacity {
                            enabled: Theme.motionEnabled
                            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                        }
                        model: Category.weekly
                        onActivated: function(comicId) { Nav.push("detail", { id: comicId }) }
                    }
                }
            }
        }
    }
}
