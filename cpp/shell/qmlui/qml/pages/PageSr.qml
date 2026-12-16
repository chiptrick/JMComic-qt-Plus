// 超分：模型选择 / 模型包安装卸载 / 推理后端 / Tile / 模型测速 / 批量超分。
//
// 批量超分原先独立成页（我的 → 批量超分），现合并进本页的「批量超分」页签：
// 对一个本地目录或导入的图片逐张超分，支持暂停 / 取消 / 失败重试。
// 目录选择：桌面走 QtQuick.Dialogs 的 FolderDialog；Android 没有可用的目录选择器，
// 这时不给一个点不动的按钮，而是如实说明并提供「已下载目录」候选列表 + 手填路径。
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "sr"
    property string pageTitle: qsTr("超分")

    // 0 = 模型与设置，1 = 批量超分
    property int tab: 0

    // Qt 在 Android 上没有目录选择器
    readonly property bool noFolderPicker: Qt.platform.os === "android"

    // 测速范围：installed | all | group
    property string benchScope: "installed"
    property string benchGroup: ""

    readonly property int benchTargetCount: {
        if (page.benchScope === "group") {
            for (var i = 0; i < Sr.bench.groups.length; ++i) {
                if (Sr.bench.groups[i].value === page.benchGroup)
                    return Sr.bench.groups[i].count
            }
            return 0
        }
        return Sr.bench.scopeCounts[page.benchScope] || 0
    }

    Component.onCompleted: {
        Sr.refresh()
        Sr.bench.reload()
        // 枚举 GPU 会建一次 Vulkan 实例：只在打开这个页面时做，列表页不碰
        Sr.refreshGpuDevices()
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

    // 模型包在下载/校验时轮询进度；测速是后台任务，同样靠轮询取快照
    Timer {
        interval: 500
        repeat: true
        running: page.visible && (Sr.anyActive || Sr.busy || Sr.bench.running
                                  || Sr.bench.loading)
        onTriggered: {
            Sr.poll()
            Sr.bench.poll()
        }
    }

    Column {
        anchors.fill: parent
        anchors.margins: Theme.spaceMd
        spacing: Theme.spaceMd

        Flow {
            width: parent.width
            spacing: Theme.spaceSm

            AppChip {
                text: qsTr("模型与设置")
                selected: page.tab === 0
                onClicked: page.tab = 0
            }
            AppChip {
                text: qsTr("批量超分（%1）").arg(BatchSr.totalCount)
                selected: page.tab === 1
                onClicked: page.tab = 1
            }
        }

        Flickable {
            id: srView
            width: parent.width
            height: parent.height - y
            contentHeight: body.implicitHeight + Theme.spaceXxl
            clip: true
            opacity: page.tab === 0 ? 1 : 0
            visible: opacity > 0
            Behavior on opacity {
                enabled: Theme.motionEnabled
                NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
            }

            Column {
                id: body
                width: srView.width
                spacing: Theme.spaceMd

            AppCard {
                width: parent.width
                height: statusCol.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: statusCol
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceXs

                    AppText {
                        text: qsTr("当前模型：%1").arg(Sr.currentModel !== "" ? Sr.currentModel
                                                                              : qsTr("未选择"))
                        variant: "subtitle"
                    }
                    AppText {
                        text: qsTr("后端：%1").arg(Sr.backendLabel)
                        tone: "dim"
                    }
                    AppText {
                        text: Sr.backendDetail
                        variant: "caption"
                        tone: "dim"
                        wrap: true
                        width: parent.width
                        visible: Sr.backendDetail !== ""
                    }
                    AppText {
                        text: Sr.status
                        variant: "caption"
                        tone: "dim"
                        wrap: true
                        width: parent.width
                        visible: Sr.status !== ""
                    }
                }
            }

            // ------------------------------------------------------ 推理后端与 Tile
            SectionHeader { width: parent.width; text: qsTr("推理后端") }

            AppCard {
                width: parent.width
                height: backendCol.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: backendCol
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceMd

                    // 后端直接平铺成选项：CPU 推理与 NPU/GPU 一样一眼可见、一点即切，
                    // 不再藏在收起的下拉里（Android 上 NPU 不可用时尤其需要直接选 CPU）。
                    Flow {
                        width: parent.width
                        spacing: Theme.spaceSm

                        Repeater {
                            model: Sr.backends
                            delegate: AppChip {
                                required property var modelData
                                text: modelData.label
                                selected: Sr.backendPref === modelData.value
                                onClicked: Sr.setBackend(modelData.value)
                            }
                        }
                    }

                    AppText {
                        text: qsTr("CPU 推理兼容所有设备；NPU / GPU 不可用时自动回退 CPU。")
                        variant: "caption"
                        tone: "dim"
                        wrap: true
                        width: parent.width
                    }

                    AppText { text: qsTr("Tile 大小（0 = 自动，当前模型建议 %1）").arg(Sr.tileForModel) }
                    AppSlider {
                        width: parent.width
                        from: 0
                        to: 512
                        stepSize: 32
                        value: Sr.tilePreference
                        onEdited: function(v) { Sr.setTile(v) }
                    }
                }
            }

            // ------------------------------------------------------ 已安装模型
            SectionHeader { width: parent.width; text: qsTr("可用模型") }

            AppCard {
                width: parent.width
                height: Math.min(modelList.contentHeight, 320) + Theme.spaceLg * 2

                ListView {
                    id: modelList
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    model: Sr.models
                    clip: true
                    spacing: Theme.spaceXs

                    delegate: AppListRow {
                        required property var modelData
                        width: modelList.width
                        iconName: modelData.name === Sr.currentModel ? "check" : "sparkle"
                        title: modelData.name
                        subtitle: qsTr("%1 · %2× · 降噪 %3 · tile %4")
                                   .arg(modelData.arch).arg(modelData.scale)
                                   .arg(modelData.denoise).arg(modelData.tile)
                        clickable: true
                        onClicked: Sr.selectModel(modelData.name)
                    }
                }
                AppScrollBar {
                    anchors.fill: modelList
                    target: modelList
                    horizontal: false
                }

            }

            // ------------------------------------------------------ 模型测速
            SectionHeader {
                width: parent.width
                text: qsTr("模型测速")
                actionText: qsTr("清空结果")
                onActionClicked: Sr.bench.clear()
            }

            AppCard {
                width: parent.width
                height: benchCol.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: benchCol
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceMd

                    AppText {
                        text: Sr.bench.legendText
                        variant: "caption"
                        tone: "dim"
                        wrap: true
                        width: parent.width
                    }

                    AppText { text: qsTr("测试范围") }

                    Flow {
                        width: parent.width
                        spacing: Theme.spaceSm

                        AppChip {
                            text: qsTr("已安装")
                            height: Theme.touchMin
                            selected: page.benchScope === "installed"
                            interactive: !Sr.bench.running
                            onClicked: page.benchScope = "installed"
                        }
                        AppChip {
                            text: qsTr("全部模型")
                            height: Theme.touchMin
                            selected: page.benchScope === "all"
                            interactive: !Sr.bench.running
                            onClicked: page.benchScope = "all"
                        }
                        AppChip {
                            text: qsTr("按分组")
                            height: Theme.touchMin
                            selected: page.benchScope === "group"
                            interactive: !Sr.bench.running
                            onClicked: page.benchScope = "group"
                        }
                    }

                    AppCombo {
                        width: parent.width
                        visible: page.benchScope === "group"
                        options: Sr.bench.groups
                        optionValue: page.benchGroup
                        onValuePicked: function(v) { if (v) page.benchGroup = v }
                        onVisibleChanged: {
                            if (visible && page.benchGroup === "" && Sr.bench.groups.length > 0)
                                page.benchGroup = Sr.bench.groups[0].value
                        }
                    }

                    AppText {
                        text: qsTr("将测试 %1 个模型 · 单块 %2×%2").arg(page.benchTargetCount)
                                                                    .arg(Sr.bench.tile)
                        variant: "caption"
                        tone: "dim"
                        wrap: true
                        width: parent.width
                    }

                    Row {
                        spacing: Theme.spaceSm

                        AppButton {
                            text: qsTr("开始测速")
                            iconName: "speed"
                            enabled: !Sr.bench.running && !Sr.bench.loading
                                     && page.benchTargetCount > 0
                            onClicked: Sr.bench.start(page.benchScope, page.benchGroup)
                        }
                        AppButton {
                            text: Sr.bench.cancelling ? qsTr("正在停止…") : qsTr("停止")
                            variant: "danger"
                            visible: Sr.bench.running
                            enabled: !Sr.bench.cancelling
                            onClicked: Sr.bench.cancel()
                        }
                        AppButton {
                            text: qsTr("重新枚举硬件")
                            variant: "ghost"
                            enabled: !Sr.bench.running
                            onClicked: Sr.bench.reload()
                        }
                    }

                    AppText {
                        text: Sr.bench.statusText
                        tone: Sr.bench.running ? "accent" : "dim"
                        wrap: true
                        width: parent.width
                    }

                    ProgressBar {
                        id: benchBar
                        width: parent.width
                        visible: Sr.bench.running
                        from: 0
                        to: Math.max(1, Sr.bench.total)
                        value: Sr.bench.done
                        Behavior on value {
                            enabled: Theme.motionEnabled
                            NumberAnimation { duration: Theme.durationFast }
                        }
                        Accessible.role: Accessible.ProgressBar
                        Accessible.name: qsTr("超分测速进度 %1/%2").arg(Sr.bench.done).arg(Sr.bench.total)
                        background: Rectangle {
                            implicitHeight: 6
                            radius: Theme.radiusSm
                            color: Theme.surfaceAlt
                        }
                        contentItem: Item {
                            implicitHeight: 6
                            Rectangle {
                                width: benchBar.visualPosition * benchBar.width
                                height: parent.height
                                radius: Theme.radiusSm
                                color: Theme.accent
                            }
                        }
                    }

                    Row {
                        width: parent.width
                        spacing: Theme.spaceSm
                        visible: Sr.bench.hasPending && !Sr.bench.running

                        AppText {
                            text: qsTr("上次测试未完成，还剩 %1 个模型").arg(Sr.bench.pendingCount)
                            tone: "dim"
                            anchors.verticalCenter: parent.verticalCenter
                            width: Math.max(0, parent.width - resumeBtn.width
                                            - dismissBtn.width - Theme.spaceSm * 2)
                        }
                        AppButton {
                            id: resumeBtn
                            text: qsTr("继续测试")
                            variant: "secondary"
                            onClicked: Sr.bench.resume()
                        }
                        AppButton {
                            id: dismissBtn
                            text: qsTr("忽略")
                            variant: "ghost"
                            onClicked: Sr.bench.dismissPending()
                        }
                    }

                    Row {
                        width: parent.width
                        spacing: Theme.spaceSm
                        opacity: Sr.bench.rows.length > 0 ? 1 : 0
                        visible: opacity > 0
                        Behavior on opacity {
                            enabled: Theme.motionEnabled
                            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                        }
                        AppText {
                            text: qsTr("结果（%1）").arg(Sr.bench.rows.length)
                            anchors.verticalCenter: parent.verticalCenter
                            width: Math.max(0, parent.width - sortBtn.width - Theme.spaceSm)
                        }
                        AppButton {
                            id: sortBtn
                            text: Sr.bench.sortFastest ? qsTr("排序：最快优先")
                                                       : qsTr("排序：目录顺序")
                            variant: "ghost"
                            onClicked: Sr.bench.sortFastest = !Sr.bench.sortFastest
                        }
                    }

                    Column {
                        id: benchSkeleton
                        width: parent.width
                        spacing: Theme.spaceSm
                        opacity: Sr.bench.loading ? 1 : 0
                        visible: opacity > 0
                        property bool regressIgnore: true
                        Behavior on opacity {
                            enabled: Theme.motionEnabled
                            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                        }
                        Repeater {
                            model: 2
                            delegate: AppCard {
                                width: benchSkeleton.width
                                height: benchRowSkel.implicitHeight + Theme.spaceLg * 2

                                Column {
                                    id: benchRowSkel
                                    anchors.fill: parent
                                    anchors.margins: Theme.spaceLg
                                    spacing: Theme.spaceXs

                                    Row {
                                        width: parent.width
                                        spacing: Theme.spaceSm

                                        Skeleton {
                                            width: Math.round(parent.width * 0.45)
                                            height: Theme.fontBody
                                        }
                                        Skeleton {
                                            width: Math.round(48 * Theme.fontScale)
                                            height: Theme.fontBody
                                        }
                                    }
                                    Skeleton {
                                        width: Math.round(parent.width * 0.65)
                                        height: Theme.fontCaption
                                    }
                                    Row {
                                        spacing: Theme.spaceXs

                                        Repeater {
                                            model: 3
                                            delegate: Skeleton {
                                                width: Math.round(64 * Theme.fontScale)
                                                height: Theme.touchMin - 8
                                                radius: Theme.radiusSm
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }

                    EmptyState {
                        width: parent.width
                        opacity: !Sr.bench.loading && Sr.bench.rows.length === 0 ? 1 : 0
                        visible: opacity > 0
                        Behavior on opacity {
                            enabled: Theme.motionEnabled
                            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                        }
                        iconName: "speed"
                        title: qsTr("还没有测速结果")
                        description: qsTr("选好范围后开始测速；结果会自动保存，换显卡或换设备后自动作废。")
                    }

                    // ListView + 滚动条包在普通 Item 里：AppScrollBar 用了 anchors.fill，
                    // 直接当 Column 子项会让 Qt 报 "Cannot specify ... anchors ... Column
                    // will not function"，整列停止排版，测速结果就会盖在后续卡片上。
                    Item {
                        id: benchListBox
                        width: parent.width
                        height: benchList.height

                        ListView {
                            id: benchList
                            width: parent.width
                            height: Math.min(contentHeight, 480)
                            opacity: Sr.bench.rows.length > 0 ? 1 : 0
                            visible: opacity > 0
                            Behavior on opacity {
                                enabled: Theme.motionEnabled
                                NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                            }
                            model: Sr.bench.rows
                            clip: true
                            spacing: Theme.spaceSm

                            delegate: AppCard {
                                required property var modelData
                                width: benchList.width
                                height: benchRowCol.implicitHeight + Theme.spaceLg * 2

                                Column {
                                    id: benchRowCol
                                    anchors.fill: parent
                                    anchors.margins: Theme.spaceLg
                                    spacing: Theme.spaceXs

                                    Row {
                                        width: parent.width
                                        spacing: Theme.spaceSm

                                        AppText {
                                            text: modelData.model
                                            tone: modelData.state === "failed" ? "danger" : "text"
                                            width: Math.max(0, parent.width - bestText.implicitWidth
                                                            - Theme.spaceSm)
                                        }
                                        AppText {
                                            id: bestText
                                            text: modelData.bestText
                                            tone: "accent"
                                            visible: modelData.bestText !== ""
                                        }
                                    }

                                    AppText {
                                        text: modelData.detail
                                        variant: "caption"
                                        tone: "dim"
                                        width: parent.width
                                        visible: modelData.detail !== ""
                                    }

                                    Flow {
                                        width: parent.width
                                        spacing: Theme.spaceXs
                                        visible: modelData.cells.length > 0
                                                 && modelData.state !== "missing"
                                                 && modelData.state !== "queued"

                                        Repeater {
                                            model: modelData.cells
                                            delegate: AppChip {
                                                required property var modelData
                                                interactive: false
                                                selected: modelData.best
                                                text: {
                                                    switch (modelData.state) {
                                                    case "ok":
                                                        return "%1 %2".arg(modelData.shortLabel)
                                                                       .arg(modelData.msText)
                                                    case "failed":
                                                        return qsTr("%1 失败").arg(modelData.shortLabel)
                                                    case "unavailable":
                                                        return qsTr("%1 不可用").arg(modelData.shortLabel)
                                                    case "testing":
                                                        return qsTr("%1 测试中…").arg(modelData.shortLabel)
                                                    case "queued":
                                                        return qsTr("%1 排队").arg(modelData.shortLabel)
                                                    default:
                                                        return modelData.shortLabel
                                                    }
                                                }
                                            }
                                        }
                                    }

                                    AppText {
                                        text: modelData.note
                                        variant: "caption"
                                        tone: modelData.state === "failed" ? "danger" : "dim"
                                        wrap: true
                                        width: parent.width
                                        visible: modelData.note !== ""
                                    }
                                }
                            }
                        }
                        AppScrollBar {
                            anchors.fill: benchList
                            target: benchList
                            horizontal: false
                        }
                    }

                }
            }

            // ------------------------------------------------------ 硬件
            SectionHeader { width: parent.width; text: qsTr("硬件") }

            AppCard {
                width: parent.width
                height: hwCol.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: hwCol
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceMd

                    AppListRow {
                        width: parent.width
                        title: qsTr("Vulkan 加速")
                        subtitle: qsTr("关闭后只用 CPU 推理（排查驱动问题时用）")
                        AppSwitch {
                            checked: Sr.vulkanEnabled
                            onToggled: Sr.setVulkanEnabled(checked)
                        }
                    }

                    AppText { text: qsTr("GPU 设备") }
                    AppCombo {
                        width: parent.width
                        options: {
                            var out = [{ label: qsTr("自动（独显优先）"), value: -1 }]
                            for (var i = 0; i < Sr.gpuDevices.length; ++i) {
                                var d = Sr.gpuDevices[i]
                                var idx = parseInt(String(d.id).replace("gpu", ""))
                                out.push({
                                    label: d.label + (d.available ? "" : qsTr("（不可用）")),
                                    value: isNaN(idx) ? -1 : idx
                                })
                            }
                            return out
                        }
                        optionValue: Sr.gpuDevice
                        onValuePicked: function(v) {
                            if (v !== null && v !== undefined)
                                Sr.setGpuDevice(v)
                        }
                    }

                    AppButton {
                        text: qsTr("重新枚举 GPU")
                        variant: "ghost"
                        onClicked: Sr.refreshGpuDevices()
                    }

                    AppText { text: qsTr("CPU 线程数（0 = 自动）") }
                    AppSlider {
                        width: parent.width
                        from: 0
                        to: 16
                        stepSize: 1
                        value: Sr.cpuThreads
                        onEdited: function(v) { Sr.setCpuThreads(v) }
                    }

                    AppText {
                        text: qsTr("改动会在下一次推理时生效（当前会话会被释放重建）。")
                        variant: "caption"
                        tone: "dim"
                        wrap: true
                        width: parent.width
                    }
                }
            }

            // ------------------------------------------------------ 模型包
            SectionHeader {
                width: parent.width
                text: qsTr("模型包")
                actionText: qsTr("刷新清单")
                onActionClicked: Sr.refreshManifest()
            }

            AppCard {
                width: parent.width
                height: Math.min(pkgList.contentHeight, 420) + Theme.spaceLg * 2

                ListView {
                    id: pkgList
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    model: Sr.packages
                    clip: true
                    spacing: Theme.spaceXs

                    delegate: AppListRow {
                        required property var modelData
                        width: pkgList.width
                        iconName: modelData.installed ? "check" : "download"
                        title: modelData.name
                        subtitle: modelData.state === "downloading"
                                   ? qsTr("下载中 %1%").arg(Math.max(0, modelData.progress))
                                   : (modelData.state === "verifying" ? qsTr("校验中…")
                                      : (modelData.error !== "" ? modelData.error
                                                                : qsTr("%1 · %2×")
                                                                  .arg(modelData.arch)
                                                                  .arg(modelData.scale)))

                        AppButton {
                            text: modelData.installed ? qsTr("卸载") : qsTr("安装")
                            variant: modelData.installed ? "ghost" : "secondary"
                            enabled: !Sr.busy
                            onClicked: {
                                if (modelData.installed) {
                                    uninstallTarget.file = modelData.file
                                    uninstallTarget.inPluginDir = modelData.inPluginDir
                                    uninstallConfirm.open()
                                } else {
                                    Sr.installPackage(modelData.file)
                                }
                            }
                        }
                    }
                }
                AppScrollBar {
                    anchors.fill: pkgList
                    target: pkgList
                    horizontal: false
                }

            }
        }
        }

        // ------------------------------------------------------ 批量超分
        Flickable {
            id: batchView
            width: parent.width
            height: parent.height - y
            contentHeight: batchBody.implicitHeight + Theme.spaceXxl
            clip: true
            opacity: page.tab === 1 ? 1 : 0
            visible: opacity > 0
            Behavior on opacity {
                enabled: Theme.motionEnabled
                NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
            }

            Column {
                id: batchBody
                width: batchView.width
                spacing: Theme.spaceMd

                // ------------------------------------------------------ 可用性
                AppCard {
                    width: parent.width
                    height: batchStatusCol.implicitHeight + Theme.spaceLg * 2

                    Column {
                        id: batchStatusCol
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
                            height: Math.round(6 * Theme.fontScale)
                            radius: height / 2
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
    }

    ConfirmDialog {
        id: uninstallConfirm
        title: qsTr("卸载模型包")
        message: qsTr("将删除已下载的模型文件，需要时可在应用内重新下载。")
        confirmText: qsTr("卸载")
        danger: true
        onConfirmed: Sr.uninstallPackage(uninstallTarget.file, uninstallTarget.inPluginDir)
    }

    ConfirmDialog {
        id: clearConfirm
        title: qsTr("清空列表")
        message: qsTr("将清空当前列表并丢弃进度，已写出的图片文件不会被删除。")
        confirmText: qsTr("清空")
        danger: true
        onConfirmed: BatchSr.clear()
    }

    QtObject {
        id: uninstallTarget
        property string file: ""
        property bool inPluginDir: false
    }

    Connections {
        target: Sr
        function onToast(text, tone) { Toasts.show(text, { tone: tone }) }
    }

    Connections {
        target: Sr.bench
        function onToast(text, tone) { Toasts.show(text, { tone: tone }) }
    }

    Connections {
        target: BatchSr
        function onToast(text, tone) { Toasts.show(text, { tone: tone }) }
    }
}
