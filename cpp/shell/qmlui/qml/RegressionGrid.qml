// 回归探针：真实 ComicGrid 的「计算列数 vs 实际排布」检查。
//
// 背景：GridView.cellWidth 含每格右侧的 spacing，最后一格也占 spacing。
// 如果列数计算把最后一格的 spacing 也算成可用宽度，GridView 会少排一列，
// 右侧空出整整一列。旧的 boundsViolations 只查溢出，抓不到这种「没铺满」。
//
// 探针放在窗口外并用 opacity: 0 隐藏，但保持 visible: true，让真实 GridView
// 正常创建 delegate、完成布局；断言读取的是 delegate 的实际 x/y/宽度。
import QtQuick
import JmUi

Item {
    id: probe

    width: 360
    height: 560
    x: 0
    y: 0
    z: 1000
    opacity: 0
    enabled: false

    ListModel { id: probeModel }

    ComicGrid {
        id: grid
        width: parent.width
        height: parent.height
        model: probeModel
    }

    function seed(count) {
        probeModel.clear()
        for (var i = 0; i < count; ++i) {
            probeModel.append({
                "id": "probe-" + i,
                "title": "probe-" + i,
                "metaText": "meta",
                "coverSource": ""
            })
        }
    }

    function setGridWidth(w) {
        width = w
    }

    function gridView() {
        for (var i = 0; i < grid.children.length; ++i) {
            var c = grid.children[i]
            if (c.cellWidth !== undefined && c.contentItem !== undefined
                    && c.count !== undefined)
                return c
        }
        return null
    }

    // 读取真实布局结果，不依赖 GridView 的内部列数属性。
    function report() {
        var view = gridView()
        if (!view)
            return { ok: false, reason: "GridView not found" }

        // 只取真实 delegate：contentItem.children 还会混入视图内部辅助项。
        var kids = []
        for (var i = 0; i < view.count; ++i) {
            var d = view.itemAtIndex(i)
            if (d && d.visible && d.width > 0)
                kids.push(d)
        }
        var first = []
        var minY = Number.MAX_VALUE
        for (var k = 0; k < kids.length; ++k)
            minY = Math.min(minY, kids[k].y)
        for (var m = 0; m < kids.length; ++m) {
            if (Math.abs(kids[m].y - minY) <= 1.5)
                first.push(kids[m])
        }
        first.sort(function(a, b) { return a.x - b.x })

        var right = 0
        var xs = []
        for (var j = 0; j < first.length; ++j) {
            xs.push(Math.round(first[j].x))
            right = Math.max(right, first[j].x + first[j].width)
        }

        return {
            ok: true,
            width: width,
            spacing: grid.spacing,
            minCellWidth: grid.minCellWidth,
            columns: grid.columns,
            cellWidth: grid.cellWidth,
            viewCellWidth: view.cellWidth,
            capacity: Math.floor(width / view.cellWidth + 0.000001),
            firstRow: first.length,
            rightEdge: right,
            firstXs: xs.join(","),
            contentChildren: kids.length,
            viewCount: view.count,
            minY: minY
        }
    }
}