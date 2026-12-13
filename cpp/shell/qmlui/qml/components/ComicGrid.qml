// 作品网格：响应式列数 + 纵向滚动。
//
// 封面宽度回传给 C++ 模型，封面按实际显示尺寸请求（provider 不再二次缩放）。
import QtQuick
import JmUi

Item {
    id: grid

    property var model: null
    // 最小列宽跟着「设置 → 列表外观 → 封面宽度」走
    property int minCellWidth: Settings.coverSize
    property int spacing: Theme.spaceMd

    // 标题行数（0 = 隐藏，1..3，4 = 不限时按 3 行预留，避免行高随内容跳动）
    readonly property int titleLineCount: {
        var n = Settings.titleLines
        if (n === 4)
            return 3
        return Math.max(0, Math.min(3, n))
    }

    signal activated(string comicId)
    signal longPressed(string comicId, real globalX, real globalY)
    signal reachedBottom

    // 窄屏（<600dp）单列：两列会把封面压到 150dp 以下，标题与作者都读不清
    readonly property bool narrow: width < 600

    readonly property int columns: {
        var base = Math.max(2, Math.floor(width / (minCellWidth + spacing)))
        return grid.narrow ? 1 : base
    }
    // GridView 每格占 cellWidth + spacing（最后一格也带右侧间距）。列数按
    // 「每列 minCellWidth + spacing」计算，cellWidth 再扣掉 columns 个间距；
    // 否则总宽会多出 spacing，GridView 排不下计算结果，右侧空出整整一列
    //（WSA 实测：360dp 只显示 1 列，宽窗口 5 列占不满）。
    readonly property int cellWidth: Math.max(1, Math.floor((width - spacing * columns) / columns))

    onCellWidthChanged: {
        if (model && model.setCoverWidth)
            model.setCoverWidth(cellWidth)
    }

    GridView {
        id: view
        anchors.fill: parent
        model: grid.model
        clip: true
        cacheBuffer: 400
        cellWidth: grid.cellWidth + grid.spacing
        cellHeight: Math.round(grid.cellWidth * 4 / 3
                               + Theme.spaceXs * (2 + (grid.titleLineCount > 0 ? 1 : 0)
                                                  + (Settings.showCategory ? 1 : 0))
                               + Theme.fontCaption * 1.4 * grid.titleLineCount
                               + Theme.fontCaption * 1.4
                               + (Settings.showCategory ? Theme.fontCaption * 1.4 : 0))
                   + grid.spacing
        topMargin: Theme.spaceSm
        bottomMargin: Theme.spaceXl
        flickDeceleration: 2500
        maximumFlickVelocity: 6000

        delegate: ComicCard {
            width: grid.cellWidth
            onActivated: function(comicId) { grid.activated(comicId) }
            onLongPressed: function(comicId, gx, gy) { grid.longPressed(comicId, gx, gy) }
        }

        onContentYChanged: {
            if (contentHeight > 0 && contentY + height >= contentHeight - 240)
                grid.reachedBottom()
        }
    }

    // 滚动条：APK 里没有 QtQuick.Controls 的 ScrollIndicator（见 docs 记录的坑），
    // 用 visibleArea 自绘。
    Rectangle {
        width: 3
        radius: 1.5
        color: Theme.dividerStrong
        opacity: view.moving ? 0.9 : 0.0
        x: parent.width - width - 2
        y: view.topMargin + view.visibleArea.yPosition * (view.height - height)
        height: Math.max(24, view.visibleArea.heightRatio * view.height)
        Behavior on opacity {
            enabled: Theme.motionEnabled
            NumberAnimation { duration: Theme.durationFast }
        }
    }
}
