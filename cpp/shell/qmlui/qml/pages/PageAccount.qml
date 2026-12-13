// 账号：登录 / 退出 / 签到 + 注册 / 找回密码 / 重发验证邮件。
//
// 注册、找回密码、重发验证与图形验证码走 AccountOps（内核 JmAccount 的网页表单
// 流程，之前只有内核没有界面）。这些流程必须先取验证码：验证码与站点会话 Cookie
// 绑定，所以每次打开注册面板都要重新拉一次。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "account"
    property string pageTitle: qsTr("账号")

    property string error: ""

    // 0 = 登录 / 1 = 注册 / 2 = 找回密码 / 3 = 重发验证
    property int mode: 0
    // 注册表单的 gender 字段（Male / Female）
    property string gender: "Male"
    readonly property var modeTitles: [qsTr("登录"), qsTr("注册"), qsTr("找回密码"), qsTr("重发验证")]

    function switchMode(m) {
        page.mode = m
        page.error = ""
        AccountOps.clearMessage()
        if (m === 1)
            AccountOps.refreshCaptcha()
    }

    Flickable {
        anchors.fill: parent
        contentHeight: outer.implicitHeight + Theme.spaceXxl
        clip: true

        Column {
            id: outer
            x: Theme.spaceMd
            width: parent.width - Theme.spaceMd * 2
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

                // 补签：额度由服务端下发（makeup_limit / makeup_used），
                // 没有可补的日子或额度用完时按钮禁用，不做「点了没反应」的假按钮。
                Row {
                    spacing: Theme.spaceSm

                    AppButton {
                        text: qsTr("补签（%1/%2）").arg(App.makeupUsed).arg(App.makeupLimit)
                        variant: "secondary"
                        enabled: App.canSignAgain && !App.busy
                        onClicked: App.signAgain()
                    }

                    AppButton {
                        text: qsTr("刷新签到信息")
                        variant: "ghost"
                        enabled: !App.busy
                        onClicked: App.refreshDaily()
                    }
                }

                AppText {
                    text: qsTr("本月签到：%1").arg(page.signSummary())
                    variant: "caption"
                    tone: "dim"
                    wrap: true
                    width: parent.width
                    visible: App.signRecord.length > 0
                }
            }
        }

        // ------------------------------------------------------ 多账号
        AppCard {
            width: parent.width
            visible: App.accounts.length > 0
            height: acctCol.implicitHeight + Theme.spaceLg * 2

            Column {
                id: acctCol
                anchors.fill: parent
                anchors.margins: Theme.spaceLg
                spacing: Theme.spaceXs

                AppText { text: qsTr("已保存的账号（最多 5 个）"); variant: "subtitle" }

                Repeater {
                    model: App.accounts
                    delegate: AppListRow {
                        required property var modelData
                        width: acctCol.width
                        iconName: modelData.active ? "check" : "user"
                        title: modelData.name
                        subtitle: qsTr("%1 · Lv.%2 · J Coins %3")
                                   .arg(modelData.title).arg(modelData.level).arg(modelData.coins)

                        Row {
                            spacing: Theme.spaceXs

                            AppButton {
                                text: modelData.active ? qsTr("当前") : qsTr("切换")
                                variant: "secondary"
                                enabled: !modelData.active && !App.busy
                                onClicked: App.switchAccount(modelData.name)
                            }
                            AppIconButton {
                                iconName: "trash"
                                accessibleName: qsTr("删除账号")
                                onClicked: {
                                    removeTarget.name = modelData.name
                                    removeAccountConfirm.open()
                                }
                            }
                        }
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

                // 模式切换：登录 / 注册 / 找回密码 / 重发验证
                Flow {
                    width: parent.width
                    spacing: Theme.spaceSm

                    Repeater {
                        model: page.modeTitles
                        delegate: AppChip {
                            required property int index
                            required property string modelData
                            text: modelData
                            selected: page.mode === index
                            onClicked: page.switchMode(index)
                        }
                    }
                }

                AppText {
                    text: page.modeTitles[page.mode]
                    variant: "subtitle"
                }

                TextField {
                    id: userField
                    Accessible.name: qsTr("用户名")
                    width: parent.width
                    height: Theme.touchMin
                    placeholderText: qsTr("用户名")
                    visible: page.mode !== 2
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
                    id: emailField
                    Accessible.name: qsTr("邮箱")
                    width: parent.width
                    height: Theme.touchMin
                    placeholderText: qsTr("邮箱")
                    visible: page.mode === 1 || page.mode === 2
                    color: Theme.text
                    font.pixelSize: Theme.fontBody
                    background: Rectangle {
                        radius: Theme.radiusMd
                        color: Theme.surface
                        border.width: 1
                        border.color: emailField.activeFocus ? Theme.accent : Theme.divider
                    }
                }

                TextField {
                    id: passField
                    Accessible.name: qsTr("密码")
                    width: parent.width
                    height: Theme.touchMin
                    placeholderText: qsTr("密码")
                    echoMode: TextInput.Password
                    visible: page.mode !== 2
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

                TextField {
                    id: pass2Field
                    Accessible.name: qsTr("确认密码")
                    width: parent.width
                    height: Theme.touchMin
                    placeholderText: qsTr("再输一次密码")
                    echoMode: TextInput.Password
                    visible: page.mode === 1
                    color: Theme.text
                    font.pixelSize: Theme.fontBody
                    background: Rectangle {
                        radius: Theme.radiusMd
                        color: Theme.surface
                        border.width: 1
                        border.color: pass2Field.activeFocus ? Theme.accent : Theme.divider
                    }
                }

                // 性别（注册表单的 gender 字段：Male / Female）
                Row {
                    width: parent.width
                    spacing: Theme.spaceSm
                    visible: page.mode === 1

                    AppText {
                        text: qsTr("性别")
                        tone: "dim"
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    AppChip {
                        text: qsTr("男")
                        selected: page.gender === "Male"
                        onClicked: page.gender = "Male"
                    }
                    AppChip {
                        text: qsTr("女")
                        selected: page.gender === "Female"
                        onClicked: page.gender = "Female"
                    }
                }

                // 验证码：与站点会话绑定，换图必须重新拉（否则必然校验失败）
                Row {
                    width: parent.width
                    spacing: Theme.spaceSm
                    visible: page.mode === 1

                    TextField {
                        id: captchaField
                        Accessible.name: qsTr("验证码")
                        width: parent.width - captchaBox.width - refreshBtn.width
                               - Theme.spaceSm * 2
                        height: Theme.touchMin
                        placeholderText: qsTr("验证码")
                        color: Theme.text
                        font.pixelSize: Theme.fontBody
                        background: Rectangle {
                            radius: Theme.radiusMd
                            color: Theme.surface
                            border.width: 1
                            border.color: captchaField.activeFocus ? Theme.accent : Theme.divider
                        }
                    }

                    Rectangle {
                        id: captchaBox
                        width: 120
                        height: Theme.touchMin
                        radius: Theme.radiusSm
                        color: Theme.surfaceAlt
                        border.width: 1
                        border.color: Theme.divider
                        clip: true

                        Image {
                            anchors.fill: parent
                            anchors.margins: 2
                            source: AccountOps.captchaSource
                            fillMode: Image.PreserveAspectFit
                            asynchronous: true
                            visible: AccountOps.captchaSource !== ""
                        }

                        AppBusy {
                            running: page.visible && AccountOps.captchaLoading
                            size: Theme.fontBody
                            anchors.centerIn: parent
                        }

                        AppText {
                            text: qsTr("无图")
                            variant: "caption"
                            tone: "faint"
                            anchors.centerIn: parent
                            visible: !AccountOps.captchaLoading
                                     && AccountOps.captchaSource === ""
                        }
                    }

                    AppIconButton {
                        id: refreshBtn
                        iconName: "refresh"
                        accessibleName: qsTr("换一个验证码")
                        enabled: !AccountOps.captchaLoading
                        onClicked: AccountOps.refreshCaptcha()
                    }
                }

                AppText {
                    width: parent.width
                    text: AccountOps.captchaError
                    tone: "danger"
                    wrap: true
                    visible: page.mode === 1 && AccountOps.captchaError !== ""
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

                // 结果：注册 / 找回 / 重发 的服务端文案（toastr）
                AppText {
                    width: parent.width
                    text: AccountOps.message
                    tone: "success"
                    wrap: true
                    visible: page.mode !== 0 && AccountOps.message !== ""
                }
                AppText {
                    width: parent.width
                    text: AccountOps.error
                    tone: "danger"
                    wrap: true
                    visible: page.mode !== 0 && AccountOps.error !== ""
                }

                AppButton {
                    width: parent.width
                    text: {
                        if (page.mode === 0)
                            return App.busy ? qsTr("登录中…") : qsTr("登录")
                        if (AccountOps.busy)
                            return qsTr("提交中…")
                        return page.modeTitles[page.mode]
                    }
                    busy: page.mode === 0 ? App.busy : AccountOps.busy
                    enabled: {
                        if (page.mode === 0)
                            return userField.text !== "" && passField.text !== ""
                        if (page.mode === 1)
                            return userField.text !== "" && emailField.text !== ""
                                   && passField.text !== "" && captchaField.text !== ""
                        if (page.mode === 2)
                            return emailField.text !== ""
                        return userField.text !== "" && passField.text !== ""
                    }
                    onClicked: page.submit()
                }
            }
        }
    }
    }

    function signSummary() {
        var out = []
        for (var i = 0; i < App.signRecord.length; ++i) {
            var r = App.signRecord[i]
            out.push(r.day + (r.signed ? "✓" : "✗"))
        }
        return out.join(" ")
    }

    function submit() {
        page.error = ""
        if (page.mode === 0) {
            App.login(userField.text, passField.text)
            return
        }
        var ok = false
        if (page.mode === 1) {
            ok = AccountOps.registerAccount(userField.text, emailField.text, passField.text,
                                            pass2Field.text, page.gender, captchaField.text)
            // 验证码一次性：提交后无论成败都换一张，否则下一次必然失败
            if (ok) {
                captchaField.text = ""
                AccountOps.refreshCaptcha()
            }
        } else if (page.mode === 2) {
            ok = AccountOps.resetPassword(emailField.text)
        } else {
            ok = AccountOps.resendVerifyMail(userField.text, passField.text)
        }
        if (ok) {
            passField.text = ""
            pass2Field.text = ""
        }
    }

    ConfirmDialog {
        id: logoutConfirm
        title: qsTr("退出登录")
        message: qsTr("退出后需要重新登录才能查看云端收藏与记录。")
        confirmText: qsTr("退出")
        danger: true
        onConfirmed: App.logout()
    }

    QtObject {
        id: removeTarget
        property string name: ""
    }

    ConfirmDialog {
        id: removeAccountConfirm
        title: qsTr("删除账号")
        message: qsTr("将删除账号「%1」保存在本机的凭证，下次需要重新登录。").arg(removeTarget.name)
        confirmText: qsTr("删除")
        danger: true
        onConfirmed: App.removeAccount(removeTarget.name)
    }

    Connections {
        target: App
        function onLoginFailed(err) { page.error = err }
        function onToast(text, tone) { Toasts.show(text, { tone: tone }) }
    }

    Connections {
        target: AccountOps
        function onToast(text, tone) { Toasts.show(text, { tone: tone }) }
    }
}
