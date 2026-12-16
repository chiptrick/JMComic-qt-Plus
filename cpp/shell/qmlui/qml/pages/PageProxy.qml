// 分流与节点：线路选择 / 线路测速 / 节点测速与选择 / 高级开关。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "proxy"
    property string pageTitle: qsTr("分流与节点")

    Component.onCompleted: {
        Proxy.refresh()
        page.proxyModeDraft = Proxy.proxyMode
    }

    // 代理类型下拉只改草稿，点「应用代理设置」才落盘（避免选一下就改掉全局网络行为）
    property int proxyModeDraft: 0

    // `Proxy` 与 JS 全局构造函数同名：Connections 直接写 target: Proxy 会在运行时
    // 被遮蔽成 JS 构造函数导致 toast 连接静默失效（实测 Toasts 收不到任何代理提示）。
    // 经 C++ 单例暴露的 qmlSingleton 取到真实对象实例后再交给 Connections.target。
    readonly property var proxyVmSingleton: Proxy.qmlSingleton

    readonly property var regionOptions: {
        var out = [{ label: qsTr("全部地区"), value: "" }]
        for (var i = 0; i < Proxy.regions.length; ++i)
            out.push({ label: Proxy.regions[i], value: Proxy.regions[i] })
        return out
    }

    readonly property var asnOptions: {
        var out = [{ label: qsTr("全部 ASN"), value: "" }]
        for (var i = 0; i < Proxy.asns.length; ++i)
            out.push({ label: Proxy.asns[i], value: Proxy.asns[i] })
        return out
    }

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
                            title: modelData.name && modelData.name !== ""
                                   ? modelData.name
                                   : qsTr("分流 %1").arg(modelData.index)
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
                text: qsTr("节点（%1 / %2）").arg(Proxy.nodes.length).arg(Proxy.nodeTotal)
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
                                   : modelData.tested
                                     ? qsTr("%1 · %2 ms · %3")
                                       .arg(modelData.shortName).arg(modelData.delayMs)
                                       .arg(modelData.country)
                                     : qsTr("%1 · 未测速").arg(modelData.shortName)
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

            // ------------------------------------------------------ 筛选与优选
            SectionHeader { width: parent.width; text: qsTr("筛选与优选") }

            AppCard {
                width: parent.width
                height: pickCol.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: pickCol
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceMd

                    AppText { text: qsTr("按地区筛选（只影响显示）") }
                    AppCombo {
                        width: parent.width
                        options: page.regionOptions
                        optionValue: Proxy.regionFilter
                        onValuePicked: function(v) { Proxy.setRegionFilter(v === null ? "" : v) }
                    }

                    AppText { text: qsTr("按 ASN 筛选（只影响显示）") }
                    AppCombo {
                        width: parent.width
                        options: page.asnOptions
                        optionValue: Proxy.asnFilter
                        onValuePicked: function(v) { Proxy.setAsnFilter(v === null ? "" : v) }
                    }

                    AppText { text: qsTr("优选保留：只留下综合分最好的 N 个节点") }
                    Row {
                        width: parent.width
                        spacing: Theme.spaceSm

                        AppSlider {
                            id: keepSlider
                            width: parent.width - keepBtn.width - Theme.spaceSm
                            from: 1
                            to: 20
                            stepSize: 1
                            value: 5
                        }
                        AppButton {
                            id: keepBtn
                            text: qsTr("保留最优")
                            variant: "secondary"
                            anchors.verticalCenter: parent.verticalCenter
                            onClicked: Proxy.keepBest(keepSlider.value)
                        }
                    }

                    AppText {
                        text: qsTr("综合分 = 0.8 × 延迟 + 0.2 × 下载耗时，失败节点沉底。")
                        variant: "caption"
                        tone: "dim"
                        wrap: true
                        width: parent.width
                    }
                }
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
                        height: Math.round(96 * Theme.fontScale)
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

            // ------------------------------------------------------ 代理服务器（高级）
            AppCard {
                width: parent.width
                height: proxyCol.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: proxyCol
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceMd

                    AppText { text: qsTr("代理服务器"); variant: "subtitle" }

                    AppText {
                        text: qsTr("当前：%1").arg(Proxy.proxySummary)
                        variant: "caption"
                        tone: "dim"
                        wrap: true
                        width: parent.width
                    }

                    AppText { text: qsTr("代理类型") }
                    AppCombo {
                        width: parent.width
                        options: [
                            { label: qsTr("无（直连）"), value: 0 },
                            { label: "HTTP", value: 1 },
                            { label: "Socks5", value: 2 },
                            { label: qsTr("系统代理"), value: 3 }
                        ]
                        optionValue: Proxy.proxyMode
                        onValuePicked: function(v) {
                            if (v !== null && v !== undefined)
                                page.proxyModeDraft = v
                        }
                    }

                    Row {
                        width: parent.width
                        spacing: Theme.spaceSm
                        visible: page.proxyModeDraft === 1 || page.proxyModeDraft === 2

                        TextField {
                            id: proxyHostField
                            Accessible.name: qsTr("代理主机")
                            width: parent.width - proxyPortField.width - Theme.spaceSm
                            height: Theme.touchMin
                            text: Proxy.proxyHost
                            placeholderText: qsTr("主机或 IP")
                            color: Theme.text
                            selectByMouse: true
                            font.pixelSize: Theme.fontBody
                            background: Rectangle {
                                radius: Theme.radiusMd
                                color: Theme.surface
                                border.width: 1
                                border.color: proxyHostField.activeFocus ? Theme.accent : Theme.divider
                            }
                        }

                        TextField {
                            id: proxyPortField
                            Accessible.name: qsTr("代理端口")
                            width: 96
                            height: Theme.touchMin
                            text: Proxy.proxyPort > 0 ? String(Proxy.proxyPort) : ""
                            placeholderText: qsTr("端口")
                            inputMask: "00000"
                            color: Theme.text
                            selectByMouse: true
                            font.pixelSize: Theme.fontBody
                            background: Rectangle {
                                radius: Theme.radiusMd
                                color: Theme.surface
                                border.width: 1
                                border.color: proxyPortField.activeFocus ? Theme.accent : Theme.divider
                            }
                        }
                    }

                    Row {
                        width: parent.width
                        spacing: Theme.spaceSm
                        visible: page.proxyModeDraft === 1 || page.proxyModeDraft === 2

                        TextField {
                            id: proxyUserField
                            Accessible.name: qsTr("代理用户名")
                            width: (parent.width - Theme.spaceSm) / 2
                            height: Theme.touchMin
                            text: Proxy.proxyUser
                            placeholderText: qsTr("用户名（可选）")
                            color: Theme.text
                            selectByMouse: true
                            font.pixelSize: Theme.fontBody
                            background: Rectangle {
                                radius: Theme.radiusMd
                                color: Theme.surface
                                border.width: 1
                                border.color: proxyUserField.activeFocus ? Theme.accent : Theme.divider
                            }
                        }

                        TextField {
                            id: proxyPassField
                            Accessible.name: qsTr("代理密码")
                            width: (parent.width - Theme.spaceSm) / 2
                            height: Theme.touchMin
                            text: Proxy.proxyPass
                            placeholderText: qsTr("密码（可选）")
                            echoMode: TextInput.Password
                            color: Theme.text
                            selectByMouse: true
                            font.pixelSize: Theme.fontBody
                            background: Rectangle {
                                radius: Theme.radiusMd
                                color: Theme.surface
                                border.width: 1
                                border.color: proxyPassField.activeFocus ? Theme.accent : Theme.divider
                            }
                        }
                    }

                    AppButton {
                        text: qsTr("应用代理设置")
                        onClicked: Proxy.applyProxy(page.proxyModeDraft, proxyHostField.text,
                                                    parseInt(proxyPortField.text) || 0,
                                                    proxyUserField.text, proxyPassField.text)
                    }

                    AppText {
                        text: qsTr("节点直连（裸 socket）不走代理；启用代理后会自动关闭节点 IP 覆盖与 DoH 覆盖。")
                        variant: "caption"
                        tone: "dim"
                        wrap: true
                        width: parent.width
                    }

                    AppText { text: qsTr("自定义接口域名（留空 = 用线路）") }
                    TextField {
                        id: apiDomainField
                        Accessible.name: qsTr("自定义接口域名")
                        width: parent.width
                        height: Theme.touchMin
                        text: Proxy.customApiDomain
                        placeholderText: qsTr("例如 jm.example.com")
                        color: Theme.text
                        selectByMouse: true
                        font.pixelSize: Theme.fontBody
                        background: Rectangle {
                            radius: Theme.radiusMd
                            color: Theme.surface
                            border.width: 1
                            border.color: apiDomainField.activeFocus ? Theme.accent : Theme.divider
                        }
                    }

                    AppText { text: qsTr("自定义图床域名（留空 = 用线路）") }
                    TextField {
                        id: imgDomainField
                        Accessible.name: qsTr("自定义图床域名")
                        width: parent.width
                        height: Theme.touchMin
                        text: Proxy.customImgDomain
                        placeholderText: qsTr("例如 img.example.com")
                        color: Theme.text
                        selectByMouse: true
                        font.pixelSize: Theme.fontBody
                        background: Rectangle {
                            radius: Theme.radiusMd
                            color: Theme.surface
                            border.width: 1
                            border.color: imgDomainField.activeFocus ? Theme.accent : Theme.divider
                        }
                    }

                    AppButton {
                        text: qsTr("应用自定义域名")
                        variant: "secondary"
                        onClicked: Proxy.applyCustomDomains(apiDomainField.text, imgDomainField.text)
                    }
                }
            }
        }
    }

    Connections {
        target: page.proxyVmSingleton
        function onToast(text, tone) { Toasts.show(text, { tone: tone }) }
    }
}
