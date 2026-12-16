// 危险操作确认。
//
// 旧层全应用只有 2 处有确认（移除下载任务、清空历史），退出登录 / 卸载后端 /
// 目录重置 / 字体恢复默认 / 清空搜索历史 / 删除下载文件全部直接执行。
// 这里把「确认」做成一个必须显式调用的组件：danger=true 时确认按钮用危险色，
// 并且默认焦点落在「取消」上，避免回车误触。
import QtQuick
import QtQuick.Controls
import JmUi

Dialog {

    enter: AppPopupEnter {}

    exit: AppPopupExit {}
    id: root

    property string message: ""
    property string confirmText: qsTr("确定")
    property string cancelText: qsTr("取消")
    property bool danger: false

    signal confirmed

    modal: true
    anchors.centerIn: Overlay.overlay
    width: Math.min(Math.round(420 * Theme.fontScale),
                    parent ? parent.width - Theme.spaceXxl : Math.round(420 * Theme.fontScale))
    closePolicy: Popup.CloseOnEscape
    standardButtons: Dialog.NoButton

    background: Rectangle {
        radius: Theme.radiusLg
        color: Theme.overlay
        border.width: 1
        border.color: Theme.divider
    }

    header: Item {
        implicitHeight: Theme.spaceLg
    }

    contentItem: Column {
        spacing: Theme.spaceMd

        AppText {
            text: root.title
            variant: "subtitle"
            width: parent.width
            wrap: true
        }

        AppText {
            text: root.message
            tone: "dim"
            width: parent.width
            wrap: true
        }
    }

    footer: Row {
        spacing: Theme.spaceSm
        layoutDirection: Qt.RightToLeft
        padding: Theme.spaceLg

        AppButton {
            text: root.confirmText
            variant: root.danger ? "danger" : "primary"
            onClicked: {
                root.confirmed()
                root.close()
            }
        }

        AppButton {
            text: root.cancelText
            variant: "secondary"
            focus: true
            onClicked: root.close()
        }
    }

    onOpened: {
        // 危险操作默认聚焦「取消」：回车不会误触发
        if (danger && footer && footer.children.length > 1)
            footer.children[1].forceActiveFocus()
    }
}
