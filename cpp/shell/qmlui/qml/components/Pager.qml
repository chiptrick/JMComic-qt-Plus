// 分页容器：一次手势一页，首尾不级联。
//
// 为什么不用 ListView.snapMode：Qt 6.12 上该枚举已不可用（实测报
// "Unable to assign [undefined] to QQuickListView::SnapMode"）。
// 这里自己实现，并且直接对齐旧层 SectionSwipe 的取证参数：
//   * 提交阈值 28% 页宽（或速度 ≥ 0.35 px/ms）；
//   * 换页动画 240ms / OutCubic；
//   * 一次手势最多一页；
//   * 首尾不级联、不回弹（boundsBehavior = StopAtBounds）；
//   * 横向拖动与页内纵向滚动由 Flickable 的方向过滤负责（等价轴锁）。
import QtQuick
import JmUi

Item {
    id: pager

    property int count: 0
    property int currentIndex: 0
    property bool rtl: false
    // 按 index 返回页内容的 Component
    property var pageFactory: null

    signal indexChanged(int index)

    readonly property real pageWidth: width

    function _xFor(index) {
        return (pager.rtl ? (pager.count - 1 - index) : index) * pageWidth
    }

    function _indexFor(x) {
        var raw = Math.round(x / pageWidth)
        return pager.rtl ? (pager.count - 1 - raw) : raw
    }

    function goTo(index, animate) {
        index = Math.max(0, Math.min(index, pager.count - 1))
        if (index === pager.currentIndex && !anim.running)
            return
        pager.currentIndex = index
        pager.indexChanged(index)
        if (animate === false) {
            flick.contentX = pager._xFor(index)
            return
        }
        anim.from = flick.contentX
        anim.to = pager._xFor(index)
        anim.restart()
    }

    Flickable {
        id: flick
        anchors.fill: parent
        contentWidth: pager.count * pager.pageWidth
        contentHeight: height
        flickableDirection: Flickable.HorizontalFlick
        boundsBehavior: Flickable.StopAtBounds
        interactive: pager.count > 1
        clip: true

        Row {
            height: flick.height
            layoutDirection: pager.rtl ? Qt.RightToLeft : Qt.LeftToRight

            Repeater {
                model: pager.count
                delegate: Item {
                    required property int index
                    width: flick.width
                    height: flick.height

                    Loader {
                        anchors.fill: parent
                        active: Math.abs(index - pager.currentIndex) <= 1
                        sourceComponent: pager.pageFactory ? pager.pageFactory(index) : null
                        onLoaded: if (item && item.sectionIndex !== undefined)
                                     item.sectionIndex = index
                    }
                }
            }
        }

        property real _startX: 0

        onMovementStarted: _startX = contentX
        onFlickStarted: {
            // 速度达到阈值时也只翻一页
            var v = horizontalVelocity
            if (Math.abs(v) >= 0.35 * 1000) {
                cancelFlick()
                var dir = (v > 0) ? -1 : 1
                if (pager.rtl)
                    dir = -dir
                pager.goTo(pager.currentIndex + dir, true)
            }
        }
        onMovementEnded: {
            var dx = contentX - _startX
            if (Math.abs(dx) >= pager.pageWidth * 0.28) {
                var dir = dx < 0 ? 1 : -1
                if (pager.rtl)
                    dir = -dir
                pager.goTo(pager.currentIndex + dir, true)
            } else {
                pager.goTo(pager.currentIndex, true)
            }
        }
    }

    NumberAnimation {
        id: anim
        target: flick
        property: "contentX"
        duration: Theme.durationSlow
        easing.type: Easing.OutCubic
    }

    onCurrentIndexChanged: {
        if (!anim.running)
            flick.contentX = _xFor(currentIndex)
    }
}
