// 设置：外观 / 字体 / 目录 / 入口。
//
// 只列真正生效的项；旧层 6 个只写不读的装饰控件与无信号的代理下拉不再出现。
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "settings"
    property string pageTitle: qsTr("设置")

    // Qt 在 Android 上没有目录选择器：这时不给一个点不动的按钮，改成手填路径
    readonly property bool noFolderPicker: Qt.platform.os === "android"

    // 目录修改是危险操作：先记下待改的路径，确认框点了「确认」才落盘
    property string pendingCacheDir: ""
    property string pendingDownloadDir: ""

    FolderDialog {
        id: cacheDialog
        title: qsTr("选择缓存目录")
        onAccepted: {
            page.pendingCacheDir = Settings.urlToPath(selectedFolder.toString())
            page.editCacheDir()
        }
    }

    FolderDialog {
        id: downloadDialog
        title: qsTr("选择下载目录")
        onAccepted: {
            page.pendingDownloadDir = Settings.urlToPath(selectedFolder.toString())
            page.editDownloadDir()
        }
    }

    function editCacheDir() {
        if (page.pendingCacheDir !== "" && page.pendingCacheDir !== Settings.cacheDir)
            cacheChangeConfirm.open()
        else
            page.pendingCacheDir = ""
    }

    function editDownloadDir() {
        if (page.pendingDownloadDir !== "" && page.pendingDownloadDir !== Settings.downloadDir)
            downloadChangeConfirm.open()
        else
            page.pendingDownloadDir = ""
    }

    // 改目录是危险操作（已有数据不会迁移）：确认框关闭时把输入框恢复成真实值，
    // 否则「取消」之后输入框还留着用户刚敲的路径，看着像改成功了。
    function syncDirFields() {
        cacheField.text = Qt.binding(function() { return Settings.cacheDir })
        downloadField.text = Qt.binding(function() { return Settings.downloadDir })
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

            // ------------------------------------------------------ 外观
            SectionHeader { width: parent.width; text: qsTr("外观") }

            AppCard {
                width: parent.width
                height: appearance.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: appearance
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceMd

                    AppText { text: qsTr("主题") }

                    Row {
                        spacing: Theme.spaceSm
                        Repeater {
                            model: [
                                { label: qsTr("跟随系统"), value: "system" },
                                { label: qsTr("深色"), value: "dark" },
                                { label: qsTr("浅色"), value: "light" }
                            ]
                            delegate: AppChip {
                                required property var modelData
                                text: modelData.label
                                selected: Settings.themeMode === modelData.value
                                onClicked: Settings.themeMode = modelData.value
                            }
                        }
                    }

                    AppText { text: qsTr("强调色") }

                    Row {
                        spacing: Theme.spaceSm
                        Repeater {
                            model: [
                                { label: qsTr("橙"), value: "orange" },
                                { label: qsTr("粉"), value: "pink" },
                                { label: qsTr("青"), value: "teal" }
                            ]
                            delegate: AppChip {
                                required property var modelData
                                text: modelData.label
                                selected: Settings.accentName === modelData.value
                                onClicked: Settings.accentName = modelData.value
                            }
                        }
                    }

                    AppText { text: qsTr("界面缩放") }
                    AppSlider {
                        width: parent.width
                        from: 0.85
                        to: 1.5
                        stepSize: 0.05
                        decimals: 2
                        value: Settings.fontScale
                        unit: "×"
                        onEdited: function(v) { Settings.fontScale = v }
                    }

                    // 动效开关：与系统「减少动效」取与。系统开启时开关只读，
                    // 避免用户以为能覆盖辅助功能设置。
                    AppListRow {
                        width: parent.width
                        title: qsTr("界面动效")
                        subtitle: Settings.systemReducedMotion
                                  ? qsTr("系统已开启减少动效，动画已停用")
                                  : (Settings.motionEnabled
                                     ? qsTr("保留淡入、翻页与加载动画")
                                     : qsTr("已关闭，所有状态直接显示"))
                        AppSwitch {
                            checked: Settings.motionEnabled
                            enabled: !Settings.systemReducedMotion
                            onToggled: Settings.motionEnabled = checked
                        }
                    }

                    // 语言切换：写入 ui.ini，并由 main.cpp 换 QTranslator、
                    // 更新 LayoutDirection 后 engine.retranslate() 即时生效。
                    AppText { text: qsTr("语言") }
                    Row {
                        spacing: Theme.spaceSm
                        Repeater {
                            model: [
                                { label: "中文", value: "zh_CN" },
                                { label: "English", value: "en_US" }
                            ]
                            delegate: AppChip {
                                required property var modelData
                                text: modelData.label
                                selected: Settings.language === modelData.value
                                onClicked: Settings.language = modelData.value
                            }
                        }
                    }
                }
            }

            // ------------------------------------------------------ 字体
            SectionHeader { width: parent.width; text: qsTr("字体") }

            AppCard {
                width: parent.width
                height: fontCol.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: fontCol
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceMd

                    AppListRow {
                        width: parent.width
                        title: qsTr("使用自定义字体")
                        subtitle: Settings.fontStatus
                        AppSwitch {
                            checked: Settings.customFont
                            onToggled: Settings.customFont = checked
                        }
                    }

                    AppCombo {
                        width: parent.width
                        visible: Settings.customFont
                        options: {
                            var out = []
                            for (var i = 0; i < Settings.fontFamilies.length; ++i)
                                out.push({ label: Settings.fontFamilies[i],
                                           value: Settings.fontFamilies[i] })
                            return out
                        }
                        optionValue: Settings.fontFamily
                        onValuePicked: function(v) { if (v) Settings.fontFamily = v }
                    }

                    AppText {
                        text: qsTr("字重")
                        visible: Settings.customFont
                    }
                    AppSlider {
                        width: parent.width
                        visible: Settings.customFont
                        from: 100
                        to: 900
                        stepSize: 100
                        value: Settings.fontWeight
                        onEdited: function(v) { Settings.fontWeight = v }
                    }

                    AppText {
                        text: qsTr("字号")
                        visible: Settings.customFont
                    }
                    AppSlider {
                        width: parent.width
                        visible: Settings.customFont
                        from: 8
                        to: 12
                        stepSize: 1
                        value: Settings.fontPointSize
                        unit: "pt"
                        onEdited: function(v) { Settings.fontPointSize = v }
                    }

                    AppButton {
                        text: qsTr("恢复默认字体")
                        variant: "ghost"
                        visible: Settings.customFont
                        onClicked: fontResetConfirm.open()
                    }
                }
            }

            // ------------------------------------------------------ 目录
            SectionHeader { width: parent.width; text: qsTr("目录") }

            AppCard {
                width: parent.width
                height: dirCol.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: dirCol
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceMd

                    AppText {
                        text: qsTr("缓存目录")
                        variant: "caption"
                        tone: "dim"
                    }

                    Row {
                        width: parent.width
                        spacing: Theme.spaceSm

                        TextField {
                            id: cacheField
                            Accessible.name: qsTr("缓存目录")
                            width: parent.width - cacheBrowseBtn.width - Theme.spaceSm
                            height: Theme.touchMin
                            text: Settings.cacheDir
                            placeholderText: Settings.cacheDirDefault
                            color: Theme.text
                            selectByMouse: true
                            font.pixelSize: Theme.fontBody
                            background: Rectangle {
                                radius: Theme.radiusMd
                                color: Theme.surface
                                border.width: 1
                                border.color: cacheField.activeFocus ? Theme.accent : Theme.divider
                            }
                            onEditingFinished: {
                                var p = text.trim()
                                if (p === "" || p === Settings.cacheDir) {
                                    text = Qt.binding(function() { return Settings.cacheDir })
                                    return
                                }
                                page.pendingCacheDir = p
                                cacheChangeConfirm.open()
                            }
                        }

                        AppButton {
                            id: cacheBrowseBtn
                            text: qsTr("浏览…")
                            variant: "secondary"
                            visible: !page.noFolderPicker
                            onClicked: cacheDialog.open()
                        }
                    }

                    AppListRow {
                        width: parent.width
                        title: qsTr("默认：%1").arg(Settings.cacheDirDefault)
                        AppButton {
                            text: qsTr("恢复默认")
                            variant: "ghost"
                            onClicked: cacheResetConfirm.open()
                        }
                    }

                    AppText {
                        text: qsTr("下载目录")
                        variant: "caption"
                        tone: "dim"
                    }

                    Row {
                        width: parent.width
                        spacing: Theme.spaceSm

                        TextField {
                            id: downloadField
                            Accessible.name: qsTr("下载目录")
                            width: parent.width - downloadBrowseBtn.width - Theme.spaceSm
                            height: Theme.touchMin
                            text: Settings.downloadDir
                            placeholderText: Settings.downloadDirDefault
                            color: Theme.text
                            selectByMouse: true
                            font.pixelSize: Theme.fontBody
                            background: Rectangle {
                                radius: Theme.radiusMd
                                color: Theme.surface
                                border.width: 1
                                border.color: downloadField.activeFocus ? Theme.accent : Theme.divider
                            }
                            onEditingFinished: {
                                var p = text.trim()
                                if (p === "" || p === Settings.downloadDir) {
                                    text = Qt.binding(function() { return Settings.downloadDir })
                                    return
                                }
                                page.pendingDownloadDir = p
                                downloadChangeConfirm.open()
                            }
                        }

                        AppButton {
                            id: downloadBrowseBtn
                            text: qsTr("浏览…")
                            variant: "secondary"
                            visible: !page.noFolderPicker
                            onClicked: downloadDialog.open()
                        }
                    }

                    AppListRow {
                        width: parent.width
                        title: qsTr("默认：%1").arg(Settings.downloadDirDefault)
                        AppButton {
                            text: qsTr("恢复默认")
                            variant: "ghost"
                            onClicked: downloadResetConfirm.open()
                        }
                    }
                }
            }

            // ------------------------------------------------------ 入口
            SectionHeader { width: parent.width; text: qsTr("更多") }

            Column {
                width: parent.width
                spacing: Theme.spaceXs

                AppListRow {
                    width: parent.width
                    iconName: "server"
                    title: qsTr("分流与节点")
                    clickable: true
                    onClicked: Nav.push("proxy", {})
                }
                AppListRow {
                    width: parent.width
                    iconName: "sparkle"
                    title: qsTr("超分")
                    clickable: true
                    onClicked: Nav.push("sr", {})
                }
                AppListRow {
                    width: parent.width
                    iconName: "info"
                    title: qsTr("关于")
                    subtitle: qsTr("版本 %1").arg(Settings.version)
                    clickable: true
                    onClicked: Nav.push("about", {})
                }
            }
        }
    }

    ConfirmDialog {
        id: fontResetConfirm
        title: qsTr("恢复默认字体")
        message: qsTr("将放弃自定义字体设置。")
        confirmText: qsTr("恢复")
        onConfirmed: Settings.resetFont()
    }

    ConfirmDialog {
        id: cacheChangeConfirm
        title: qsTr("修改缓存目录")
        message: qsTr("缓存目录将改为「%1」。已有缓存不会迁移，新缓存将写入新目录。")
                 .arg(page.pendingCacheDir)
        confirmText: qsTr("修改")
        danger: true
        onConfirmed: Settings.setCacheDir(page.pendingCacheDir)
        onClosed: {
            page.pendingCacheDir = ""
            page.syncDirFields()
        }
    }

    ConfirmDialog {
        id: downloadChangeConfirm
        title: qsTr("修改下载目录")
        message: qsTr("下载目录将改为「%1」。已下载的文件不会迁移，新任务将写入新目录。")
                 .arg(page.pendingDownloadDir)
        confirmText: qsTr("修改")
        danger: true
        onConfirmed: Settings.setDownloadDir(page.pendingDownloadDir)
        onClosed: {
            page.pendingDownloadDir = ""
            page.syncDirFields()
        }
    }

    ConfirmDialog {
        id: cacheResetConfirm
        title: qsTr("恢复默认缓存目录")
        message: qsTr("已有缓存不会迁移，新缓存将写入默认目录。")
        confirmText: qsTr("恢复")
        danger: true
        onConfirmed: Settings.resetCacheDir()
        onClosed: page.syncDirFields()
    }

    ConfirmDialog {
        id: downloadResetConfirm
        title: qsTr("恢复默认下载目录")
        message: qsTr("已下载的文件不会迁移，新任务将写入默认目录。")
        confirmText: qsTr("恢复")
        danger: true
        onConfirmed: Settings.resetDownloadDir()
        onClosed: page.syncDirFields()
    }

    Connections {
        target: Settings
        function onToast(text, tone) { Toasts.show(text, { tone: tone }) }
    }
}
