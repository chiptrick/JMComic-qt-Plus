// 我的：账号卡片 + 二级功能入口。
import QtQuick
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "me"
    property string pageTitle: qsTr("我的")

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
                height: account.implicitHeight + Theme.spaceLg * 2

                Row {
                    id: account
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceMd

                    AppIcon {
                        name: "user"
                        size: 40
                        color: Theme.accent
                        anchors.verticalCenter: parent.verticalCenter
                    }

                    Column {
                        width: parent.width - 40 - Theme.spaceMd - toggle.width - Theme.spaceMd
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 2

                        AppText {
                            text: App.loggedIn ? App.userName : qsTr("未登录")
                            variant: "subtitle"
                        }
                        AppText {
                            text: App.loggedIn ? App.userTitle : qsTr("点击登录以同步收藏与记录")
                            variant: "caption"
                            tone: "dim"
                        }
                    }

                    AppIconButton {
                        id: toggle
                        iconName: Theme.dark ? "sun" : "moon"
                        accessibleName: Theme.dark ? qsTr("切换到浅色模式") : qsTr("切换到深色模式")
                        anchors.verticalCenter: parent.verticalCenter
                        onClicked: Settings.themeMode = Theme.dark ? "light" : "dark"
                    }
                }

                MouseArea {
                    anchors.fill: parent
                    onClicked: Nav.push("account", {})
                }
            }

            Column {
                width: parent.width
                spacing: Theme.spaceXs

                AppListRow {
                    width: parent.width
                    iconName: "gear"
                    title: qsTr("设置")
                    clickable: true
                    onClicked: Nav.push("settings", {})
                }
                AppListRow {
                    width: parent.width
                    iconName: "server"
                    title: qsTr("分流与节点")
                    subtitle: qsTr("接口线路 %1 · 图床线路 %2")
                              .arg(App.proxyName).arg(App.proxyImgName)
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
                    iconName: "comment"
                    title: qsTr("我的评论")
                    subtitle: qsTr("你在全站发过的评论")
                    clickable: true
                    onClicked: Nav.push("myComments", {})
                }
                AppListRow {
                    width: parent.width
                    iconName: "layers"
                    title: qsTr("全站评论")
                    subtitle: qsTr("所有 / 漫画 / 闲聊三个板块的最新评论")
                    clickable: true
                    onClicked: Nav.push("allComments", {})
                }
                AppListRow {
                    width: parent.width
                    iconName: "layers"
                    title: qsTr("批量超分")
                    subtitle: qsTr("对本地目录里的图片逐张超分")
                    clickable: true
                    onClicked: Nav.push("batchSr", {})
                }
                AppListRow {
                    width: parent.width
                    iconName: "download"
                    title: qsTr("批量下载")
                    subtitle: qsTr("粘贴 JM 号批量导入并整本入队")
                    clickable: true
                    onClicked: Nav.push("batchAdd", {})
                }
                AppListRow {
                    width: parent.width
                    iconName: "folder"
                    title: qsTr("网络存储")
                    clickable: true
                    onClicked: Nav.push("nas", {})
                }
                AppListRow {
                    width: parent.width
                    iconName: "info"
                    title: qsTr("帮助")
                    clickable: true
                    onClicked: Nav.push("help", {})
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
}
