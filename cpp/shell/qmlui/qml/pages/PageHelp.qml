// 帮助：操作说明 + 实时日志窗口 + 更新（检查更新 / 更新配置文件 / Beta 通道）。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "help"
    property string pageTitle: qsTr("帮助")

    // 实时日志：进程内环形缓冲的尾部，页面可见时每秒刷新一次
    property var logLines: []
    readonly property string logText: logLines.join("\n")

    readonly property var sections: [
        {
            title: qsTr("浏览与搜索"),
            body: qsTr("首页按分区浏览，左右滑动切换分区；右上角放大镜或 Ctrl+F 打开搜索，"
                      + "搜索页会记住最近的搜索词。")
        },
        {
            title: qsTr("阅读"),
            body: qsTr("点击屏幕中间显示/隐藏工具条，点击左右两侧翻页；"
                      + "菜单里可切换 9 种阅读模式、缩放、亮度、夜间滤镜与全屏。"
                      + "键盘：方向键/空格翻页，+/- 缩放，0 复位，"
                      + "F2 超分当前页，F5 自动滚动/自动翻页，F11 全屏。")
        },
        {
            title: qsTr("下载"),
            body: qsTr("在作品详情页点「下载」，可选全部、最新 5 话或自己多选章节；"
                      + "下载页支持暂停、继续、重试、批量删除、复制作品 ID、打开目录、"
                      + "导入本地库，以及下载后的格式转换（png / webp）。")
        },
        {
            title: qsTr("分流与节点"),
            body: qsTr("接口或图床连不上时，到「我的 → 分流与节点」切换线路，"
                      + "或跑一次节点测速自动选最优节点；也可以在这里设置代理类型"
                      + "（无 / HTTP / Socks5 / 系统）与自定义域名。")
        },
        {
            title: qsTr("超分"),
            body: qsTr("到「我的 → 超分」选择模型与推理后端；模型包可按需下载与卸载。"
                      + "「硬件」里可以指定 GPU 设备、CPU 线程数，或整体关闭 Vulkan 加速。")
        }
    ]

    Component.onCompleted: page.logLines = Settings.tailLogs(200)

    Timer {
        interval: 1000
        repeat: true
        running: page.visible
        onTriggered: page.logLines = Settings.tailLogs(200)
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

            Repeater {
                model: page.sections
                delegate: AppCard {
                    required property var modelData
                    width: body.width
                    height: col.implicitHeight + Theme.spaceLg * 2

                    Column {
                        id: col
                        anchors.fill: parent
                        anchors.margins: Theme.spaceLg
                        spacing: Theme.spaceXs

                        AppText { text: modelData.title; variant: "subtitle" }
                        AppText {
                            width: col.width
                            text: modelData.body
                            tone: "dim"
                            wrap: true
                        }
                    }
                }
            }

            // ------------------------------------------------------ 更新
            SectionHeader { width: parent.width; text: qsTr("更新") }

            AppCard {
                width: parent.width
                height: updateCol.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: updateCol
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceSm

                    AppText { text: qsTr("更新通道"); variant: "subtitle" }
                    Row {
                        spacing: Theme.spaceSm
                        Repeater {
                            model: [
                                { label: qsTr("正式"), value: "stable" },
                                { label: qsTr("测试（Beta）"), value: "beta" }
                            ]
                            delegate: AppChip {
                                required property var modelData
                                text: modelData.label
                                selected: Settings.updateChannel === modelData.value
                                onClicked: Settings.updateChannel = modelData.value
                            }
                        }
                    }

                    Row {
                        spacing: Theme.spaceSm

                        AppButton {
                            text: Update.checking ? qsTr("检查中…") : qsTr("检查更新")
                            busy: Update.checking
                            enabled: !Update.checking
                            onClicked: Update.check()
                        }
                        AppButton {
                            text: qsTr("更新配置文件")
                            variant: "secondary"
                            onClicked: Update.fetchConfig()
                        }
                    }

                    AppText {
                        width: parent.width
                        text: Update.checkError !== ""
                              ? qsTr("检查失败：%1").arg(Update.checkError)
                              : (Update.hasUpdate ? qsTr("发现新版本 %1").arg(Update.newVersion)
                                                  : qsTr("当前版本：%1").arg(Settings.version))
                        tone: Update.checkError !== "" ? "danger" : "dim"
                        wrap: true
                    }

                    AppText {
                        width: parent.width
                        text: Update.changelog
                        variant: "caption"
                        tone: "dim"
                        wrap: true
                        visible: Update.changelog !== ""
                    }

                    AppText {
                        width: parent.width
                        text: Update.configSummary
                        variant: "caption"
                        tone: "dim"
                        wrap: true
                        visible: Update.configSummary !== ""
                    }
                }
            }

            // ------------------------------------------------------ 实时日志
            SectionHeader {
                width: parent.width
                text: qsTr("实时日志")
                actionText: qsTr("清空")
                onActionClicked: {
                    Settings.clearLogs()
                    page.logLines = []
                }
            }

            AppCard {
                width: parent.width
                height: logCol.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: logCol
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceSm

                    AppText {
                        width: parent.width
                        text: qsTr("日志文件：%1").arg(Settings.logPath)
                        variant: "caption"
                        tone: "dim"
                        wrap: true
                    }

                    TextArea {
                        id: logArea
                        Accessible.name: qsTr("实时日志")
                        width: parent.width
                        height: Math.round(220 * Theme.fontScale)
                        readOnly: true
                        text: page.logText
                        color: Theme.text
                        font.pixelSize: Theme.fontCaption
                        wrapMode: TextArea.NoWrap
                        background: Rectangle {
                            radius: Theme.radiusMd
                            color: Theme.surface
                            border.width: 1
                            border.color: Theme.divider
                        }
                    }

                    AppText {
                        width: parent.width
                        text: qsTr("当前等级：%1（到「设置 → 高级」调整）").arg(Settings.logLevel)
                        variant: "caption"
                        tone: "dim"
                        wrap: true
                    }
                }
            }
        }
    }

    Connections {
        target: Update
        function onToast(text, tone) { Toasts.show(text, { tone: tone }) }
    }
}
