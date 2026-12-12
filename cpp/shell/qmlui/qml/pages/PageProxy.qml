// 分流与节点：线路选择 / 线路测速 / 节点测速与选择 / 高级开关。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "proxy"
    property string pageTitle: qsTr("分流与节点")

    Component.onCompleted: Proxy.refresh()

    readonly property var lineOptions: {
        var out = []
        for (var i = 0; i < Proxy.lines.length; ++i)
            out.push({ label: Proxy.lines[i].name, value: Proxy.lines[i].index })
        return out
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

            // ------------------------------------------------------ 线路
            SectionHeader { width: parent.width; text: qsTr("线路") }

            AppCard {
                width: parent.width
                height: lineCol.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: lineCol
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceMd

                    AppText { text: qsTr("接口线路") }
                    AppCombo {
                        width: parent.width
                        options: page.lineOptions
                        optionValue: Proxy.apiLine
                        onValuePicked: function(v) { Proxy.apiLine = v }
                    }

                    AppText { text: qsTr("图床线路") }
                    AppCombo {
                        width: parent.width
                        options: page.lineOptions
                        optionValue: Proxy.imgLine
                        onValuePicked: function(v) { Proxy.imgLine = v }
                    }

                    Row {
                        spacing: Theme.spaceSm

                        AppButton {
                            text: Proxy.testingLines ? qsTr("测速中…") : qsTr("线路测速")
                            busy: Proxy.testingLines
                            enabled: !Proxy.testingNodes
                            onClicked: Proxy.testLines()
                        }
                        AppButton {
                            text: Proxy.testingNodes ? qsTr("测速中…") : qsTr("节点测速")
                            variant: "secondary"
                            busy: Proxy.testingNodes
                            enabled: !Proxy.testingLines
                            onClicked: Proxy.testNodes()
                        }
                        AppButton {
                            text: qsTr("取消")
                            variant: "ghost"
                            visible: Proxy.testingLines || Proxy.testingNodes
                            onClicked: Proxy.cancel()
                        }
                    }

                    Repeater {
                        model: Proxy.lineResults
                        delegate: AppListRow {
                            required property var modelData
                            width: lineCol.width
                            title: qsTr("分流 %1").arg(modelData.index)
                            subtitle: modelData.pingOk
                                       ? qsTr("%1 ms · %2").arg(modelData.delayMs)
                                                           .arg(modelData.speedText)
                                       : modelData.error
                        }
                    }
                }
            }

            // ------------------------------------------------------ 节点
            SectionHeader {
                width: parent.width
                text: qsTr("节点（%1）").arg(Proxy.nodes.length)
            }

            AppCard {
                width: parent.width
                height: Math.min(nodeList.contentHeight, 360) + Theme.spaceLg * 2
                opacity: Proxy.nodes.length > 0 ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                ListView {
                    id: nodeList
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    model: Proxy.nodes
                    clip: true
                    spacing: Theme.spaceXs

                    delegate: AppListRow {
                        required property var modelData
                        width: nodeList.width
                        iconName: modelData.selected ? "check" : "server"
                        title: modelData.ip
                        subtitle: modelData.failed
                                   ? qsTr("失败")
                                   : qsTr("%1 · %2 ms · %3")
                                     .arg(modelData.shortName).arg(modelData.delayMs)
                                     .arg(modelData.country)
                        clickable: true
                        onClicked: Proxy.selectNode(modelData.ip)
                    }
                }
            }

            EmptyState {
                width: parent.width
                opacity: Proxy.nodes.length === 0 ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
                }
                iconName: "server"
                title: qsTr("还没有节点数据")
                description: qsTr("点「节点测速」获取并排序可用节点。")
            }

            // ------------------------------------------------------ 高级
            SectionHeader { width: parent.width; text: qsTr("高级") }

            AppCard {
                width: parent.width
                height: advCol.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: advCol
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceMd

                    AppListRow {
                        width: parent.width
                        title: qsTr("ECH")
                        subtitle: qsTr("失败自动降级并记住")
                        AppSwitch {
                            checked: Proxy.echEnabled
                            onToggled: Proxy.echEnabled = checked
                        }
                    }

                    AppListRow {
                        width: parent.width
                        title: qsTr("HTTP/3")
                        AppSwitch {
                            checked: Proxy.http3Enabled
                            onToggled: Proxy.http3Enabled = checked
                        }
                    }

                    AppListRow {
                        width: parent.width
                        title: qsTr("DoH 解析")
                        AppSwitch {
                            checked: Proxy.dohEnabled
                            onToggled: Proxy.dohEnabled = checked
                        }
                    }

                    TextField {
                        id: dohField
                        Accessible.name: qsTr("DoH 地址")
                        width: parent.width
                        height: Theme.touchMin
                        text: Proxy.dohAddress
                        placeholderText: qsTr("https://…")
                        color: Theme.text
                        font.pixelSize: Theme.fontBody
                        background: Rectangle {
                            radius: Theme.radiusMd
                            color: Theme.surface
                            border.width: 1
                            border.color: dohField.activeFocus ? Theme.accent : Theme.divider
                        }
                        onEditingFinished: Proxy.dohAddress = text
                    }

                    AppText { text: qsTr("测速线程数") }
                    AppSlider {
                        width: parent.width
                        from: 1
                        to: 16
                        stepSize: 1
                        value: Proxy.speedThreads
                        onEdited: function(v) { Proxy.speedThreads = v }
                    }

                    AppText { text: qsTr("自定义节点 IP（用顿号或空格分隔）") }
                    TextArea {
                        id: customIp
                        width: parent.width
                        height: 96
                        text: Proxy.customIpText
                        color: Theme.text
                        font.pixelSize: Theme.fontBody
                        wrapMode: TextArea.Wrap
                        background: Rectangle {
                            radius: Theme.radiusMd
                            color: Theme.surface
                            border.width: 1
                            border.color: customIp.activeFocus ? Theme.accent : Theme.divider
                        }
                    }

                    AppText {
                        text: Proxy.customIpError
                        Accessible.role: Accessible.AlertMessage
                        Accessible.name: text
                        tone: "danger"
                        wrap: true
                        width: parent.width
                        visible: Proxy.customIpError !== ""
                    }

                    AppButton {
                        text: qsTr("保存自定义节点")
                        onClicked: Proxy.applyCustomIps(customIp.text)
                    }
                }
            }
        }
    }

    Connections {
        target: Proxy
        function onToast(text, tone) { Toasts.show(text, { tone: tone }) }
    }
}
