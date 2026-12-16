// 回归探针：真实 ComicGrid 的布局不变量检查（不复制产品列数公式 / 断点阈值）。
//
// 背景：GridView.cellWidth 含每格右侧的 spacing，最后一格也占 spacing。
// 如果列数计算把最后一格的 spacing 也算成可用宽度，GridView 会少排一列，
// 右侧空出整整一列。旧的 boundsViolations 只查溢出，抓不到这种「没铺满」。
//
// E-05：断言只检查「声明与实际排布一致」的不变量——product 的 narrow 阈值（600dp）
// 与列数公式可以自由调整；这里只验证声明列数 == GridView 实际容量 == 首行
// delegate 数、delegate 等宽无重叠、行内铺满且右侧余量小于一整格、无横向溢出。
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
        var widths = []
        var minW = Number.MAX_VALUE
        var maxW = 0
        for (var j = 0; j < first.length; ++j) {
            xs.push(Math.round(first[j].x))
            widths.push(Math.round(first[j].width))
            minW = Math.min(minW, first[j].width)
            maxW = Math.max(maxW, first[j].width)
            right = Math.max(right, first[j].x + first[j].width)
        }
        // 重叠检查：首行按 x 排序后，后一项起点必须不小于前一项终点。
        var overlaps = 0
        var minGap = Number.MAX_VALUE
        for (var m2 = 1; m2 < first.length; ++m2) {
            var diff = first[m2].x - (first[m2 - 1].x + first[m2 - 1].width)
            if (diff < -0.5)
                overlaps += 1
            minGap = Math.min(minGap, diff)
        }
        var widthsOk = first.length > 0
            && (maxW - minW) <= 1.0
            && Math.abs(first[0].width - grid.cellWidth) <= 1.0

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
            widths: widths.join(","),
            minDelegateWidth: minW,
            maxDelegateWidth: maxW,
            widthsOk: widthsOk,
            overlaps: overlaps,
            minGap: minGap === Number.MAX_VALUE ? 0 : minGap,
            contentChildren: kids.length,
            viewCount: view.count,
            minY: minY
        }
    }
}