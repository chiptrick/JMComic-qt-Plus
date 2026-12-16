// 阅读器：纯 QML 重写（旧层是 C++ 单视口自绘 ReaderView）。
//
// 9 种阅读模式的数值与 Python ReadMode 一致（0..8），不可改：
//   0 上下滚动 / 1 左右翻页 / 2 左右双页 / 3 右左双页 / 4 左右滚动
//   5 右左滚动 / 6 右左双页（滚轮正序）/ 7 等宽 / 8 右左滚动（滚轮正序）
// 页图由 PageLoader 渐进加载：先按总页数占位，单页到货即显示。
//
// 本轮补齐（对齐 Python read_tool.py）：
//   * 自动滚动 / 自动翻页（F5）：消费 Reader.turnMs / scrollStep / scrollMs，
//     这三个偏好此前只存取、没有消费者。
//   * 滚轮翻页、双指缩放、双击缩放。
//   * 亮度与夜间滤镜（遮罩实现，不改图片本身）。
//   * 全屏（F11）、复制当前图、保存当前图。
//   * 跨章节连续阅读（在线读上一章/下一章；本地「全部阅读」按章节目录切）。
import QtQuick
import QtQuick.Controls
import QtQuick.Window
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "reader"
    property string pageTitle: Reader.label

    property bool chrome: true
    property int current: 0

    // 窄屏（<600dp）：顶栏只留按钮，标题与页码文本让位，避免左右两组控件互相挤压溢出
    readonly property bool narrow: width < 600

    // 自动滚动 / 自动翻页（滚动模式按 scrollStep/scrollMs 推进，翻页模式按 turnMs 翻页）
    property bool autoRunning: false
    // 双击缩放前的倍数，双击在「放大」与「还原」之间切
    property int zoomBeforeDoubleTap: 100
    // 首次进入的帮助浮层：只在 Reader.helpShown 为 false 时出现
    property bool helpVisible: false

    readonly property int mode: Reader.mode
    readonly property bool scrollMode: mode === 0 || mode === 4 || mode === 5 || mode === 7 || mode === 8
    readonly property bool horizontalScroll: mode === 4 || mode === 5 || mode === 8
    readonly property bool doublePage: mode === 2 || mode === 3 || mode === 6
    readonly property bool rtl: mode === 3 || mode === 5 || mode === 6 || mode === 8
    readonly property int unitSize: doublePage ? 2 : 1
    readonly property int unitCount: Math.ceil(Reader.pages.length / unitSize)

    Component.onCompleted: {
        Reader.refreshSr()
        if (params && params.localDirs) {
            Reader.openLocalMany(params.localDirs)
        } else if (params && params.localDir) {
            Reader.openLocal(params.localDir)
        } else if (params && params.chapterId) {
            Reader.open(params.chapterId, params.label || "")
            Reader.recordRead(params.albumId || "", params.albumTitle || "",
                              params.chapterId, params.label || "")
        }
        // 首次进入阅读器才弹帮助；用户勾过「不再提示」后落盘为 true，不再弹。
        page.helpVisible = !Reader.helpShown
    }

    Component.onDestruction: {
        page.autoRunning = false
        Reader.close()
    }

    onCurrentChanged: {
        Reader.noteCurrentPage(current)
        // 翻页模式：page.current 是唯一事实源。页码滑块、键盘、点击两侧都先改
        // current，再由这里驱动 Pager.goTo；Pager 不再反向绑定 currentIndex，
        // 避免 goTo 内部赋值把外部绑定解除（I-01 的行为分叉根因）。
        if (page.scrollMode || !pageView)
            return
        var unit = Math.floor(page.current / page.unitSize)
        if (pageView.currentIndex !== unit)
            pageView.goTo(unit, true)
    }

    // 换章 / 换模式后页码必须回到 0，否则会停在上一章的页号上
    Connections {
        target: Reader
        function onPagesChanged() {
            if (page.current !== 0 && Reader.pages.length > 0 && page.current >= Reader.pages.length)
                page.current = 0
        }
        function onSrToast(text, tone) { Toasts.show(text, { tone: tone }) }
    }

    // ---------------------------------------------------------------- 自动滚动 / 自动翻页
    Timer {
        id: autoTimer
        objectName: "autoTimer"
        // 滚动模式按 scrollMs 走一步；翻页模式按 turnMs 翻一页
        interval: page.scrollMode ? Math.max(16, Reader.scrollMs) : Math.max(500, Reader.turnMs)
        repeat: true
        running: page.autoRunning && Reader.pages.length > 0 && !Reader.loading
        onTriggered: page.autoStep()
    }

    function autoStep() {
        if (Reader.pages.length === 0) {
            page.autoRunning = false
            return
        }
        if (!page.scrollMode) {
            // 翻页模式：到底就停，不循环（与 Python OpenNextEps 的边界处理一致）
            if (page.current + page.unitSize >= Reader.pages.length) {
                if (!page.autoNextChapter()) {
                    page.autoRunning = false
                    Toasts.show(qsTr("已到最后一页"), {})
                }
                return
            }
            page.turn(1)
            return
        }
        // 滚动模式：按 step 推进 contentY/X，到底自动翻到下一章
        var step = Math.max(1, Reader.scrollStep)
        if (page.horizontalScroll) {
            var maxX = Math.max(0, scrollView.contentWidth - scrollView.width)
            if (scrollView.contentX >= maxX - 1) {
                if (!page.autoNextChapter())
                    page.autoRunning = false
                return
            }
            scrollView.contentX = Math.min(maxX, scrollView.contentX + step)
        } else {
            var maxY = Math.max(0, scrollView.contentHeight - scrollView.height)
            if (scrollView.contentY >= maxY - 1) {
                if (!page.autoNextChapter())
                    page.autoRunning = false
                return
            }
            scrollView.contentY = Math.min(maxY, scrollView.contentY + step)
        }
    }

    // 自动翻到下一章（在线章节）；本地全部阅读则跳到下一章节目录
    function autoNextChapter() {
        if (Reader.localChapters.length > 0) {
            var start = Reader.jumpToLocalChapter(Reader.localChapterIndex + 1)
            if (start < 0)
                return false
            page.jumpTo(start)
            return true
        }
        if (!Reader.hasNextChapter)
            return false
        return page.openChapter(Reader.chapterIndex + 1)
    }

    function openChapter(index) {
        var ok = Reader.openChapterAt(index)
        if (ok) {
            page.current = 0
            page.chrome = true
        }
        return ok
    }

    // ---------------------------------------------------------------- 内容
    Item {
        anchors.fill: parent
        opacity: Reader.pages.length > 0 || Reader.loading ? 1 : 0
        visible: opacity > 0
        Behavior on opacity {
            enabled: Theme.motionEnabled
            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
        }
        // 滚动模式（0/4/5/7/8）
        ListView {
            id: scrollView
            objectName: "scrollView"
            anchors.fill: parent
            visible: page.scrollMode
            orientation: page.horizontalScroll ? ListView.Horizontal : ListView.Vertical
            model: Reader.pages
            clip: true
            cacheBuffer: 1200
            layoutDirection: page.rtl ? Qt.RightToLeft : Qt.LeftToRight
            currentIndex: page.current
            boundsBehavior: Flickable.StopAtBounds
            delegate: Item {
                required property int index
                required property string modelData
                width: page.horizontalScroll ? scrollView.height * 0.7 : scrollView.width
                height: page.horizontalScroll ? scrollView.height : scrollView.width * 1.4

                ReaderImage {
                    anchors.fill: parent
                    source: page.sourceAt(Reader.pages, Reader.srPaths, index)
                    zoom: Reader.zoom
                }
            }
            onCurrentIndexChanged: page.current = currentIndex
        }
        AppScrollBar {
            anchors.fill: scrollView
            target: scrollView
            horizontal: page.horizontalScroll
        }


        // 翻页模式（1/2/3/6）：一次手势一页
        Pager {
            id: pageView
            objectName: "pageView"
            anchors.fill: parent
            visible: !page.scrollMode
            count: page.unitCount
            rtl: page.rtl
            pageFactory: function(index) { return unitComp }
            onIndexChanged: function(index) { page.current = index * page.unitSize }
        }

        Component {
            id: unitComp

            Item {
                property int sectionIndex: 0

                Row {
                    anchors.fill: parent
                    spacing: 0

                    ReaderImage {
                        width: pageView.width / page.unitSize
                        height: pageView.height
                        source: page.sourceAt(Reader.pages, Reader.srPaths,
                                              parent.parent.sectionIndex * page.unitSize)
                        zoom: Reader.zoom
                    }

                    ReaderImage {
                        width: pageView.width / page.unitSize
                        height: pageView.height
                        visible: page.unitSize === 2
                        source: page.sourceAt(Reader.pages, Reader.srPaths,
                                              parent.parent.sectionIndex * page.unitSize + 1)
                        zoom: Reader.zoom
                    }
                }
            }
        }

        // 点击分区：中间显隐工具条，两侧翻页（滚动模式下只显隐工具条）。
        //
        // 用 TapHandler 而不是 MouseArea：MouseArea 盖在上面会抢走按下并偷走拖动，
        // 页内的 Pager / ListView 就再也滑不动了。TapHandler 只观察点击，不参与拖动。
        TapHandler {
            objectName: "tapHandlerPage"
            enabled: !page.scrollMode
            onTapped: function(eventPoint, button) {
                if (Nav.swipeLocked)
                    return
                var w = page.width
                var x = eventPoint.position.x
                if (x < w * 0.3)
                    page.turn(-1)
                else if (x > w * 0.7)
                    page.turn(1)
                else
                    page.chrome = !page.chrome
            }
            // 双击缩放：在「放大」与「还原」之间切
            onDoubleTapped: function(eventPoint, button) { page.toggleDoubleTapZoom() }
        }

        TapHandler {
            objectName: "tapHandlerScroll"
            enabled: page.scrollMode
            onTapped: function(eventPoint, button) {
                page.chrome = !page.chrome
            }
            onDoubleTapped: function(eventPoint, button) { page.toggleDoubleTapZoom() }
        }

        // 滚轮：翻页模式翻页；滚动模式交给 ListView 自己滚（这里不接管）
        WheelHandler {
            objectName: "wheelHandler"
            enabled: !page.scrollMode
            target: null
            onWheel: function(event) {
                if (page.applyWheel(event.angleDelta.y))
                    event.accepted = true
            }
        }

        // 双指缩放：只改 Reader.zoom（落盘），图片按比例跟随
        PinchHandler {
            objectName: "pinchHandler"
            target: null
            onActiveChanged: {
                if (active)
                    page.pinchBegin()
            }
            onScaleChanged: function(delta) { page.applyPinch(scale) }
        }

        // 亮度与夜间滤镜：盖一层遮罩，不动图片本身
        Rectangle {
            anchors.fill: parent
            color: Theme.readerDim
            opacity: (100 - Reader.brightness) / 100
            visible: opacity > 0
            Accessible.ignored: true
        }

        Rectangle {
            anchors.fill: parent
            // 夜间滤镜：压暗 + 暖色调（琥珀色叠加）
            color: Theme.nightTint
            opacity: Reader.nightFilter ? 0.35 : 0
            visible: opacity > 0
            Accessible.ignored: true
        }
    }

    // ---------------------------------------------------------------- 工具条
    Rectangle {
        id: topChrome
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: Theme.touchMin + Theme.spaceSm
        color: Theme.overlay
        opacity: page.chrome ? 1 : 0
        visible: opacity > 0
        enabled: page.chrome
        Behavior on opacity {
            enabled: Theme.motionEnabled
            NumberAnimation { duration: Theme.durationFast }
        }

        Row {
            anchors.left: parent.left
            anchors.leftMargin: Theme.spaceSm
            anchors.verticalCenter: parent.verticalCenter
            spacing: Theme.spaceXs

            AppIconButton {
                iconName: "back"
                accessibleName: qsTr("返回")
                onClicked: Nav.pop()
            }
            AppText {
                text: Reader.label
                visible: !page.narrow
                anchors.verticalCenter: parent.verticalCenter
            }
        }

        Row {
            anchors.right: parent.right
            anchors.rightMargin: Theme.spaceSm
            anchors.verticalCenter: parent.verticalCenter
            spacing: Theme.spaceXs

            AppIconButton {
                iconName: page.autoRunning ? "pause" : "play"
                accessibleName: page.autoRunning ? qsTr("停止自动翻页") : qsTr("开始自动翻页")
                enabled: Reader.pages.length > 0
                onClicked: page.autoRunning = !page.autoRunning
            }

            AppBusy {
                running: Reader.srBusy
                size: Theme.fontBody + 4
                anchors.verticalCenter: parent.verticalCenter
            }

            AppText {
                text: qsTr("%1 / %2").arg(page.current + 1).arg(Math.max(1, Reader.pages.length))
                tone: "dim"
                visible: !page.narrow
                anchors.verticalCenter: parent.verticalCenter
            }

            AppIconButton {
                iconName: "menu"
                accessibleName: qsTr("阅读设置")
                onClicked: readerMenu.open()
            }
        }
    }

    Rectangle {
        id: bottomChrome
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        height: Theme.touchMin + Theme.spaceSm
        color: Theme.overlay
        opacity: page.chrome ? 1 : 0
        visible: opacity > 0
        enabled: page.chrome
        Behavior on opacity {
            enabled: Theme.motionEnabled
            NumberAnimation { duration: Theme.durationFast }
        }

        Row {
            anchors.fill: parent
            anchors.margins: Theme.spaceSm
            spacing: Theme.spaceSm

            // 上一章（在线章节 / 本地全部阅读都有）
            AppIconButton {
                iconName: "back"
                accessibleName: qsTr("上一页")
                onClicked: page.turn(-1)
                anchors.verticalCenter: parent.verticalCenter
            }

            Slider {
                id: pageSlider
                width: parent.width - Theme.touchMin * 2 - Theme.spaceSm * 2
                height: parent.height
                from: 0
                to: Math.max(0, Reader.pages.length - 1)
                stepSize: 1
                value: page.current
                onMoved: page.jumpTo(value)
            }

            AppIconButton {
                iconName: "chevronRight"
                accessibleName: qsTr("下一页")
                onClicked: page.turn(1)
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }

    // ---------------------------------------------------------------- 菜单
    Menu {
        enter: AppPopupEnter {}
        exit: AppPopupExit {}
        id: readerMenu
        onAboutToShow: Reader.refreshSr()

        Menu {

            enter: AppPopupEnter {}

            exit: AppPopupExit {}
            title: qsTr("阅读模式")
            Repeater {
                model: [
                    { label: qsTr("上下滚动"), value: 0 },
                    { label: qsTr("左右翻页"), value: 1 },
                    { label: qsTr("左右双页"), value: 2 },
                    { label: qsTr("右左双页"), value: 3 },
                    { label: qsTr("左右滚动"), value: 4 },
                    { label: qsTr("右左滚动"), value: 5 },
                    { label: qsTr("右左双页（滚轮正序）"), value: 6 },
                    { label: qsTr("等宽"), value: 7 },
                    { label: qsTr("右左滚动（滚轮正序）"), value: 8 }
                ]
                delegate: MenuItem {
                    required property var modelData
                    text: modelData.label
                    checkable: true
                    checked: Reader.mode === modelData.value
                    onTriggered: Reader.mode = modelData.value
                }
            }
        }

        // 章节：在线时来自 /chapter 的 series；本地全部阅读时是章节目录
        Menu {
            enter: AppPopupEnter {}
            exit: AppPopupExit {}
            title: qsTr("章节")
            visible: Reader.chapters.length > 0 || Reader.localChapters.length > 0

            MenuItem {
                text: qsTr("上一章")
                enabled: Reader.localChapters.length > 0
                         ? Reader.localChapterIndex > 0
                         : Reader.hasPrevChapter
                onTriggered: {
                    if (Reader.localChapters.length > 0) {
                        var start = Reader.jumpToLocalChapter(Reader.localChapterIndex - 1)
                        if (start >= 0)
                            page.jumpTo(start)
                    } else {
                        page.openChapter(Reader.chapterIndex - 1)
                    }
                }
            }
            MenuItem {
                text: qsTr("下一章")
                enabled: Reader.localChapters.length > 0
                         ? Reader.localChapterIndex + 1 < Reader.localChapters.length
                         : Reader.hasNextChapter
                onTriggered: {
                    if (Reader.localChapters.length > 0) {
                        var start = Reader.jumpToLocalChapter(Reader.localChapterIndex + 1)
                        if (start >= 0)
                            page.jumpTo(start)
                    } else {
                        page.openChapter(Reader.chapterIndex + 1)
                    }
                }
            }

            MenuSeparator { visible: Reader.chapters.length > 1 }

            Repeater {
                model: Reader.chapters
                delegate: MenuItem {
                    required property var modelData
                    required property int index
                    // 显示名由 ComicFacts::ChapterTitle 统一生成；没有 title 时才自己兜底。
                    text: modelData.title !== undefined
                          ? modelData.title
                          : (modelData.name !== "" ? modelData.name
                                                   : qsTr("第 %1 章").arg(index + 1))
                    checkable: true
                    checked: Reader.chapterIndex === index
                    onTriggered: page.openChapter(index)
                }
            }
        }

        // 超分（旧层是菜单里的「本张超分 / 自动超分」两个入口）
        Menu {
            enter: AppPopupEnter {}
            exit: AppPopupExit {}
            title: qsTr("超分")

            MenuItem {
                text: qsTr("本张超分 (F2)")
                enabled: Reader.srAvailable && Reader.pages.length > 0
                checkable: true
                checked: Reader.srActive(page.current)
                onTriggered: Reader.toggleSr(page.current)
            }
            MenuItem {
                text: qsTr("自动超分（每页）")
                enabled: Reader.srAvailable
                checkable: true
                checked: Reader.autoSr
                onTriggered: Reader.autoSr = !Reader.autoSr
            }
            MenuItem {
                text: qsTr("取消超分（恢复原图）")
                enabled: Reader.srAnyActive()
                onTriggered: Reader.cancelSrAll()
            }
            // 不可用时把原因摆出来，而不是让菜单项静默失效
            MenuItem {
                text: qsTr("超分不可用：%1").arg(Reader.srReason)
                enabled: false
                visible: !Reader.srAvailable
            }
            MenuItem {
                text: qsTr("模型：%1 · %2×").arg(Reader.srModel).arg(Reader.srScale)
                enabled: false
                visible: Reader.srAvailable
            }
        }

        // 自动滚动 / 自动翻页：三个偏好之前只存取、没有消费者
        Menu {
            enter: AppPopupEnter {}
            exit: AppPopupExit {}
            title: qsTr("自动翻页")

            MenuItem {
                text: qsTr("自动滚动 / 自动翻页 (F5)")
                checkable: true
                checked: page.autoRunning
                enabled: Reader.pages.length > 0
                onTriggered: page.autoRunning = !page.autoRunning
            }

            MenuItem {
                text: qsTr("翻页间隔：%1 秒").arg((Reader.turnMs / 1000).toFixed(1))
                enabled: false
                visible: !page.scrollMode
            }
            MenuItem {
                text: qsTr("翻页间隔 +1 秒")
                visible: !page.scrollMode
                onTriggered: Reader.turnMs = Math.min(120000, Reader.turnMs + 1000)
            }
            MenuItem {
                text: qsTr("翻页间隔 -1 秒")
                visible: !page.scrollMode
                onTriggered: Reader.turnMs = Math.max(500, Reader.turnMs - 1000)
            }

            MenuItem {
                text: qsTr("滚动步长：%1 px").arg(Reader.scrollStep)
                enabled: false
                visible: page.scrollMode
            }
            MenuItem {
                text: qsTr("滚动步长 +5")
                visible: page.scrollMode
                onTriggered: Reader.scrollStep = Math.min(400, Reader.scrollStep + 5)
            }
            MenuItem {
                text: qsTr("滚动步长 -5")
                visible: page.scrollMode
                onTriggered: Reader.scrollStep = Math.max(1, Reader.scrollStep - 5)
            }
            MenuItem {
                text: qsTr("滚动间隔：%1 ms").arg(Reader.scrollMs)
                enabled: false
                visible: page.scrollMode
            }
            MenuItem {
                text: qsTr("滚动间隔 +20 ms")
                visible: page.scrollMode
                onTriggered: Reader.scrollMs = Math.min(2000, Reader.scrollMs + 20)
            }
            MenuItem {
                text: qsTr("滚动间隔 -20 ms")
                visible: page.scrollMode
                onTriggered: Reader.scrollMs = Math.max(16, Reader.scrollMs - 20)
            }
        }

        // 亮度与夜间滤镜
        Menu {
            enter: AppPopupEnter {}
            exit: AppPopupExit {}
            title: qsTr("亮度")

            MenuItem {
                text: qsTr("亮度：%1%").arg(Reader.brightness)
                enabled: false
            }
            MenuItem {
                text: qsTr("更亮")
                onTriggered: Reader.brightness = Math.min(100, Reader.brightness + 10)
            }
            MenuItem {
                text: qsTr("更暗")
                onTriggered: Reader.brightness = Math.max(10, Reader.brightness - 10)
            }
            MenuItem {
                text: qsTr("恢复 100%")
                onTriggered: Reader.brightness = 100
            }
            MenuItem {
                text: qsTr("夜间滤镜")
                checkable: true
                checked: Reader.nightFilter
                onTriggered: Reader.nightFilter = !Reader.nightFilter
            }
        }

        MenuItem {
            text: qsTr("放大")
            onTriggered: Reader.zoom = Math.min(500, Reader.zoom + 25)
        }
        MenuItem {
            text: qsTr("缩小")
            onTriggered: Reader.zoom = Math.max(20, Reader.zoom - 25)
        }
        MenuItem {
            text: qsTr("恢复原尺寸")
            onTriggered: Reader.zoom = 100
        }
        MenuItem {
            text: qsTr("全屏 (F11)")
            checkable: true
            checked: page.Window.visibility === Window.FullScreen
            onTriggered: page.toggleFullscreen()
        }
        MenuItem {
            text: qsTr("复制当前图")
            enabled: Reader.pages.length > 0
            onTriggered: Reader.copyImage(page.current)
        }
        MenuItem {
            text: qsTr("保存当前图")
            enabled: Reader.pages.length > 0
            onTriggered: Reader.saveImage(page.current)
        }
        MenuItem {
            text: qsTr("隐藏工具条")
            onTriggered: page.chrome = false
        }
    }

    // ---------------------------------------------------------------- 状态
    Item {
        id: readerLoading
        anchors.fill: parent
        opacity: Reader.loading && Reader.pages.length === 0 ? 1 : 0
        visible: opacity > 0
        Behavior on opacity {
            enabled: Theme.motionEnabled
            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
        }
        Item {
            anchors.fill: parent
            clip: true
            property bool regressIgnore: true

            Column {
                width: parent.width

                Repeater {
                    model: page.scrollMode ? 2 : 1
                    delegate: Skeleton {
                        width: readerLoading.width
                        height: page.scrollMode ? readerLoading.width * 1.4
                                               : readerLoading.height
                        radius: 0
                    }
                }
            }
        }
        Column {
            anchors.centerIn: parent
            spacing: Theme.spaceMd

            AppBusy {
                running: page.visible && Reader.loading && Reader.pages.length === 0
                announceChanges: true
                anchors.horizontalCenter: parent.horizontalCenter
            }
            AppText {
                text: qsTr("正在加载章节…")
                tone: "dim"
                anchors.horizontalCenter: parent.horizontalCenter
            }
        }
    }

    EmptyState {
        anchors.centerIn: parent
        width: parent.width
        opacity: !Reader.loading && Reader.error !== "" ? 1 : 0
        visible: opacity > 0
        Behavior on opacity {
            enabled: Theme.motionEnabled
            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
        }
        iconName: "info"
        title: qsTr("章节加载失败")
        description: Reader.error
        tone: "danger"
        actionText: qsTr("重试")
        onActionClicked: Reader.open(page.params.chapterId, page.params.label || "")
    }

    // ---------------------------------------------------------------- 动作
    // 超分后的图直接顶替原图；未超分（或已取消）时回落到原图。
    // pages / srPaths 必须作为参数传进来：绑定依赖的是求值时读到的属性。
    function sourceAt(pages, srPaths, index) {
        if (index < 0 || index >= pages.length)
            return ""
        var up = srPaths[index]
        return (up !== undefined && up !== "") ? up : pages[index]
    }

    function unitSource(unitIndex, offset) {
        return page.sourceAt(Reader.pages, Reader.srPaths, unitIndex * page.unitSize + offset)
    }

    function turn(delta) {
        var next = page.current + delta * page.unitSize
        if (next < 0 || next >= Reader.pages.length)
            return
        page.jumpTo(next)
    }

    function jumpTo(index) {
        var target = Math.max(0, Math.min(index, Math.max(0, Reader.pages.length - 1)))
        if (page.scrollMode) {
            page.current = target
            scrollView.currentIndex = page.current
        } else {
            // 先让 Pager 从当前 offset 动画到目标，再同步精确页号；
            // 顺序反过来会先触发绑定同步、硬跳，再跑一次空动画。
            pageView.goTo(Math.floor(target / page.unitSize), true)
            page.current = target
        }
    }

    // 双击缩放：已放大过就回到双击前的倍数，否则放大到 200%
    function toggleDoubleTapZoom() {
        if (Reader.zoom !== 100) {
            Reader.zoom = page.zoomBeforeDoubleTap
            return
        }
        page.zoomBeforeDoubleTap = 100
        Reader.zoom = 200
    }

    // 滚轮翻页（WheelHandler 与回归门禁共用同一入口）。
    // angleDelta.y 为 0 时不接管：返回 false，事件继续往下走。
    function applyWheel(angleDeltaY) {
        if (angleDeltaY === 0)
            return false
        page.turn(angleDeltaY < 0 ? 1 : -1)
        return true
    }

    // 双指缩放：手势起手时记下基准倍数，整个手势都以它为准（不随中途结果累乘）。
    function pinchBegin() {
        page.zoomBeforeDoubleTap = Reader.zoom
    }

    // scale 是相对手势起点的累计倍数；夹紧到 20% ~ 500%。
    function applyPinch(scale) {
        Reader.zoom = Math.max(20, Math.min(500,
                             Math.round(page.zoomBeforeDoubleTap * scale)))
    }

    function toggleFullscreen() {
        // Window 附加属性的 visibility 是只读的（Qt 6.12 的 QQuickWindowAttached 没有
        // WRITE），直接给 page.Window.visibility 赋值会抛 "Cannot assign to read-only
        // property"。必须取到真正的窗口对象再改。
        var win = page.Window.window
        if (!win)
            return
        if (win.visibility === Window.FullScreen)
            win.visibility = Window.Windowed
        else
            win.visibility = Window.FullScreen
    }

    // 从滚动模式切到翻页模式（或双页/单页切换）时，Pager 没有绑定可跟随，
    // 需要显式落位；模式切换本身不做动画。
    onModeChanged: {
        if (!pageView)
            return
        var target = page.current
        if (page.scrollMode) {
            scrollView.currentIndex = target
        } else {
            pageView.goTo(Math.floor(target / page.unitSize), false)
            page.current = target
        }
    }

    Keys.onPressed: function(event) {
        if (event.key === Qt.Key_Right || event.key === Qt.Key_Down || event.key === Qt.Key_Space)
            page.turn(1)
        else if (event.key === Qt.Key_Left || event.key === Qt.Key_Up)
            page.turn(-1)
        else if (event.key === Qt.Key_Plus || event.key === Qt.Key_Equal)
            Reader.zoom = Math.min(500, Reader.zoom + 25)
        else if (event.key === Qt.Key_Minus)
            Reader.zoom = Math.max(20, Reader.zoom - 25)
        else if (event.key === Qt.Key_0)
            Reader.zoom = 100
        else if (event.key === Qt.Key_F2)
            Reader.toggleSr(page.current)
        else if (event.key === Qt.Key_F5) {
            page.autoRunning = !page.autoRunning
        } else if (event.key === Qt.Key_F11) {
            page.toggleFullscreen()
        } else if (event.key === Qt.Key_PageDown)
            page.turn(1)
        else if (event.key === Qt.Key_PageUp)
            page.turn(-1)
        else
            return
        event.accepted = true
    }

    // ---------------------------------------------------------------- 首次进入帮助浮层
    // 只在 Reader.helpShown 为 false 时出现；「不再提示」落盘 ui.ini 的 reader/helpShown。
    // 用普通 Item 而不是 Popup：回归门禁要按 objectName 定位它，且它不能挡住
    // 页面项树（Popup 不在项树里，bounds 检查与事件注入都会漏掉它）。
    Item {
        id: helpOverlay
        objectName: "readerHelpOverlay"
        anchors.fill: parent
        visible: page.helpVisible
        opacity: page.helpVisible ? 1 : 0
        Behavior on opacity {
            enabled: Theme.motionEnabled
            NumberAnimation { duration: Theme.durationFast }
        }

        Rectangle {
            anchors.fill: parent
            color: Theme.scrim
        }

        // 盖住整页的点击：浮层打开时不让翻页/缩放手势穿透到下面的内容
        MouseArea {
            anchors.fill: parent
            onClicked: page.helpVisible = false
        }

        AppCard {
            objectName: "readerHelpCard"
            anchors.centerIn: parent
            width: Math.min(380, page.width - Theme.spaceXl * 2)

            Column {
                id: helpCol
                anchors.fill: parent
                anchors.margins: Theme.spaceLg
                spacing: Theme.spaceSm

                AppText {
                    width: helpCol.width
                    text: qsTr("阅读器操作")
                    variant: "subtitle"
                }

                Repeater {
                    model: [
                        qsTr("左右滑动或点击两侧翻页"),
                        qsTr("双击放大 / 还原"),
                        qsTr("F5 自动滚动 / 自动翻页"),
                        qsTr("F11 全屏"),
                        qsTr("点击中间显示 / 隐藏工具条")
                    ]
                    delegate: AppText {
                        required property string modelData
                        width: helpCol.width
                        text: "· " + modelData
                        tone: "dim"
                        wrap: true
                    }
                }

                Row {
                    width: helpCol.width
                    spacing: Theme.spaceSm
                    layoutDirection: Qt.RightToLeft

                    AppButton {
                        objectName: "readerHelpNever"
                        text: qsTr("不再提示")
                        onClicked: {
                            Reader.helpShown = true
                            page.helpVisible = false
                        }
                    }

                    AppButton {
                        objectName: "readerHelpOk"
                        text: qsTr("知道了")
                        variant: "secondary"
                        onClicked: page.helpVisible = false
                    }
                }
            }

            height: helpCol.implicitHeight + Theme.spaceLg * 2
        }
    }
}
