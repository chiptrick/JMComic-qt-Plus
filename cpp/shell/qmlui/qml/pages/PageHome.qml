// 首页：分区栏 + 分区横滑 + 卡片网格。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "home"
    property string pageTitle: qsTr("首页")

    readonly property var titles: {
        var out = []
        for (var i = 0; i < Home.sections.length; ++i)
            out.push(Home.sections[i].title)
        return out
    }

    Component.onCompleted: {
        if (Home.sections.length === 0)
            Home.load()
    }

    // ---------------------------------------------------------------- 内容
    Column {
        anchors.fill: parent
        anchors.leftMargin: Theme.spaceMd
        anchors.rightMargin: Theme.spaceMd
        spacing: Theme.spaceXs
        opacity: Home.sections.length > 0 ? 1 : 0
        visible: opacity > 0
        Behavior on opacity {
            enabled: Theme.motionEnabled
            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
        }
        SectionStrip {
            id: strip
            width: parent.width
            titles: page.titles
            currentIndex: pager.currentIndex
            onSelected: function(index) { pager.goTo(index, true) }
        }

        Pager {
            id: pager
            width: parent.width
            height: parent.height - strip.height - Theme.spaceXs
            count: Home.sections.length
            pageFactory: function(index) { return sectionComp }
        }
    }

    Component {
        id: sectionComp

        ComicGrid {
            property int sectionIndex: 0

            readonly property var section: Home.sections[sectionIndex] || null

            model: section ? section.model : null
            onActivated: function(comicId) { Nav.push("detail", { id: comicId }) }
            onLongPressed: function(comicId, gx, gy) { page.openCardMenu(comicId, gx, gy) }
            onReachedBottom: {
                if (section && section.kind === "latest")
                    Home.loadMoreLatest()
            }
        }
    }

    // ---------------------------------------------------------------- 状态
    Item {
        anchors.fill: parent
        opacity: Home.loading && Home.sections.length === 0 ? 1 : 0
        visible: opacity > 0
        Behavior on opacity {
            enabled: Theme.motionEnabled
            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
        }
        Column {
            anchors.fill: parent
            anchors.margins: Theme.spaceMd
            spacing: Theme.spaceMd

            Flow {
                width: parent.width
                spacing: Theme.spaceXs

                Repeater {
                    model: [64, 80, 56]
                    delegate: Skeleton {
                        required property var modelData
                        width: Math.round(modelData * Theme.fontScale)
                        height: Theme.touchMin
                    }
                }
            }

            Item {
                width: parent.width
                height: parent.height - y

                SkeletonGrid {
                    anchors.fill: parent
                    count: 8
                }
            }
        }
    }

    EmptyState {
        anchors.centerIn: parent
        width: parent.width
        opacity: !Home.loading && Home.sections.length === 0 ? 1 : 0
        visible: opacity > 0
        Behavior on opacity {
            enabled: Theme.motionEnabled
            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
        }
        iconName: Home.error !== "" ? "info" : "grid"
        title: Home.error !== "" ? qsTr("首页加载失败") : qsTr("暂无内容")
        description: Home.error
        actionText: qsTr("重试")
        tone: Home.error !== "" ? "danger" : "text"
        onActionClicked: Home.load()
    }

    // ---------------------------------------------------------------- 卡片菜单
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
        MenuItem {
            text: qsTr("下载…")
            onTriggered: Nav.push("detail", { id: cardMenu.comicId, openDownload: true })
        }
    }

    function openCardMenu(comicId, gx, gy) {
        cardMenu.comicId = comicId
        cardMenu.popup(gx, gy)
    }

    Connections {
        target: ComicActions
        function onLoginRequired() {
            Toasts.show(qsTr("请先登录"), { tone: "danger" })
            Nav.push("account", {})
        }
    }
}
