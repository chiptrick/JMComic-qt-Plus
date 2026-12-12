// 阅读器：纯 QML 重写（旧层是 C++ 单视口自绘 ReaderView）。
//
// 9 种阅读模式的数值与 Python ReadMode 一致（0..8），不可改：
//   0 上下滚动 / 1 左右翻页 / 2 左右双页 / 3 右左双页 / 4 左右滚动
//   5 右左滚动 / 6 右左双页（滚轮正序）/ 7 等宽 / 8 右左滚动（滚轮正序）
// 页图由 PageLoader 渐进加载：先按总页数占位，单页到货即显示。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "reader"
    property string pageTitle: Reader.label

    property bool chrome: true
    property int current: 0

    readonly property int mode: Reader.mode
    readonly property bool scrollMode: mode === 0 || mode === 4 || mode === 5 || mode === 7 || mode === 8
    readonly property bool horizontalScroll: mode === 4 || mode === 5 || mode === 8
    readonly property bool doublePage: mode === 2 || mode === 3 || mode === 6
    readonly property bool rtl: mode === 3 || mode === 5 || mode === 6 || mode === 8
    readonly property int unitSize: doublePage ? 2 : 1
    readonly property int unitCount: Math.ceil(Reader.pages.length / unitSize)

    Component.onCompleted: {
        Reader.refreshSr()
        if (params && params.localDir) {
            Reader.openLocal(params.localDir)
        } else if (params && params.chapterId) {
            Reader.open(params.chapterId, params.label || "")
            Reader.recordRead(params.albumId || "", params.albumTitle || "",
                              params.chapterId, params.label || "")
        }
    }

    Component.onDestruction: Reader.close()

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

    // 超分的结果与失败原因由 Reader 统一发信号，界面只负责呈现
    Connections {
        target: Reader
        function onSrToast(text, tone) { Toasts.show(text, { tone: tone }) }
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
            enabled: !page.scrollMode
            onTapped: function(eventPoint, button) {
                var w = page.width
                var x = eventPoint.position.x
                if (x < w * 0.3)
                    page.turn(-1)
                else if (x > w * 0.7)
                    page.turn(1)
                else
                    page.chrome = !page.chrome
            }
        }

        TapHandler {
            enabled: page.scrollMode
            onTapped: function(eventPoint, button) {
                page.chrome = !page.chrome
            }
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
                anchors.verticalCenter: parent.verticalCenter
            }
        }

        Row {
            anchors.right: parent.right
            anchors.rightMargin: Theme.spaceSm
            anchors.verticalCenter: parent.verticalCenter
            spacing: Theme.spaceXs

            AppBusy {
                running: Reader.srBusy
                size: Theme.fontBody + 4
                anchors.verticalCenter: parent.verticalCenter
            }

            AppText {
                text: qsTr("%1 / %2").arg(page.current + 1).arg(Math.max(1, Reader.pages.length))
                tone: "dim"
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
            text: qsTr("隐藏工具条")
            onTriggered: page.chrome = false
        }
    }

    // ---------------------------------------------------------------- 状态
    Item {
        anchors.fill: parent
        opacity: Reader.loading && Reader.pages.length === 0 ? 1 : 0
        visible: opacity > 0
        Behavior on opacity {
            enabled: Theme.motionEnabled
            NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
        }
        SkeletonList {
            anchors.fill: parent
            anchors.margins: Theme.spaceMd
            count: 3
            rowHeight: Theme.touchMin * 2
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
        else
            return
        event.accepted = true
    }
}
