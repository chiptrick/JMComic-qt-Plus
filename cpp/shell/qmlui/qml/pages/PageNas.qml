// 网络存储：节点列表 + 新增 + 校验/探测。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "nas"
    property string pageTitle: qsTr("网络存储")

    Component.onCompleted: Nas.reload()

    Column {
        anchors.fill: parent
        anchors.margins: Theme.spaceMd
        spacing: Theme.spaceMd

        AppCard {
            width: parent.width
            height: note.implicitHeight + Theme.spaceLg * 2

            AppText {
                id: note
                anchors.fill: parent
                anchors.margins: Theme.spaceLg
                text: qsTr("目前只支持节点的校验与探测，浏览与下载尚未提供。")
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
            visible: Nas.nodes.length === 0
            iconName: "server"
            title: qsTr("还没有节点")
            description: qsTr("点「新增」添加本地目录或网络存储节点。")
        }

        ListView {
            width: parent.width
            height: parent.height - y
            visible: Nas.nodes.length > 0
            model: Nas.nodes
            clip: true
            spacing: Theme.spaceXs

            delegate: AppListRow {
                required property var modelData
                width: ListView.view.width
                iconName: modelData.ok ? "check" : "server"
                title: modelData.name
                subtitle: "%1 · %2\n%3".arg(modelData.typeLabel).arg(modelData.target)
                                     .arg(modelData.status)

                Row {
                    spacing: Theme.spaceXs
                    AppIconButton {
                        iconName: "refresh"
                        enabled: !Nas.busy
                        onClicked: Nas.probe(modelData.id)
                    }
                    AppIconButton {
                        iconName: "trash"
                        onClicked: {
                            removeTarget.id = modelData.id
                            removeConfirm.open()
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

    ConfirmDialog {
        id: removeConfirm
        title: qsTr("删除节点")
        message: qsTr("将删除这个网络存储节点配置。")
        confirmText: qsTr("删除")
        danger: true
        onConfirmed: Nas.remove(removeTarget.id)
    }

    Dialog {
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
