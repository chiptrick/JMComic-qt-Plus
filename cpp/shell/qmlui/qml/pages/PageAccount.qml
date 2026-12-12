// 账号：登录 / 退出 / 签到。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "account"
    property string pageTitle: qsTr("账号")

    property string error: ""

    Column {
        anchors.fill: parent
        anchors.margins: Theme.spaceMd
        spacing: Theme.spaceMd

        // ------------------------------------------------------ 已登录
        AppCard {
            width: parent.width
            visible: App.loggedIn
            height: loggedCol.implicitHeight + Theme.spaceLg * 2

            Column {
                id: loggedCol
                anchors.fill: parent
                anchors.margins: Theme.spaceLg
                spacing: Theme.spaceSm

                AppText { text: App.userName; variant: "title" }
                AppText { text: App.userTitle; tone: "dim" }

                Row {
                    spacing: Theme.spaceLg
                    AppText { text: qsTr("J Coins %1").arg(App.coins); tone: "dim" }
                    AppText { text: qsTr("等级 %1").arg(App.level); tone: "dim" }
                    AppText {
                        text: qsTr("收藏 %1/%2").arg(App.favorites).arg(App.favoritesMax)
                        tone: "dim"
                    }
                }

                AppText {
                    text: qsTr("登录态已失效：%1").arg(App.expiredReason)
                    tone: "danger"
                    wrap: true
                    width: parent.width
                    visible: App.expiredReason !== ""
                }

                Row {
                    spacing: Theme.spaceSm

                    AppButton {
                        text: App.signedToday ? qsTr("今日已签到") : qsTr("签到")
                        enabled: !App.signedToday && !App.busy
                        onClicked: App.sign()
                    }

                    AppButton {
                        text: qsTr("退出登录")
                        variant: "danger"
                        onClicked: logoutConfirm.open()
                    }
                }
            }
        }

        // ------------------------------------------------------ 未登录
        AppCard {
            width: parent.width
            opacity: !App.loggedIn ? 1 : 0
            visible: opacity > 0
            Behavior on opacity {
                enabled: Theme.motionEnabled
                NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
            }
            height: loginCol.implicitHeight + Theme.spaceLg * 2

            Column {
                id: loginCol
                anchors.fill: parent
                anchors.margins: Theme.spaceLg
                spacing: Theme.spaceMd

                AppText { text: qsTr("登录"); variant: "subtitle" }

                TextField {
                    id: userField
                    Accessible.name: qsTr("用户名")
                    width: parent.width
                    height: Theme.touchMin
                    placeholderText: qsTr("用户名")
                    color: Theme.text
                    font.pixelSize: Theme.fontBody
                    background: Rectangle {
                        radius: Theme.radiusMd
                        color: Theme.surface
                        border.width: 1
                        border.color: userField.activeFocus ? Theme.accent : Theme.divider
                    }
                }

                TextField {
                    id: passField
                    Accessible.name: qsTr("密码")
                    width: parent.width
                    height: Theme.touchMin
                    placeholderText: qsTr("密码")
                    echoMode: TextInput.Password
                    color: Theme.text
                    font.pixelSize: Theme.fontBody
                    background: Rectangle {
                        radius: Theme.radiusMd
                        color: Theme.surface
                        border.width: 1
                        border.color: passField.activeFocus ? Theme.accent : Theme.divider
                    }
                    onAccepted: page.submit()
                }

                AppText {
                    text: page.error
                    Accessible.role: Accessible.AlertMessage
                    Accessible.name: text
                    tone: "danger"
                    wrap: true
                    width: parent.width
                    visible: page.error !== ""
                }

                AppButton {
                    width: parent.width
                    text: App.busy ? qsTr("登录中…") : qsTr("登录")
                    busy: App.busy
                    enabled: userField.text !== "" && passField.text !== ""
                    onClicked: page.submit()
                }
            }
        }
    }

    function submit() {
        page.error = ""
        App.login(userField.text, passField.text)
    }

    ConfirmDialog {
        id: logoutConfirm
        title: qsTr("退出登录")
        message: qsTr("退出后需要重新登录才能查看云端收藏与记录。")
        confirmText: qsTr("退出")
        danger: true
        onConfirmed: App.logout()
    }

    Connections {
        target: App
        function onLoginFailed(err) { page.error = err }
        function onToast(text, tone) { Toasts.show(text, { tone: tone }) }
    }
}
