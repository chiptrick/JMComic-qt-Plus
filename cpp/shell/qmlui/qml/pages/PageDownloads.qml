// 下载：下载队列 + 批量下载合并页（从「我的」进入）。
//
// 下载队列：逐行操作 + 多选批量操作；旧层只有「全部暂停/继续」和逐行操作，
// 没有批量删除，删除也没有确认。
// 批量下载：JM 号文本导入 → 取作品信息 → 整本入队；4 种格式导出。
// 与 Python download_some_view 的三个入口对应：导入（OpenEdit）、导出（OutputJMIndices）、
// 下载（Download）。导出文本直接显示在文本框里，方便复制。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "downloads"
    property string pageTitle: qsTr("下载")

    // 0 = 下载队列，1 = 批量下载
    property int tab: 0

    property bool selecting: false
    property var selected: ({})
    // 删除时是否连磁盘上的图片一起删：确认框的文案与实际动作都由它决定
    property bool removeFiles: true

    readonly property int selectedCount: Object.keys(selected).length

    // 与 Python ShowOutputJMInfo 的 4 种 mode 一致
    readonly property var exportModes: [
        { label: qsTr("纯 ID"), value: 0 },
        { label: qsTr("jm + ID"), value: 1 },
        { label: qsTr("ID + 标题"), value: 2 },
        { label: qsTr("jm + ID + 标题"), value: 3 }
    ]
    property int exportMode: 0

    Column {
        anchors.fill: parent
        anchors.margins: Theme.spaceMd
        spacing: Theme.spaceMd

        Flow {
            width: parent.width
            spacing: Theme.spaceSm

            AppChip {
                text: qsTr("下载队列（%1）").arg(Downloads.totalCount)
                selected: page.tab === 0
                onClicked: page.tab = 0
            }
            AppChip {
                text: qsTr("批量下载（%1）").arg(BatchAdd.count)
                selected: page.tab === 1
                onClicked: page.tab = 1
            }
        }

        // ------------------------------------------------------ 下载队列
        Item {
            id: queueView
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
                                height: Math.round(6 * Theme.fontScale)
                                radius: height / 2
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
                x: downloadList.mapToItem(queueView, 0, 0).x
                y: downloadList.mapToItem(queueView, 0, 0).y
                width: downloadList.width
                height: downloadList.height
                z: 50
            }
        }

        // ------------------------------------------------------ 批量下载
        Flickable {
            id: batchView
            width: parent.width
            height: parent.height - y
            opacity: page.tab === 1 ? 1 : 0
            visible: opacity > 0
            clip: true
            contentHeight: body.implicitHeight + Theme.spaceXxl
            Behavior on opacity {
                enabled: Theme.motionEnabled
                NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
            }

            Column {
                id: body
                width: batchView.width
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
                            height: Math.round(140 * Theme.fontScale)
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
                        height: Math.round(140 * Theme.fontScale)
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
                                                 onAction: function() { page.tab = 0 } })
    }

    Connections {
        target: BatchAdd
        function onToast(text, tone) { Toasts.show(text, { tone: tone }) }
    }
}
