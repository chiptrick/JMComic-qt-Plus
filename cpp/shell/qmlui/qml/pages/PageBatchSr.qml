// 批量超分：对一个本地目录里的图片逐张超分，支持暂停 / 取消 / 失败重试。
//
// 目录选择：桌面走 QtQuick.Dialogs 的 FolderDialog；Android 没有可用的目录选择器，
// 这时不给一个点不动的按钮，而是如实说明并提供「已下载目录」候选列表 + 手填路径。
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "batchSr"
    property string pageTitle: qsTr("批量超分")

    // Qt 在 Android 上没有目录选择器
    readonly property bool noFolderPicker: Qt.platform.os === "android"

    Component.onCompleted: {
        BatchSr.refreshAvailability()
        if (page.noFolderPicker)
            BatchSr.loadDirSuggestions()
    }

    Component.onDestruction: BatchSr.releaseIdle()

    FolderDialog {
        id: inputDialog
        title: qsTr("选择图片目录")
        onAccepted: BatchSr.setInputDirUrl(selectedFolder.toString())
    }

    FolderDialog {
        id: outputDialog
        title: qsTr("选择输出目录")
        onAccepted: BatchSr.setOutputDirUrl(selectedFolder.toString())
    }

    // 单张 / 多张本地图片：与目录扫描共用同一份列表（导入的图排在目录条目之后）
    FileDialog {
        id: filesDialog
        title: qsTr("选择要超分的图片")
        fileMode: FileDialog.OpenFiles
        nameFilters: [qsTr("图片 (*.jpg *.jpeg *.png *.webp *.bmp *.gif)")]
        onAccepted: BatchSr.addFiles(selectedFiles.map(function(u) { return u.toString() }))
    }

    Flickable {
        anchors.fill: parent
        contentHeight: body.implicitHeight + Theme.spaceXxl
        clip: true

        Column {
            id: body
            x: Theme.spaceMd
            width: parent.width - Theme.spaceMd * 2
            spacing: Theme.spaceMd

            // ------------------------------------------------------ 可用性
            AppCard {
                width: parent.width
                height: statusCol.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: statusCol
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceXs

                    AppText {
                        text: BatchSr.canAttempt
                              ? qsTr("模型 %1 · %2×").arg(BatchSr.modelName).arg(BatchSr.scale)
                              : qsTr("超分不可用")
                        variant: "subtitle"
                        tone: BatchSr.canAttempt ? "text" : "danger"
                    }
                    AppText {
                        text: BatchSr.canAttempt ? BatchSr.status : BatchSr.unavailableReason
                        variant: "caption"
                        tone: BatchSr.canAttempt ? "dim" : "danger"
                        wrap: true
                        width: parent.width
                    }
                }
            }

            // ------------------------------------------------------ 输入目录
            AppCard {
                width: parent.width
                height: inCol.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: inCol
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceSm

                    AppText { text: qsTr("输入（目录或图片）"); variant: "subtitle" }

                    TextField {
                        id: inputField
                        Accessible.name: qsTr("输入目录")
                        width: parent.width
                        height: Theme.touchMin
                        text: BatchSr.inputDir
                        placeholderText: qsTr("包含图片的本地目录")
                        color: Theme.text
                        selectByMouse: true
                        font.pixelSize: Theme.fontBody
                        font.family: Theme.fontFamily
                        background: Rectangle {
                            radius: Theme.radiusMd
                            color: Theme.surface
                            border.width: 1
                            border.color: inputField.activeFocus ? Theme.accent : Theme.divider
                        }
                        onEditingFinished: {
                            BatchSr.setInputDir(text)
                            // 用户一输入 text 的绑定就断了；不恢复的话，之后目录被
                            // 浏览框 / 候选列表改动时输入框不会跟着变
                            text = Qt.binding(function() { return BatchSr.inputDir })
                        }
                    }

                    Flow {
                        width: parent.width
                        spacing: Theme.spaceSm

                        AppButton {
                            text: qsTr("浏览…")
                            variant: "secondary"
                            visible: !page.noFolderPicker
                            onClicked: inputDialog.open()
                        }
                        AppButton {
                            text: qsTr("导入图片…")
                            variant: "secondary"
                            visible: !page.noFolderPicker
                            enabled: !BatchSr.running && !BatchSr.busy
                            onClicked: filesDialog.open()
                        }
                        AppButton {
                            text: qsTr("重新扫描")
                            variant: "ghost"
                            enabled: BatchSr.inputDir !== "" && !BatchSr.running && !BatchSr.busy
                            onClicked: BatchSr.scan()
                        }
                    }

                    AppText {
                        visible: page.noFolderPicker
                        text: qsTr("这个平台没有目录选择器：请直接填写目录路径，"
                                   + "或从下面的已下载目录里选一个。")
                        variant: "caption"
                        tone: "dim"
                        wrap: true
                        width: parent.width
                    }
                }
            }

            // ------------------------------------------------------ 已下载目录（无选择器时）
            AppCard {
                width: parent.width
                height: Math.min(suggestList.contentHeight, 240) + Theme.spaceLg * 2
                visible: page.noFolderPicker && BatchSr.dirSuggestions.length > 0

                ListView {
                    id: suggestList
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    model: BatchSr.dirSuggestions
                    clip: true
                    spacing: Theme.spaceXs

                    delegate: AppListRow {
                        required property var modelData
                        width: suggestList.width
                        iconName: "folder"
                        title: modelData.split("/").pop()
                        subtitle: modelData
                        clickable: true
                        onClicked: BatchSr.setInputDir(modelData)
                    }
                }
            }

            // ------------------------------------------------------ 输出目录
            AppCard {
                width: parent.width
                height: outCol.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: outCol
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceSm

                    AppText { text: qsTr("输出目录"); variant: "subtitle" }

                    TextField {
                        id: outputField
                        Accessible.name: qsTr("输出目录")
                        width: parent.width
                        height: Theme.touchMin
                        text: BatchSr.outputDir
                        placeholderText: qsTr("默认与输入同级：<目录>_sr")
                        color: Theme.text
                        selectByMouse: true
                        font.pixelSize: Theme.fontBody
                        font.family: Theme.fontFamily
                        background: Rectangle {
                            radius: Theme.radiusMd
                            color: Theme.surface
                            border.width: 1
                            border.color: outputField.activeFocus ? Theme.accent : Theme.divider
                        }
                        onEditingFinished: {
                            BatchSr.setOutputDir(text)
                            text = Qt.binding(function() { return BatchSr.outputDir })
                        }
                    }

                    Flow {
                        width: parent.width
                        spacing: Theme.spaceSm

                        AppButton {
                            text: qsTr("浏览…")
                            variant: "secondary"
                            visible: !page.noFolderPicker
                            onClicked: outputDialog.open()
                        }
                        AppButton {
                            text: qsTr("用默认目录")
                            variant: "ghost"
                            enabled: !BatchSr.running && !BatchSr.busy
                            onClicked: BatchSr.useDefaultOutputDir()
                        }
                    }

                    Row {
                        width: parent.width
                        spacing: Theme.spaceSm

                        AppSwitch {
                            id: skipSwitch
                            checked: BatchSr.skipExisting
                            onToggled: BatchSr.skipExisting = checked
                        }
                        AppText {
                            text: qsTr("输出已存在时跳过（不重复超分）")
                            variant: "caption"
                            tone: "dim"
                            wrap: true
                            width: parent.width - skipSwitch.width - Theme.spaceSm
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }
                }
            }

            // ------------------------------------------------------ 进度
            AppCard {
                width: parent.width
                height: statCol.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: statCol
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceSm

                    AppText {
                        text: qsTr("共 %1 张 · 已完成 %2 · 失败 %3")
                              .arg(BatchSr.totalCount).arg(BatchSr.doneCount)
                              .arg(BatchSr.failedCount)
                        variant: "subtitle"
                    }

                    Rectangle {
                        width: parent.width
                        height: 6
                        radius: 3
                        color: Theme.dividerStrong
                        opacity: BatchSr.totalCount > 0 ? 1 : 0
                        visible: opacity > 0
                        Behavior on opacity {
                            enabled: Theme.motionEnabled
                            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                        }
                        Rectangle {
                            width: parent.width * (BatchSr.doneCount + BatchSr.failedCount)
                                   / Math.max(1, BatchSr.totalCount)
                            height: parent.height
                            radius: parent.radius
                            color: BatchSr.failedCount > 0 ? Theme.warning : Theme.accent
                            Behavior on width {
                                enabled: Theme.motionEnabled
                                NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                            }
                        }
                    }

                    AppText {
                        visible: BatchSr.busy && BatchSr.currentName !== ""
                        text: qsTr("正在处理：%1（%2%）").arg(BatchSr.currentName)
                                                        .arg(BatchSr.currentPercent)
                        variant: "caption"
                        tone: "dim"
                        width: parent.width
                    }

                    AppText {
                        visible: BatchSr.error !== ""
                        text: BatchSr.error
                        Accessible.role: Accessible.AlertMessage
                        Accessible.name: text
                        variant: "caption"
                        tone: "danger"
                        wrap: true
                        width: parent.width
                    }
                }
            }

            // ------------------------------------------------------ 操作
            Flow {
                width: parent.width
                spacing: Theme.spaceSm

                AppButton {
                    text: BatchSr.running && !BatchSr.paused ? qsTr("暂停")
                                                             : (BatchSr.paused ? qsTr("继续")
                                                                              : qsTr("开始"))
                    enabled: BatchSr.canAttempt && BatchSr.totalCount > 0
                    onClicked: {
                        if (BatchSr.running && !BatchSr.paused)
                            BatchSr.pause()
                        else
                            BatchSr.start()
                    }
                }

                AppButton {
                    text: qsTr("取消")
                    variant: "secondary"
                    enabled: BatchSr.running || BatchSr.busy
                    onClicked: BatchSr.cancel()
                }

                AppButton {
                    text: qsTr("重试失败")
                    variant: "secondary"
                    enabled: BatchSr.failedCount > 0 && BatchSr.canAttempt
                    onClicked: BatchSr.retryFailed()
                }

                AppButton {
                    text: qsTr("清空")
                    variant: "ghost"
                    enabled: BatchSr.totalCount > 0 && !BatchSr.busy
                    onClicked: clearConfirm.open()
                }
            }

            // ------------------------------------------------------ 列表
            SectionHeader {
                width: parent.width
                text: qsTr("图片（%1）").arg(BatchSr.totalCount)
            }

            EmptyState {
                width: parent.width
                opacity: BatchSr.totalCount === 0 ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                iconName: "folder"
                title: qsTr("还没有图片")
                description: qsTr("选一个本地目录或导入图片，这里会列出待处理的图片。")
            }

            AppCard {
                width: parent.width
                height: Math.min(itemList.contentHeight, 420) + Theme.spaceLg * 2
                opacity: BatchSr.totalCount > 0 ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                ListView {
                    id: itemList
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    model: BatchSr.items
                    clip: true
                    spacing: Theme.spaceXs

                    delegate: AppListRow {
                        required property var modelData
                        width: itemList.width
                        iconName: modelData.state === 2 ? "check"
                                  : (modelData.state === 3 ? "info"
                                     : (modelData.state === 1 ? "sparkle" : "clock"))
                        title: modelData.name
                        danger: modelData.state === 3
                        subtitle: {
                            if (modelData.state === 3)
                                return modelData.error
                            if (modelData.state === 2)
                                return modelData.note !== ""
                                        ? modelData.note
                                        : qsTr("完成 · %1 ms").arg(Math.round(modelData.ms))
                            if (modelData.state === 1)
                                return qsTr("处理中 %1%").arg(BatchSr.currentPercent)
                            return qsTr("待处理")
                        }

                        AppIconButton {
                            iconName: "refresh"
                            accessibleName: qsTr("重试")
                            visible: modelData.state === 3
                            enabled: BatchSr.canAttempt
                            onClicked: BatchSr.retry(modelData.index)
                        }
                    }
                }
                AppScrollBar {
                    anchors.fill: itemList
                    target: itemList
                    horizontal: false
                }

            }
        }
    }

    ConfirmDialog {
        id: clearConfirm
        title: qsTr("清空列表")
        message: qsTr("将清空当前列表并丢弃进度，已写出的图片文件不会被删除。")
        confirmText: qsTr("清空")
        danger: true
        onConfirmed: BatchSr.clear()
    }

    Connections {
        target: BatchSr
        function onToast(text, tone) { Toasts.show(text, { tone: tone }) }
    }
}
