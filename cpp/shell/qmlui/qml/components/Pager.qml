// 分页容器：一次手势一页，首尾不级联。
//
// 为什么不用 ListView.snapMode：Qt 6.12 上该枚举已不可用（实测报
// "Unable to assign [undefined] to QQuickListView::SnapMode"）。
//
// 手势不再交给 Flickable：它的方向过滤 + 系统 startDragDistance 不是旧层的取证
// 口径，而且 boundsBehavior 只能硬停。这里把 Flickable 整个去掉，偏移量 _offset
// 完全由本文件驱动，手势用 PointHandler 做**被动观察**（passive grab 不可被任何
// Item 抢走），所以页内 GridView / ListView 的纵向滚动始终不被本组件打断：
//   * 轴锁：位移超过 12px 且 |dx| > 1.2·|dy| 才接管为横向拖动，否则整段放弃横滑；
//   * 橡皮筋：越界位移 ×0.32，松手回弹，只回弹不换页；
//   * 左缘让位：触摸起手落在左侧 24dp 内不接管，留给系统返回手势；
//   * 提交阈值 28% 页宽，或速度 ≥ 0.35 px/ms；
//   * 换页动画 240ms / OutCubic；
//   * 一次手势最多一页（位移夹在 ±一屏），首尾分区不级联。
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
    // 回归门禁取样：不要通过内部私有属性判断动画是否真的在跑。
    readonly property bool animating: anim.running
    readonly property real offset: _offset

    // ---- 旧层 SectionSwipe 的取证参数（docs/home_section_swipe.md:21-41） ----
    readonly property real commitRatio: 0.28     // 位移阈值：28% 页宽
    readonly property real commitVelocity: 0.35  // 速度阈值：0.35 px/ms
    readonly property real axisLockPx: 12        // 轴锁：位移超过 12px 才判轴
    readonly property real axisRatio: 1.2        // |dx| > 1.2·|dy| 才算横向
    readonly property real rubberFactor: 0.32    // 越界橡皮筋系数
    readonly property real edgeGuardPx: 24       // 左缘 24dp（QML 逻辑像素即 dp）

    // ---- 手势状态（0 空闲 / 1 待判轴 / 2 横向拖动 / 3 整段放弃） ----
    property int _phase: 0
    property real _offset: 0      // 当前横向偏移，语义同旧实现的 Flickable.contentX
    property real _fromX: 0       // 接管瞬间的偏移
    property real _pressX: 0
    property real _pressY: 0
    property real _lastX: 0
    property real _lastT: 0
    property real _velocity: 0    // 手指速度 px/ms，右为正
    property bool _selfMove: false

    readonly property real _maxX: Math.max(0, (pager.count - 1) * pager.pageWidth)

    function _xFor(index) {
        return (pager.rtl ? (pager.count - 1 - index) : index) * pageWidth
    }

    function _isTouch() {
        var d = probe.point.device
        return !!d && d.type === PointerDevice.TouchScreen
    }

    // 判轴通过后才接管：先停掉换页动画，从当前进度接着拖。
    function _applyDrag(dx) {
        // 一次手势最多一页：位移夹在 ±一屏
        var d = Math.max(-pager.pageWidth, Math.min(dx, pager.pageWidth))
        var raw = pager._fromX - d
        // 越界按 ×0.32 橡皮筋，只回弹不换页
        if (raw < 0)
            raw *= pager.rubberFactor
        else if (raw > pager._maxX)
            raw = pager._maxX + (raw - pager._maxX) * pager.rubberFactor
        pager._offset = raw
    }

    function _begin(px, py) {
        pager._phase = 1
        pager._pressX = px
        pager._pressY = py
        pager._lastX = px
        pager._lastT = Date.now()
        pager._velocity = 0
        // 没有可翻的页；触摸起手贴左缘 24dp 让给系统返回手势（物理左缘，RTL 也是它）
        if (pager.count <= 1)
            pager._phase = 3
        else if (pager._isTouch() && px < pager.edgeGuardPx)
            pager._phase = 3
    }

    function _track() {
        if (!probe.active)
            return
        var pt = probe.point
        pager._move(pt.position.x, pt.position.y, pt.pressPosition.x, pt.pressPosition.y)
    }

    function _move(x, y, pressX, pressY) {
        if (pager._phase === 0)
            pager._begin(pressX, pressY)

        var now = Date.now()
        var dt = now - pager._lastT
        var dx = 0
        var dy = 0
        if (dt > 0) {
            // 速度按 px/ms 估；同一毫秒内的两次事件不参与估速（dt = 0 会除零）
            pager._velocity = pager._velocity * 0.6 + ((x - pager._lastX) / dt) * 0.4
            pager._lastT = now
        }
        // 落点必须始终取最后一次事件的位置，不能因为 dt = 0 而停在旧值
        pager._lastX = x

        if (pager._phase === 1) {
            dx = x - pager._pressX
            dy = y - pager._pressY
            if (Math.sqrt(dx * dx + dy * dy) < pager.axisLockPx)
                return
            if (Math.abs(dx) > pager.axisRatio * Math.abs(dy)) {
                // 横向占优：接管。动画中再次按下时从当前进度接续。
                pager._phase = 2
                anim.stop()
                pager._fromX = pager._offset
                grabber.enabled = true
                Nav.swipeLocked = true
            } else {
                // 纵向占优：整段放弃横滑，交给页内滚动
                pager._phase = 3
                return
            }
        }

        if (pager._phase === 2)
            pager._applyDrag(x - pager._pressX)
    }

    function _end() {
        var phase = pager._phase
        pager._phase = 0
        grabber.enabled = false
        if (phase !== 2)
            return
        // 保持到本轮事件派发结束：卡片的 MouseArea 可能在 handler 之后才收到
        // release；立刻解锁会把它当点击打开详情页。
        Qt.callLater(function() { Nav.swipeLocked = false })

        var dx = pager._lastX - pager._pressX
        // 停住不动再松手不算甩动
        var v = (Date.now() - pager._lastT > 100) ? 0 : pager._velocity
        var byVel = Math.abs(v) >= pager.commitVelocity
        var byDist = Math.abs(dx) >= pager.pageWidth * pager.commitRatio
        var dir = 0
        if (byVel)
            dir = v < 0 ? 1 : -1
        else if (byDist)
            dir = dx < 0 ? 1 : -1
        if (pager.rtl)
            dir = -dir
        pager.goTo(pager.currentIndex + dir, true)
    }

    // 唯一的翻页入口。index 与当前页相同且已落位时直接返回，
    // 避免 `anim.from === anim.to` 空跑 240ms（I-01）。
    function goTo(index, animate) {
        index = Math.max(0, Math.min(index, pager.count - 1))
        var target = pager._xFor(index)
        var indexChanged = index !== pager.currentIndex
        if (!indexChanged && !anim.running && Math.abs(pager._offset - target) < 0.5)
            return
        pager._selfMove = true
        if (indexChanged) {
            pager.currentIndex = index
            pager.indexChanged(index)
        }
        pager._selfMove = false
        anim.stop()
        if (animate === false || !Theme.motionEnabled) {
            pager._offset = target
            return
        }
        anim.from = pager._offset
        anim.to = target
        anim.restart()
    }

    function _resync(force) {
        if (pager._phase !== 0 && force !== true)
            return
        if (force === true) {
            // 拖动/换页中窗口尺寸变化：立即结束手势并落位，避免半页错位。
            pager._phase = 0
            grabber.enabled = false
            Nav.swipeLocked = false
        }
        anim.stop()
        pager._offset = pager._xFor(pager.currentIndex)
    }

    Item {
        id: view
        anchors.fill: parent
        clip: true

        Row {
            id: strip
            x: -pager._offset
            width: pager.count * pager.pageWidth
            height: view.height
            layoutDirection: pager.rtl ? Qt.RightToLeft : Qt.LeftToRight

            Repeater {
                model: pager.count
                delegate: Item {
                    required property int index
                    width: view.width
                    height: view.height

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
    }

    // 覆盖在 view 之上的一层透明观察层：把手势 handler 挂在一个真正位于
    // 命中路径上的 Item 上。Qt Quick 的 pointer handler 只给命中路径上的 Item
    // 派发事件；直接挂在 pager 根 Item 上时，触摸落在 GridView / 卡片 MouseArea
    // 上就收不到任何事件（真机实测左右滑完全失效）。
    // 这层没有 MouseArea，PointHandler 的 target 又是 null，不会 grab，也不会
    // 拦截页内点击和纵向滚动；判轴通过后由 grabber 独占 grab。
    Item {
        id: gestureOverlay
        anchors.fill: parent
        z: 50
        // 只做被动观察：不会被 Flickable / MouseArea 抢走，
        // 所以页内纵向滚动照常进行，而这里仍能拿到完整的 press / move / release。
        PointHandler {
            id: probe
            target: null
            acceptedButtons: Qt.NoButton
            onActiveChanged: if (!active) pager._end()
            onPointChanged: pager._track()
        }

        // 判轴通过后打开，尽量把独占 grab 从页内控件手里拿过来；同时由
        // Nav.swipeLocked 丢弃本次 release 的卡片点击（见 _move/_end）。
        // 打不开也只是退化成「只观察 + 点击屏蔽」，与旧层行为一致。
        DragHandler {
            id: grabber
            target: null
            enabled: false
            acceptedButtons: Qt.NoButton
            dragThreshold: 0
        }
    }

    NumberAnimation {
        id: anim
        target: pager
        property: "_offset"
        duration: Theme.durationSlow
        easing.type: Easing.OutCubic
    }

    // 外部直接写 currentIndex（首页分区栏点击）也必须走位移过渡；
    // 这里不再硬跳，且把 indexChanged 同步出去，页面侧无需再绑定 currentIndex，
    // 从而不会出现「goTo 赋值解除外部绑定」的行为分叉。
    onCurrentIndexChanged: {
        if (pager._selfMove)
            return
        var target = pager._xFor(pager.currentIndex)
        pager.indexChanged(pager.currentIndex)
        anim.stop()
        if (!Theme.motionEnabled || pager._phase === 2) {
            pager._offset = target
            return
        }
        if (Math.abs(pager._offset - target) < 0.5)
            return
        anim.from = pager._offset
        anim.to = target
        anim.restart()
    }

    // 运行中关闭动效：正在跑的动画立即落到终值，不留半截位移。
    Connections {
        target: Theme
        function onChanged() {
            if (!Theme.motionEnabled) {
                anim.stop()
                pager._offset = pager._xFor(pager.currentIndex)
            }
        }
    }

    onCountChanged: pager._resync()
    onWidthChanged: pager._resync(true)
    onRtlChanged: pager._resync()
    Component.onDestruction: Nav.swipeLocked = false
}
