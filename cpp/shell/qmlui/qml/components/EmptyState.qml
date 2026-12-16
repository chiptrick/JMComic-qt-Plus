// 空态 / 错误态 / 未登录态的统一呈现。
// 旧层三套前缀并存（「暂无」/「还没有」/「尚未」），这里由调用方给完整文案，
// 组件只负责版式；三种语义用 iconName 与 tone 区分。
import QtQuick
import JmUi

Item {
    id: root

    property string iconName: "info"
    property string title: ""
    property string description: ""
    property string actionText: ""
    // text | danger
    property string tone: "text"

    signal actionClicked

    // Qt 6.12 的 QML Accessible 角色包含 AlertMessage（对应 QAccessible::AlertMessage）：
    // 错误态用它让读屏软件按警报播报，普通空态用 StaticText。
    Accessible.role: root.tone === "danger" ? Accessible.AlertMessage : Accessible.StaticText
    Accessible.name: {
        var parts = []
        if (root.title !== "")
            parts.push(root.title)
        if (root.description !== "")
            parts.push(root.description)
        return parts.join("。")
    }

    implicitWidth: Math.max(Math.round(240 * Theme.fontScale),
                            column.implicitWidth + Theme.spaceXxl * 2)
    implicitHeight: column.implicitHeight + Theme.spaceXxl * 2

    Column {
        id: column
        anchors.centerIn: parent
        width: Math.min(parent.width - Theme.spaceXxl * 2, Math.round(360 * Theme.fontScale))
        spacing: Theme.spaceMd

        AppIcon {
            name: root.iconName
            size: Math.round(40 * Theme.fontScale)
            color: root.tone === "danger" ? Theme.danger : Theme.textFaint
            anchors.horizontalCenter: parent.horizontalCenter
        }

        AppText {
            text: root.title
            variant: "subtitle"
            tone: root.tone === "danger" ? "danger" : "text"
            wrap: true
            horizontalAlignment: Text.AlignHCenter
            width: parent.width
        }

        AppText {
            text: root.description
            variant: "caption"
            tone: "dim"
            wrap: true
            horizontalAlignment: Text.AlignHCenter
            width: parent.width
            visible: root.description !== ""
        }

        AppButton {
            text: root.actionText
            variant: "secondary"
            visible: root.actionText !== ""
            onClicked: root.actionClicked()
            anchors.horizontalCenter: parent.horizontalCenter
        }
    }
}
