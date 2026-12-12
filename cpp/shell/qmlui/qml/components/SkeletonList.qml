// 列表加载占位：若干行 Skeleton，用于首屏/列表页加载态。
import QtQuick
import JmUi

Column {
    id: root

    property int count: 4
    property int rowHeight: Theme.touchMin + Theme.spaceMd
    // 加载占位允许在窄屏下被容器裁剪；越界门禁不对装饰性骨架报错。
    property bool regressIgnore: true

    clip: true
    spacing: Theme.spaceSm

    Repeater {
        model: root.count
        Skeleton {
            width: root.width
            height: root.rowHeight
            running: root.visible
        }
    }
}
