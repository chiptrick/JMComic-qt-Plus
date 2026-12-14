// 超分：模型选择 / 模型包安装卸载 / 推理后端 / Tile / 本地图片超分。
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "sr"
    property string pageTitle: qsTr("超分")

    // Qt 在 Android 上没有文件选择器：不给点不动的按钮
    readonly property bool noFilePicker: Qt.platform.os === "android"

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
        // 本地图片超分与「批量超分」页共用同一份列表：只刷新可用性，不重扫目录
        BatchSr.refreshAvailability()
    }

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

    Flickable {
        anchors.fill: parent
        contentHeight: body.implicitHeight + Theme.spaceXxl
        clip: true

        Column {
            id: body
            x: Theme.spaceMd
            width: parent.width - Theme.spaceMd * 2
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

            // ------------------------------------------------------ 本地图片超分
            SectionHeader { width: parent.width; text: qsTr("本地图片超分") }

            AppCard {
                width: parent.width
                height: localCol.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: localCol
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceSm

                    AppText {
                        width: parent.width
                        text: qsTr("导入本地图片后直接在这里超分；列表与「批量超分」页共用。")
                        variant: "caption"
                        tone: "dim"
                        wrap: true
                    }

                    AppText {
                        width: parent.width
                        text: BatchSr.canAttempt
                              ? qsTr("模型 %1 · %2×").arg(BatchSr.modelName).arg(BatchSr.scale)
                              : qsTr("超分不可用：%1").arg(BatchSr.unavailableReason)
                        variant: "caption"
                        tone: BatchSr.canAttempt ? "dim" : "danger"
                        wrap: true
                    }

                    Flow {
                        width: parent.width
                        spacing: Theme.spaceSm

                        AppButton {
                            text: qsTr("导入图片…")
                            variant: "secondary"
                            visible: !page.noFilePicker
                            enabled: !BatchSr.running && !BatchSr.busy
                            onClicked: filesDialog.open()
                        }
                        AppButton {
                            text: BatchSr.running && !BatchSr.paused ? qsTr("暂停")
                                     : (BatchSr.paused ? qsTr("继续") : qsTr("开始超分"))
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
                            text: qsTr("清空")
                            variant: "ghost"
                            enabled: BatchSr.totalCount > 0 && !BatchSr.busy
                            onClicked: BatchSr.clear()
                        }
                        AppButton {
                            text: qsTr("查看列表")
                            variant: "ghost"
                            onClicked: Nav.push("batchSr", {})
                        }
                    }

                    AppText {
                        width: parent.width
                        text: qsTr("共 %1 张 · 已完成 %2 · 失败 %3")
                              .arg(BatchSr.totalCount).arg(BatchSr.doneCount)
                              .arg(BatchSr.failedCount)
                        variant: "caption"
                        tone: "dim"
                    }

                    AppText {
                        width: parent.width
                        text: qsTr("输出目录：%1").arg(BatchSr.outputDir !== ""
                                                       ? BatchSr.outputDir
                                                       : qsTr("导入图片后自动指定"))
                        variant: "caption"
                        tone: "faint"
                        wrap: true
                    }

                    AppText {
                        width: parent.width
                        visible: BatchSr.error !== ""
                        text: BatchSr.error
                        Accessible.role: Accessible.AlertMessage
                        Accessible.name: text
                        variant: "caption"
                        tone: "danger"
                        wrap: true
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
                        width: parent.width
                        spacing: Theme.spaceSm
                        opacity: Sr.bench.loading ? 1 : 0
                        visible: opacity > 0
                        Behavior on opacity {
                            enabled: Theme.motionEnabled
                            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                        }
                        Repeater {
                            model: 3
                            delegate: Skeleton {
                                width: parent.width
                                height: Theme.touchMin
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

            // ------------------------------------------------------ 后端与 Tile
            SectionHeader { width: parent.width; text: qsTr("推理后端") }

            AppCard {
                width: parent.width
                height: backendCol.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: backendCol
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceMd

                    AppCombo {
                        width: parent.width
                        options: Sr.backends
                        optionValue: Sr.backendPref
                        onValuePicked: function(v) { if (v) Sr.setBackend(v) }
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

    ConfirmDialog {
        id: uninstallConfirm
        title: qsTr("卸载模型包")
        message: qsTr("将删除已下载的模型文件，需要时可在应用内重新下载。")
        confirmText: qsTr("卸载")
        danger: true
        onConfirmed: Sr.uninstallPackage(uninstallTarget.file, uninstallTarget.inPluginDir)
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
}
