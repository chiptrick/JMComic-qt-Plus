// 分类与排行：题材入口 + 每周必看。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "category"
    property string pageTitle: qsTr("分类与排行")

    readonly property var genres: [qsTr("恋爱"), qsTr("科幻"), qsTr("悬疑"), qsTr("日常"),
                                   qsTr("奇幻"), qsTr("治愈")]
    readonly property var days: [
        { label: qsTr("全部"), value: 0 }, { label: qsTr("周一"), value: 1 },
        { label: qsTr("周二"), value: 2 }, { label: qsTr("周三"), value: 3 },
        { label: qsTr("周四"), value: 4 }, { label: qsTr("周五"), value: 5 },
        { label: qsTr("周六"), value: 6 }, { label: qsTr("周日"), value: 7 }
    ]

    Component.onCompleted: Category.loadWeekly(0)

    Column {
        anchors.fill: parent
        anchors.margins: Theme.spaceMd
        spacing: Theme.spaceMd

        SectionHeader { width: parent.width; text: qsTr("按题材浏览") }

        Flow {
            width: parent.width
            spacing: Theme.spaceSm

            Repeater {
                model: page.genres
                delegate: AppChip {
                    required property string modelData
                    text: modelData
                    onClicked: Nav.push("search", { keyword: modelData })
                }
            }
        }

        SectionHeader { width: parent.width; text: qsTr("每周必看") }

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
