// 批量下载：JM 号文本导入 → 取作品信息 → 整本入队；4 种格式导出。
//
// 与 Python download_some_view 的三个入口对应：导入（OpenEdit）、导出（OutputJMIndices）、
// 下载（Download）。导出文本直接显示在文本框里，方便复制。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "batchAdd"
    property string pageTitle: qsTr("批量下载")

    // 与 Python ShowOutputJMInfo 的 4 种 mode 一致
    readonly property var exportModes: [
        { label: qsTr("纯 ID"), value: 0 },
        { label: qsTr("jm + ID"), value: 1 },
        { label: qsTr("ID + 标题"), value: 2 },
        { label: qsTr("jm + ID + 标题"), value: 3 }
    ]
    property int exportMode: 0

    Flickable {
        anchors.fill: parent
        contentHeight: body.implicitHeight + Theme.spaceXxl
        clip: true

        Column {
            id: body
            x: Theme.spaceMd
            width: parent.width - Theme.spaceMd * 2
            spacing: Theme.spaceMd

            // ------------------------------------------------------ 导入
            SectionHeader { width: parent.width; text: qsTr("导入 JM 号") }

            AppCard {
                width: parent.width
                height: inCol.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: inCol
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceSm

                    AppText {
                        width: parent.width
                        text: qsTr("每行一个，也可以用逗号分隔；支持 jm123 / JM123 / 纯数字，最多 1000 个。")
                        variant: "caption"
                        tone: "dim"
                        wrap: true
                    }

                    TextArea {
                        id: input
                        objectName: "batchInput"
                        Accessible.name: qsTr("JM 号列表")
                        width: parent.width
                        height: 140
                        placeholderText: qsTr("jm123\njm456")
                        color: Theme.text
                        wrapMode: TextArea.Wrap
                        font.pixelSize: Theme.fontBody
                        background: Rectangle {
                            radius: Theme.radiusMd
                            color: Theme.surface
                            border.width: 1
                            border.color: input.activeFocus ? Theme.accent : Theme.divider
                        }
                    }

                    Flow {
                        width: parent.width
                        spacing: Theme.spaceSm

                        AppButton {
                            text: qsTr("导入")
                            iconName: "plus"
                            enabled: input.text.trim() !== ""
                            onClicked: page.doImport()
                        }
                        AppButton {
                            text: qsTr("清空列表")
                            variant: "ghost"
                            enabled: BatchAdd.count > 0
                            onClicked: clearConfirm.open()
                        }
                    }
                }
            }

            // ------------------------------------------------------ 列表
            SectionHeader {
                width: parent.width
                text: qsTr("作品（%1）").arg(BatchAdd.count)
                actionText: BatchAdd.count > 0 ? qsTr("全部入队") : ""
                onActionClicked: page.enqueue()
            }

            AppText {
                width: parent.width
                text: qsTr("可下载 %1 · 待处理 %2").arg(BatchAdd.readyCount).arg(BatchAdd.pendingCount)
                variant: "caption"
                tone: "dim"
                visible: BatchAdd.count > 0
            }

            EmptyState {
                width: parent.width
                opacity: BatchAdd.count === 0 ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                iconName: "download"
                title: qsTr("还没有 JM 号")
                description: qsTr("在上面粘贴 JM 号后点「导入」。")
            }

            AppCard {
                width: parent.width
                height: Math.min(itemList.contentHeight, 420) + Theme.spaceLg * 2
                opacity: BatchAdd.count > 0 ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }

                ListView {
                    id: itemList
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    model: BatchAdd.items
                    clip: true
                    spacing: Theme.spaceXs

                    delegate: AppListRow {
                        required property var modelData
                        required property int index
                        width: itemList.width
                        iconName: modelData.state === 2 ? "check"
                                  : (modelData.state === 3 ? "info"
                                     : (modelData.state === 4 ? "info" : "clock"))
                        danger: modelData.state === 3
                        title: modelData.title !== "" ? modelData.title
                                                       : qsTr("作品 %1").arg(modelData.id)
                        subtitle: {
                            if (modelData.state === 3)
                                return modelData.error
                            if (modelData.state === 4)
                                return qsTr("没有章节")
                            if (modelData.state === 2)
                                return qsTr("%1 话 · jm%2").arg(modelData.chapterCount)
                                                            .arg(modelData.id)
                            return qsTr("jm%1 · %2").arg(modelData.id).arg(modelData.stateName)
                        }
                        clickable: true
                        onClicked: Nav.push("detail", { id: modelData.id })

                        AppIconButton {
                            iconName: "trash"
                            accessibleName: qsTr("从列表移除")
                            iconColor: Theme.danger
                            onClicked: BatchAdd.removeAt(index)
                        }
                    }
                }

                AppScrollBar {
                    anchors.fill: itemList
                    target: itemList
                    horizontal: false
                }
            }

            // ------------------------------------------------------ 导出
            SectionHeader {
                width: parent.width
                text: qsTr("导出")
                visible: BatchAdd.count > 0
            }

            Column {
                width: parent.width
                spacing: Theme.spaceSm
                visible: BatchAdd.count > 0

                Flow {
                    width: parent.width
                    spacing: Theme.spaceSm

                    Repeater {
                        model: page.exportModes
                        delegate: AppChip {
                            required property var modelData
                            text: modelData.label
                            selected: page.exportMode === modelData.value
                            onClicked: page.exportMode = modelData.value
                        }
                    }
                }

                TextArea {
                    id: exportField
                    objectName: "batchExport"
                    Accessible.name: qsTr("导出文本")
                    width: parent.width
                    height: 140
                    readOnly: true
                    text: BatchAdd.exportText(page.exportMode)
                    color: Theme.text
                    wrapMode: TextArea.Wrap
                    font.pixelSize: Theme.fontBody
                    background: Rectangle {
                        radius: Theme.radiusMd
                        color: Theme.surface
                        border.width: 1
                        border.color: Theme.divider
                    }
                }

                AppButton {
                    text: qsTr("复制到剪贴板")
                    variant: "secondary"
                    enabled: exportField.text !== ""
                    onClicked: {
                        exportField.selectAll()
                        exportField.copy()
                        Toasts.show(qsTr("已复制到剪贴板"), {})
                    }
                }
            }
        }
    }

    ConfirmDialog {
        id: clearConfirm
        title: qsTr("清空列表")
        message: qsTr("将清空当前列表，不会删除已下载的文件。")
        confirmText: qsTr("清空")
        danger: true
        onConfirmed: BatchAdd.clear()
    }

    function doImport() {
        var added = BatchAdd.addFromText(input.text)
        if (added > 0)
            input.text = ""
    }

    function enqueue() {
        if (BatchAdd.enqueueAll() > 0)
            Toasts.show(qsTr("已加入下载队列"), { actionText: qsTr("查看下载"),
                                                 onAction: function() { Nav.go("downloads") } })
    }

    Connections {
        target: BatchAdd
        function onToast(text, tone) { Toasts.show(text, { tone: tone }) }
    }
}
