// 卡片容器。
import QtQuick
import JmUi

Rectangle {
    id: root

    property bool bordered: true
    property int padding: Theme.spaceLg

    color: Theme.surface
    radius: Theme.radiusMd
    border.width: bordered ? 1 : 0
    border.color: Theme.divider
}
