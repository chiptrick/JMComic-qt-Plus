// 网络存储：节点增删 + 校验/探测 + WebDAV 浏览与下载。
//
// 能力边界如实表达：只有 WebDAV 节点画「浏览」入口；本地目录 / SMB 共享只给说明文字，
// 不留点不动的按钮。下载落在应用数据目录的 nas/ 下，覆盖已有文件前必须确认。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "nas"
    property string pageTitle: qsTr("网络存储")

    Component.onCompleted: Nas.reload()

    // 文件行点「下载」：本地已有同名文件时先确认覆盖。
    function startDownload(entry) {
        if (Nas.localExists(entry.name)) {
            dlTarget.name = entry.name
            dlTarget.url = entry.url
            dlTarget.size = entry.size
            overwriteConfirm.open()
        } else {
            Nas.download(entry.name, entry.url, entry.size, false)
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

            // -------------------------------------------------- 节点列表
            Column {
                width: parent.width
                spacing: Theme.spaceMd
                opacity: !Nas.browsing ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                AppCard {
                    width: parent.width
                    height: note.implicitHeight + Theme.spaceLg * 2

                    AppText {
                        id: note
                        anchors.fill: parent
                        anchors.margins: Theme.spaceLg
                        text: qsTr("WebDAV 节点可以浏览目录，并把文件下载到应用数据目录的 nas/ 下。"
                                   + "本地目录与 SMB 共享只做可用性校验——SMB 需要先在系统里映射网络驱动器。")
                        tone: "dim"
                        wrap: true
                    }
                }

                SectionHeader {
                    width: parent.width
                    text: qsTr("节点（%1）").arg(Nas.nodes.length)
                    actionText: qsTr("新增")
                    onActionClicked: addDialog.open()
                }

                EmptyState {
                    width: parent.width
                    opacity: Nas.nodes.length === 0 ? 1 : 0
                    visible: opacity > 0
                    Behavior on opacity {
                        enabled: Theme.motionEnabled
                        NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                    }
                    iconName: "server"
                    title: qsTr("还没有节点")
                    description: qsTr("点「新增」添加本地目录或网络存储节点。")
                }

                // ListView + 滚动条包在普通 Item 里：滚动条用 anchors.fill，直接当 Column
                    // 子项会让 Column 停止排版，标题/卡片会互相重叠。
                Item {
                    width: parent.width
                    height: nodeList.height

                    ListView {
                        id: nodeList
                        width: parent.width
                        height: Math.min(contentHeight, 420)
                        opacity: Nas.nodes.length > 0 ? 1 : 0
                        visible: opacity > 0
                        Behavior on opacity {
                            enabled: Theme.motionEnabled
                            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                        }
                        model: Nas.nodes
                        clip: true
                        spacing: Theme.spaceXs

                        delegate: AppListRow {
                            required property var modelData
                            width: nodeList.width
                            iconName: modelData.ok ? "check" : "server"
                            title: modelData.name
                            subtitle: "%1 · %2\n%3".arg(modelData.typeLabel).arg(modelData.target)
                                                 .arg(modelData.status)
                                     + (modelData.hint !== "" ? "\n" + modelData.hint : "")

                            Row {
                                spacing: Theme.spaceXs

                                AppIconButton {
                                    iconName: "folder"
                                    accessibleName: qsTr("打开目录")
                                    visible: modelData.browsable
                                    enabled: !Nas.busy
                                    onClicked: Nas.openNode(modelData.id)
                                }
                                AppIconButton {
                                    iconName: "refresh"
                                    accessibleName: qsTr("刷新连接")
                                    enabled: !Nas.busy
                                    onClicked: Nas.probe(modelData.id)
                                }
                                AppIconButton {
                                    iconName: "trash"
                                    accessibleName: qsTr("删除节点")
                                    onClicked: {
                                        removeTarget.id = modelData.id
                                        removeConfirm.open()
                                    }
                                }
                            }
                        }
                    }
                    AppScrollBar {
                        anchors.fill: nodeList
                        target: nodeList
                        horizontal: false
                    }
                }

            }

            // -------------------------------------------------- WebDAV 浏览
            Column {
                width: parent.width
                spacing: Theme.spaceMd
                opacity: Nas.browsing ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                Row {
                    width: parent.width
                    spacing: Theme.spaceSm

                    AppButton {
                        text: qsTr("返回节点")
                        variant: "ghost"
                        iconName: "back"
                        onClicked: Nas.closeBrowse()
                    }
                    AppButton {
                        text: qsTr("上一级")
                        variant: "secondary"
                        enabled: Nas.canGoUp && !Nas.listing
                        onClicked: Nas.goUp()
                    }
                    AppButton {
                        text: qsTr("刷新")
                        variant: "ghost"
                        iconName: "refresh"
                        enabled: !Nas.listing
                        onClicked: Nas.refreshDir()
                    }
                }

                AppCard {
                    width: parent.width
                    height: pathCol.implicitHeight + Theme.spaceLg * 2

                    Column {
                        id: pathCol
                        anchors.fill: parent
                        anchors.margins: Theme.spaceLg
                        spacing: Theme.spaceXs

                        AppText {
                            width: parent.width
                            text: Nas.browseNodeName
                            variant: "subtitle"
                        }
                        AppText {
                            width: parent.width
                            text: Nas.browseUrl
                            variant: "caption"
                            tone: "dim"
                            wrap: true
                        }
                    }
                }

                AppText {
                    width: parent.width
                    opacity: Nas.listing ? 1 : 0
                    visible: opacity > 0
                    Behavior on opacity {
                        enabled: Theme.motionEnabled
                        NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                    }
                    text: qsTr("正在读取目录…")
                    tone: "dim"
                }

                EmptyState {
                    width: parent.width
                    opacity: !Nas.listing && Nas.listError !== "" ? 1 : 0
                    visible: opacity > 0
                    Behavior on opacity {
                        enabled: Theme.motionEnabled
                        NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                    }
                    iconName: "info"
                    tone: "danger"
                    title: qsTr("读取目录失败")
                    description: Nas.listError
                    actionText: qsTr("重试")
                    onActionClicked: Nas.refreshDir()
                }

                EmptyState {
                    width: parent.width
                    opacity: !Nas.listing && Nas.listError === "" && Nas.entries.length === 0 ? 1 : 0
                    visible: opacity > 0
                    Behavior on opacity {
                        enabled: Theme.motionEnabled
                        NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                    }
                    iconName: "folder"
                    title: qsTr("这个目录是空的")
                }

                // ListView + 滚动条包在普通 Item 里：滚动条用 anchors.fill，直接当 Column
                    // 子项会让 Column 停止排版，标题/卡片会互相重叠。
                Item {
                    width: parent.width
                    height: entryList.height

                    ListView {
                        id: entryList
                        width: parent.width
                        height: Math.min(contentHeight, 480)
                        opacity: Nas.entries.length > 0 ? 1 : 0
                        visible: opacity > 0
                        Behavior on opacity {
                            enabled: Theme.motionEnabled
                            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                        }
                        model: Nas.entries
                        clip: true
                        spacing: Theme.spaceXs

                        delegate: AppListRow {
                            required property var modelData
                            required property int index
                            width: entryList.width
                            clickable: modelData.isDir
                            iconName: modelData.isDir ? "folder" : "layers"
                            title: modelData.name
                            subtitle: modelData.isDir
                                       ? qsTr("目录")
                                       : (modelData.modified !== ""
                                          ? qsTr("%1 · %2").arg(modelData.sizeText)
                                                               .arg(modelData.modified)
                                          : modelData.sizeText)
                            onClicked: Nas.openEntry(index)

                            AppIconButton {
                                iconName: "download"
                                accessibleName: qsTr("下载文件")
                                visible: !modelData.isDir
                                enabled: !Nas.transferring
                                onClicked: page.startDownload(modelData)
                            }
                        }
                    }
                    AppScrollBar {
                        anchors.fill: entryList
                        target: entryList
                        horizontal: false
                    }
                }


                // 下载进度：可取消、失败可重试。
                AppCard {
                    width: parent.width
                    height: transferCol.implicitHeight + Theme.spaceLg * 2
                    visible: Nas.transferState !== "idle"

                    Column {
                        id: transferCol
                        anchors.fill: parent
                        anchors.margins: Theme.spaceLg
                        spacing: Theme.spaceSm

                        AppText {
                            width: parent.width
                            text: qsTr("下载：%1").arg(Nas.transferName)
                            variant: "subtitle"
                            wrap: true
                        }

                        ProgressBar {
                            id: dlBar
                            width: parent.width
                            visible: Nas.transferState === "running"
                            from: 0
                            to: 100
                            value: Nas.transferPercent
                            Behavior on value {
                                enabled: Theme.motionEnabled
                                NumberAnimation { duration: Theme.durationFast }
                            }
                            Accessible.role: Accessible.ProgressBar
                            Accessible.name: qsTr("NAS 传输进度 %1%").arg(Math.round(Nas.transferPercent))
                            background: Rectangle {
                                implicitHeight: Math.round(6 * Theme.fontScale)
                                radius: Theme.radiusSm
                                color: Theme.surfaceAlt
                            }
                            contentItem: Item {
                                implicitHeight: Math.round(6 * Theme.fontScale)
                                Rectangle {
                                    width: dlBar.visualPosition * dlBar.width
                                    height: parent.height
                                    radius: Theme.radiusSm
                                    color: Theme.accent
                                }
                            }
                        }

                        AppText {
                            width: parent.width
                            text: Nas.transferText
                            tone: Nas.transferState === "failed" ? "danger"
                                  : (Nas.transferState === "done" ? "success" : "dim")
                            wrap: true
                        }

                        Row {
                            spacing: Theme.spaceSm

                            AppButton {
                                text: qsTr("取消")
                                variant: "danger"
                                visible: Nas.transferring
                                onClicked: Nas.cancelDownload()
                            }
                            AppButton {
                                text: qsTr("重试")
                                variant: "secondary"
                                visible: Nas.canRetry
                                onClicked: Nas.retryDownload()
                            }
                        }
                    }
                }
            }
        }
    }

    QtObject {
        id: removeTarget
        property string id: ""
    }

    QtObject {
        id: dlTarget
        property string name: ""
        property string url: ""
        property int size: 0
    }

    ConfirmDialog {
        id: removeConfirm
        title: qsTr("删除节点")
        message: qsTr("将删除这个网络存储节点配置。")
        confirmText: qsTr("删除")
        danger: true
        onConfirmed: Nas.remove(removeTarget.id)
    }

    ConfirmDialog {
        id: overwriteConfirm
        title: qsTr("覆盖已有文件")
        message: qsTr("本地已存在同名文件「%1」，下载完成后会覆盖它。").arg(dlTarget.name)
        confirmText: qsTr("覆盖下载")
        danger: true
        onConfirmed: Nas.download(dlTarget.name, dlTarget.url, dlTarget.size, true)
    }

    Dialog {

        enter: AppPopupEnter {}

        exit: AppPopupExit {}
        id: addDialog
        modal: true
        anchors.centerIn: Overlay.overlay
        width: Math.min(420, page.width - Theme.spaceXxl)
        standardButtons: Dialog.NoButton

        background: Rectangle {
            radius: Theme.radiusLg
            color: Theme.overlay
            border.width: 1
            border.color: Theme.divider
        }

        contentItem: Column {
            spacing: Theme.spaceSm

            AppText { text: qsTr("新增节点"); variant: "subtitle" }

            TextField {
                id: nameField
                Accessible.name: qsTr("节点名称")
                width: parent.width
                height: Theme.touchMin
                placeholderText: qsTr("名称")
                color: Theme.text
                background: Rectangle {
                    radius: Theme.radiusMd
                    color: Theme.surface
                    border.width: 1
                    border.color: nameField.activeFocus ? Theme.accent : Theme.divider
                }
            }

            AppCombo {
                id: typeCombo
                width: parent.width
                options: {
                    var out = []
                    for (var i = 0; i < Nas.types.length; ++i)
                        out.push({ label: Nas.types[i], value: Nas.types[i] })
                    return out
                }
                optionValue: Nas.types.length > 0 ? Nas.types[0] : ""
            }

            TextField {
                id: targetField
                Accessible.name: qsTr("路径或地址")
                width: parent.width
                height: Theme.touchMin
                placeholderText: qsTr("路径或地址")
                color: Theme.text
                background: Rectangle {
                    radius: Theme.radiusMd
                    color: Theme.surface
                    border.width: 1
                    border.color: targetField.activeFocus ? Theme.accent : Theme.divider
                }
            }

            TextField {
                id: userField
                Accessible.name: qsTr("用户名（可选）")
                width: parent.width
                height: Theme.touchMin
                placeholderText: qsTr("用户名（可选）")
                color: Theme.text
                background: Rectangle {
                    radius: Theme.radiusMd
                    color: Theme.surface
                    border.width: 1
                    border.color: userField.activeFocus ? Theme.accent : Theme.divider
                }
            }

            TextField {
                id: passField
                Accessible.name: qsTr("密码（可选）")
                width: parent.width
                height: Theme.touchMin
                placeholderText: qsTr("密码（可选）")
                echoMode: TextInput.Password
                color: Theme.text
                background: Rectangle {
                    radius: Theme.radiusMd
                    color: Theme.surface
                    border.width: 1
                    border.color: passField.activeFocus ? Theme.accent : Theme.divider
                }
            }

            AppText {
                text: Nas.error
                Accessible.role: Accessible.AlertMessage
                Accessible.name: text
                tone: "danger"
                wrap: true
                width: parent.width
                visible: Nas.error !== ""
            }

            Row {
                spacing: Theme.spaceSm
                layoutDirection: Qt.RightToLeft

                AppButton {
                    text: qsTr("添加")
                    onClicked: {
                        if (Nas.add(nameField.text, typeCombo.optionValue || "",
                                    targetField.text, userField.text, passField.text))
                            addDialog.close()
                    }
                }
                AppButton {
                    text: qsTr("取消")
                    variant: "ghost"
                    onClicked: addDialog.close()
                }
            }
        }
    }

    Connections {
        target: Nas
        function onToast(text, tone) { Toasts.show(text, { tone: tone }) }
    }
}
