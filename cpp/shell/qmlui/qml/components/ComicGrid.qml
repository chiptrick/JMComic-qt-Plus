// 作品网格：响应式列数 + 纵向滚动。
//
// 封面宽度回传给 C++ 模型，封面按实际显示尺寸请求（provider 不再二次缩放）。
import QtQuick
import JmUi

Item {
    id: grid

    property var model: null
    property int minCellWidth: 120
    property int spacing: Theme.spaceMd

    signal activated(string comicId)
    signal longPressed(string comicId, real globalX, real globalY)
    signal reachedBottom

    readonly property int columns: Math.max(2, Math.floor((width + spacing) / (minCellWidth + spacing)))
    readonly property int cellWidth: Math.floor((width - spacing * (columns - 1)) / columns)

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
        cellHeight: Math.round(grid.cellWidth * 4 / 3 + Theme.spaceXs * 3
                               + Theme.fontCaption * 2.8 + Theme.fontCaption * 1.4) + grid.spacing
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
