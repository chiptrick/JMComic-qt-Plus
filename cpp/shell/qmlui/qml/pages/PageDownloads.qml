// 下载队列：逐行操作 + 多选批量操作。
//
// 旧层只有「全部暂停/继续」和逐行操作，没有批量删除；删除也没有确认。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "downloads"
    property string pageTitle: qsTr("下载")

    property bool selecting: false
    property var selected: ({})

    readonly property int selectedCount: Object.keys(selected).length

    Column {
        anchors.fill: parent
        anchors.margins: Theme.spaceMd
        spacing: Theme.spaceMd

        SectionHeader {
            width: parent.width
            text: qsTr("任务（%1）").arg(Downloads.totalCount)
            actionText: Downloads.totalCount > 0
                        ? (page.selecting ? qsTr("取消选择") : qsTr("选择")) : ""
            onActionClicked: {
                page.selecting = !page.selecting
                page.selected = ({})
            }
        }

        Row {
            spacing: Theme.spaceSm
            opacity: Downloads.totalCount > 0 ? 1 : 0
            visible: opacity > 0
            Behavior on opacity {
                enabled: Theme.motionEnabled
                NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
            }
            AppButton {
                text: Downloads.anyActive ? qsTr("全部暂停") : qsTr("全部继续")
                variant: "secondary"
                onClicked: Downloads.anyActive ? Downloads.pauseAll() : Downloads.resumeAll()
            }

            AppButton {
                text: qsTr("删除所选（%1）").arg(page.selectedCount)
                variant: "danger"
                opacity: page.selecting ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationBase; easing.type: Easing.OutCubic }
                }
                enabled: page.selectedCount > 0
                onClicked: removeConfirm.open()
            }
        }

        EmptyState {
            width: parent.width
            opacity: Downloads.totalCount === 0 ? 1 : 0
            visible: opacity > 0
            Behavior on opacity {
                enabled: Theme.motionEnabled
                NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
            }
            iconName: "download"
            title: qsTr("下载队列是空的")
            description: qsTr("在作品详情页点「下载」加入任务。")
        }

        ListView {
            id: downloadList
            width: parent.width
            height: parent.height - y
            opacity: Downloads.totalCount > 0 ? 1 : 0
            visible: opacity > 0
            Behavior on opacity {
                enabled: Theme.motionEnabled
                NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
            }
            model: Downloads.tasks
            clip: true
            spacing: Theme.spaceXs

            delegate: AppCard {
                required property var modelData
                width: ListView.view.width
                height: content.implicitHeight + Theme.spaceLg * 2

                readonly property bool isSelected: page.selected[modelData.key] === true

                Column {
                    id: content
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceSm

                    Row {
                        width: parent.width
                        spacing: Theme.spaceSm

                        AppIcon {
                            name: page.selecting
                                  ? (parent.parent.parent.isSelected ? "check" : "plus")
                                  : "download"
                            size: Theme.fontBody + 2
                            color: parent.parent.parent.isSelected ? Theme.accent : Theme.textDim
                            anchors.verticalCenter: parent.verticalCenter
                        }

                        AppText {
                            width: parent.width - Theme.fontBody - Theme.spaceSm * 3
                            text: modelData.albumTitle + " · " + modelData.chapterName
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }

                    Rectangle {
                        width: parent.width
                        height: 6
                        radius: 3
                        color: Theme.dividerStrong

                        Rectangle {
                            width: parent.width * modelData.percent / 100
                            height: parent.height
                            radius: parent.radius
                            color: modelData.state === 5 ? Theme.danger : Theme.accent
                            Behavior on width {
                                enabled: Theme.motionEnabled
                                NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                            }
                        }
                    }

                    Row {
                        width: parent.width
                        spacing: Theme.spaceSm

                        AppText {
                            text: modelData.stateName + "  " + modelData.done + "/" + modelData.total
                            variant: "caption"
                            tone: "dim"
                            width: parent.width - actions.width - Theme.spaceSm
                            anchors.verticalCenter: parent.verticalCenter
                        }

                        Row {
                            id: actions
                            spacing: Theme.spaceXs
                            anchors.verticalCenter: parent.verticalCenter

                            AppIconButton {
                                iconName: modelData.active ? "pause" : "play"
                                accessibleName: modelData.active ? qsTr("暂停下载") : qsTr("继续下载")
                                visible: !page.selecting && modelData.state !== 4
                                onClicked: modelData.active ? Downloads.pause(modelData.key)
                                                            : Downloads.resume(modelData.key)
                            }
                            AppIconButton {
                                iconName: "refresh"
                                accessibleName: qsTr("重试下载")
                                visible: !page.selecting && modelData.state === 5
                                onClicked: Downloads.retry(modelData.key)
                            }
                            AppIconButton {
                                iconName: "trash"
                                accessibleName: qsTr("删除下载任务")
                                visible: !page.selecting
                                onClicked: {
                                    page.selected = ({})
                                    page.selected[modelData.key] = true
                                    page.selected = page.selected
                                    removeConfirm.open()
                                }
                            }
                        }
                    }

                    AppText {
                        width: parent.width
                        text: modelData.error
                        Accessible.role: Accessible.AlertMessage
                        Accessible.name: text
                        variant: "caption"
                        tone: "danger"
                        visible: modelData.error !== ""
                        wrap: true
                    }
                }

                MouseArea {
                    anchors.fill: parent
                    enabled: page.selecting
                    onClicked: {
                        var s = page.selected
                        if (s[modelData.key])
                            delete s[modelData.key]
                        else
                            s[modelData.key] = true
                        page.selected = s
                    }
                }
            }
        }
    }

    AppScrollBar {
        target: downloadList
        x: downloadList.mapToItem(page, 0, 0).x
        y: downloadList.mapToItem(page, 0, 0).y
        width: downloadList.width
        height: downloadList.height
        z: 50
    }

    ConfirmDialog {
        id: removeConfirm
        title: qsTr("删除下载任务")
        message: qsTr("将删除所选任务及其已下载的图片文件，且无法恢复。")
        confirmText: qsTr("删除")
        danger: true
        onConfirmed: {
            var keys = Object.keys(page.selected)
            Downloads.removeMany(keys, true)
            page.selected = ({})
            page.selecting = false
        }
    }
}
