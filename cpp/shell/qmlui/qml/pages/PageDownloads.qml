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
    // 删除时是否连磁盘上的图片一起删：确认框的文案与实际动作都由它决定
    property bool removeFiles: true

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
                onClicked: {
                    page.removeFiles = true
                    removeConfirm.open()
                }
            }

            AppButton {
                text: qsTr("仅删记录（%1）").arg(page.selectedCount)
                variant: "ghost"
                opacity: page.selecting ? 1 : 0
                visible: opacity > 0
                enabled: page.selectedCount > 0
                onClicked: {
                    page.removeFiles = false
                    removeConfirm.open()
                }
            }
        }

        // 转换格式：下载完成后自动入队，也可以在这里手动把所选任务送进转换队列
        Row {
            spacing: Theme.spaceSm
            visible: Downloads.totalCount > 0

            AppText {
                text: qsTr("下载后转换")
                variant: "caption"
                tone: "dim"
                anchors.verticalCenter: parent.verticalCenter
            }

            Repeater {
                model: [
                    { label: qsTr("不转换"), value: "" },
                    { label: "PNG", value: "png" },
                    { label: "WebP", value: "webp" }
                ]
                delegate: AppChip {
                    required property var modelData
                    text: modelData.label
                    selected: Downloads.convertFormat === modelData.value
                    onClicked: Downloads.convertFormat = modelData.value
                }
            }
        }

        // 转换队列（独立于下载队列）
        Column {
            width: parent.width
            spacing: Theme.spaceXs
            visible: Downloads.convertTasks.length > 0

            SectionHeader {
                width: parent.width
                text: qsTr("转换队列（%1）").arg(Downloads.convertTasks.length)
                actionText: qsTr("清除已结束")
                onActionClicked: Downloads.clearFinishedConverts()
            }

            ListView {
                id: convertList
                width: parent.width
                height: Math.min(contentHeight, 132)
                model: Downloads.convertTasks
                clip: true
                spacing: Theme.spaceXs

                delegate: AppListRow {
                    required property var modelData
                    width: convertList.width
                    iconName: modelData.state === 2 ? "check" : (modelData.state === 3 ? "info" : "refresh")
                    title: qsTr("→ %1 · %2/%3").arg(modelData.toFmt).arg(modelData.done)
                                                     .arg(modelData.total)
                    subtitle: modelData.error
                    AppButton {
                        text: qsTr("取消")
                        variant: "ghost"
                        visible: modelData.state === 0 || modelData.state === 1
                        onClicked: Downloads.cancelConvert(modelData.id)
                    }
                }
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
                                    page.removeFiles = true
                                    removeConfirm.open()
                                }
                            }
                        }
                    }

                    // 逐行能力补齐：复制 ID / 打开目录 / 导入本地库 / 转换 / 仅删记录。
                    // 单独一行（而不是塞进上面的图标行），窄屏下不会把进度行撑出右边界。
                    Flow {
                        width: parent.width
                        spacing: Theme.spaceXs
                        visible: !page.selecting

                        AppButton {
                            text: qsTr("复制 ID")
                            variant: "ghost"
                            onClicked: Downloads.copyAlbumId(modelData.key)
                        }
                        AppButton {
                            text: qsTr("打开目录")
                            variant: "ghost"
                            onClicked: Downloads.openDir(modelData.key)
                        }
                        AppButton {
                            text: qsTr("导入本地库")
                            variant: "ghost"
                            onClicked: Downloads.importToLibrary(modelData.key)
                        }
                        AppButton {
                            text: qsTr("转换格式")
                            variant: "ghost"
                            enabled: modelData.state === 4
                            onClicked: Downloads.enqueueConvert(modelData.key, "")
                        }
                        AppButton {
                            text: qsTr("仅删记录")
                            variant: "ghost"
                            onClicked: {
                                page.selected = ({})
                                page.selected[modelData.key] = true
                                page.selected = page.selected
                                page.removeFiles = false
                                removeConfirm.open()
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
        title: page.removeFiles ? qsTr("删除任务与文件") : qsTr("仅删除记录")
        message: page.removeFiles
                 ? qsTr("将删除所选任务及其已下载的图片文件，且无法恢复。")
                 : qsTr("只删除队列里的记录，磁盘上已下载的图片会保留。")
        confirmText: qsTr("删除")
        danger: page.removeFiles
        onConfirmed: {
            var keys = Object.keys(page.selected)
            Downloads.removeMany(keys, page.removeFiles)
            page.selected = ({})
            page.selecting = false
        }
    }
}
