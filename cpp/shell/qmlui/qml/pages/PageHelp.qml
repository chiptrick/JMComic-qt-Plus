// 帮助：操作说明。内容与旧层 Help 页一致，但入口不再指向不存在的「设置 → 关于」。
import QtQuick
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "help"
    property string pageTitle: qsTr("帮助")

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
                      + "下载页支持暂停、继续、重试与批量删除。")
        },
        {
            title: qsTr("分流与节点"),
            body: qsTr("接口或图床连不上时，到「我的 → 分流与节点」切换线路，"
                      + "或跑一次节点测速自动选最优节点。")
        },
        {
            title: qsTr("超分"),
            body: qsTr("到「我的 → 超分」选择模型与推理后端；模型包可按需下载与卸载。")
        }
    ]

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
        }
    }
}
