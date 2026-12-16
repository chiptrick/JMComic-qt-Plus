// 关于：版本、更新检查、更新包下载（只下载到本地，不自动安装）、构建信息。
//
// 更新包这一段的边界是查证过的，不是省事：
//   * 更新服务只给版本号与更新日志，没有安装包地址，也没有 sha256；
//     没配置安装包地址时如实说明，只留「前往下载页」。
//   * 本应用没有可用的自动安装方式（Windows 是便携压缩包、无安装器；Android 装 APK
//     需要 REQUEST_INSTALL_PACKAGES，现有清单没有），所以只提供「打开所在目录」。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "about"
    property string pageTitle: qsTr("关于")

    function fmtBytes(n) {
        if (n === undefined || n === null || n <= 0)
            return ""
        var units = ["B", "KB", "MB", "GB"]
        var v = n
        var i = 0
        while (v >= 1024 && i < units.length - 1) {
            v = v / 1024
            i += 1
        }
        return (i === 0 ? v.toFixed(0) : v.toFixed(1)) + " " + units[i]
    }

    readonly property string progressText: {
        if (Update.total > 0)
            return qsTr("已下载 %1 / %2（%3%）")
                    .arg(page.fmtBytes(Update.received))
                    .arg(page.fmtBytes(Update.total))
                    .arg(Math.max(0, Update.progress))
        return qsTr("已下载 %1").arg(page.fmtBytes(Update.received))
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

            AppCard {
                width: parent.width
                height: head.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: head
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceXs

                    AppText { text: qsTr("JMComic"); variant: "title" }
                    AppText {
                        text: qsTr("版本 %1 · QML 页面层").arg(About.version)
                        tone: "dim"
                    }
                }
            }

            AppCard {
                width: parent.width
                height: update.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: update
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceSm

                    AppText {
                        text: About.hasUpdate
                              ? qsTr("发现新版本 %1").arg(About.newVersion)
                              : qsTr("检查更新")
                        variant: "subtitle"
                    }

                    AppText {
                        text: About.error
                        Accessible.role: Accessible.AlertMessage
                        Accessible.name: text
                        tone: "danger"
                        wrap: true
                        width: parent.width
                        visible: About.error !== ""
                    }

                    AppText {
                        text: About.changelog
                        tone: "dim"
                        wrap: true
                        width: parent.width
                        visible: About.changelog !== ""
                    }

                    AppButton {
                        text: About.checking ? qsTr("检查中…") : qsTr("检查更新")
                        busy: About.checking
                        onClicked: About.checkUpdate()
                    }
                }
            }

            AppCard {
                width: parent.width
                height: pkg.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: pkg
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceSm

                    AppText { text: qsTr("更新包"); variant: "subtitle" }

                    // 没有配置安装包地址：如实说明，不假装能下。
                    AppText {
                        text: qsTr("更新服务只下发版本号与更新日志，没有提供安装包地址，"
                                   + "因此无法在应用内下载。请点「前往下载页」手动获取。")
                        tone: "dim"
                        wrap: true
                        width: parent.width
                        visible: !Update.canDownload
                    }

                    AppText {
                        text: qsTr("安装包：%1").arg(Update.packageName)
                        tone: "dim"
                        wrap: true
                        width: parent.width
                        visible: Update.canDownload
                    }

                    AppText {
                        text: Update.sha256 === ""
                              ? qsTr("服务端未提供 sha256，下载后不做校验。")
                              : qsTr("sha256：%1").arg(Update.sha256)
                        tone: "faint"
                        wrap: true
                        width: parent.width
                        visible: Update.canDownload
                    }

                    ProgressBar {
                        id: dlBar
                        width: parent.width
                        visible: Update.busy
                        from: 0
                        to: 100
                        // 不确定态在动效关闭/低性能档改为静态 25% 进度；开启时
                        // 由自绘循环条驱动（不走 Basic 样式，避免 contentItem 覆盖失效）。
                        value: Update.total <= 0
                               ? (Theme.shimmerEnabled ? 0 : 25)
                               : Math.max(0, Update.progress)
                        Behavior on value {
                            enabled: Theme.motionEnabled && !dlBar.indeterminate
                            NumberAnimation { duration: Theme.durationFast }
                        }
                        indeterminate: Update.total <= 0 && Theme.shimmerEnabled
                        Accessible.role: Accessible.ProgressBar
                        Accessible.name: dlBar.indeterminate
                                       ? qsTr("正在下载更新")
                                       : qsTr("更新下载进度 %1%").arg(Math.round(dlBar.visualPosition * 100))
                        background: Rectangle {
                            implicitHeight: Math.round(6 * Theme.fontScale)
                            radius: Theme.radiusSm
                            color: Theme.surfaceAlt
                        }
                        contentItem: Item {
                            implicitHeight: Math.round(6 * Theme.fontScale)
                            clip: true

                            Rectangle {
                                id: dlFill
                                width: dlBar.indeterminate
                                       ? Math.max(24, dlBar.width * 0.28)
                                       : dlBar.visualPosition * dlBar.width
                                height: parent.height
                                radius: Theme.radiusSm
                                color: Theme.accent

                                SequentialAnimation on x {
                                    running: dlBar.indeterminate && Theme.shimmerEnabled
                                    loops: Animation.Infinite
                                    onRunningChanged: if (!running) dlFill.x = 0
                                    NumberAnimation {
                                        from: -dlFill.width
                                        to: dlBar.width
                                        duration: Math.max(1, Theme.durationSlow * 4)
                                        easing.type: Easing.InOutQuad
                                    }
                                }
                            }
                        }
                    }

                    AppText {
                        text: page.progressText
                        tone: "dim"
                        visible: Update.busy
                    }

                    AppText {
                        text: Update.error
                        Accessible.role: Accessible.AlertMessage
                        Accessible.name: text
                        tone: "danger"
                        wrap: true
                        width: parent.width
                        visible: Update.error !== "" && !Update.busy
                    }

                    AppText {
                        text: qsTr("已保存到：%1").arg(Update.filePath)
                        tone: "success"
                        wrap: true
                        width: parent.width
                        visible: Update.state === "done" && Update.filePath !== ""
                    }

                    AppButton {
                        text: qsTr("下载更新包")
                        visible: Update.canDownload && !Update.busy
                                && Update.state !== "done"
                        onClicked: dlConfirm.open()
                    }

                    AppButton {
                        text: qsTr("取消下载")
                        variant: "secondary"
                        visible: Update.busy
                        onClicked: Update.cancel()
                    }

                    AppButton {
                        text: qsTr("重试")
                        visible: Update.canDownload && !Update.busy
                                && (Update.state === "failed" || Update.state === "cancelled")
                        onClicked: dlConfirm.open()
                    }

                    AppButton {
                        text: qsTr("打开所在目录")
                        variant: "secondary"
                        visible: Update.state === "done" && Update.filePath !== ""
                        onClicked: Update.openDir()
                    }

                    AppButton {
                        text: qsTr("重新下载")
                        variant: "ghost"
                        visible: Update.canDownload && !Update.busy && Update.state === "done"
                        onClicked: dlConfirm.open()
                    }

                    AppButton {
                        text: qsTr("前往下载页")
                        variant: "secondary"
                        onClicked: Update.openPage()
                    }

                    AppText {
                        text: Update.installNote
                        tone: "faint"
                        wrap: true
                        width: parent.width
                    }
                }
            }
        }
    }

    // 开始下载会写盘，并可能覆盖已下载的同名包：必须先确认。
    ConfirmDialog {
        id: dlConfirm
        title: qsTr("下载更新包")
        message: (Update.fileExists
                  ? qsTr("目录里已有同名文件，下载会覆盖它。")
                  : qsTr("将把更新包下载到本机。"))
                 + qsTr("本应用不会自动安装，也不会覆盖当前版本。")
        confirmText: qsTr("开始下载")
        danger: Update.fileExists
        onConfirmed: Update.startDownload()
    }

    Connections {
        target: Update
        function onToast(text, tone) { Toasts.show(text, { tone: tone }) }
    }
}
