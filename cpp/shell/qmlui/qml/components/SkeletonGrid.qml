// 作品网格骨架：列数、格宽、格高与卡片内部结构与 ComicGrid / ComicCard 一致。
import QtQuick
import JmUi

Item {
    id: root

    property int count: 8
    property int spacing: Theme.spaceMd
    property int minCellWidth: Math.round(Settings.coverSize * Theme.fontScale)
    // 加载占位允许被容器裁剪；越界门禁不对装饰性骨架报错。
    property bool regressIgnore: true

    readonly property int titleLineCount: {
        var n = Settings.titleLines
        if (n === 4)
            return 3
        return Math.max(0, Math.min(3, n))
    }
    readonly property int columns: Math.max(2, Math.floor(width / (minCellWidth + spacing)))
    readonly property int cellWidth: Math.max(1, Math.floor((width - spacing * columns) / columns))
    readonly property int cellHeight: Math.round(cellWidth * 4 / 3
        + Theme.spaceXs * (2 + (titleLineCount > 0 ? 1 : 0) + (Settings.showCategory ? 1 : 0))
        + Theme.fontCaption * 1.4 * titleLineCount
        + Theme.fontCaption * 1.4
        + (Settings.showCategory ? Theme.fontCaption * 1.4 : 0))

    GridView {
        anchors.fill: parent
        interactive: false
        clip: true
        model: root.count
        cellWidth: root.cellWidth + root.spacing
        cellHeight: root.cellHeight + root.spacing

        delegate: Column {
            width: root.cellWidth
            spacing: Theme.spaceXs

            Skeleton {
                width: parent.width
                height: width * 4 / 3
                radius: Theme.radiusMd
            }

            Repeater {
                model: root.titleLineCount
                delegate: Skeleton {
                    required property int index
                    width: index === root.titleLineCount - 1
                           ? Math.round(parent.width * 0.7) : parent.width
                    height: Theme.fontCaption
                }
            }

            Skeleton {
                width: Math.round(parent.width * 0.55)
                height: Theme.fontCaption
            }

            Skeleton {
                width: Math.round(parent.width * 0.35)
                height: Theme.fontCaption
                visible: Settings.showCategory
            }
        }
    }
}
