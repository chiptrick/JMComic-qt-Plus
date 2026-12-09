// 超分：模型选择 / 模型包安装卸载 / 推理后端 / Tile。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "sr"
    property string pageTitle: qsTr("超分")

    Component.onCompleted: Sr.refresh()

    // 模型包在下载/校验时轮询进度
    Timer {
        interval: 500
        repeat: true
        running: Sr.anyActive || Sr.busy
        onTriggered: Sr.poll()
    }

    Flickable {
        anchors.fill: parent
        contentHeight: body.implicitHeight + Theme.spaceXxl
        clip: true

        Column {
            id: body
            width: parent.width
            padding: Theme.spaceMd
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
}
