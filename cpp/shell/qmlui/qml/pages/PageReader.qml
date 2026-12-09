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
        if (params && params.localDir) {
            Reader.openLocal(params.localDir)
        } else if (params && params.chapterId) {
            Reader.open(params.chapterId, params.label || "")
            Reader.recordRead(params.albumId || "", params.albumTitle || "",
                              params.chapterId, params.label || "")
        }
    }

    Component.onDestruction: Reader.close()

    // ---------------------------------------------------------------- 内容
    Item {
        anchors.fill: parent
        visible: Reader.pages.length > 0 || Reader.loading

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
                    source: modelData
                    zoom: Reader.zoom
                }
            }
            onCurrentIndexChanged: page.current = currentIndex
        }

        // 翻页模式（1/2/3/6）：一次手势一页
        Pager {
            id: pageView
            anchors.fill: parent
            visible: !page.scrollMode
            count: page.unitCount
            rtl: page.rtl
            currentIndex: Math.floor(page.current / page.unitSize)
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
                        source: page.unitSource(parent.parent.sectionIndex, 0)
                        zoom: Reader.zoom
                    }

                    ReaderImage {
                        width: pageView.width / page.unitSize
                        height: pageView.height
                        visible: page.unitSize === 2
                        source: page.unitSource(parent.parent.sectionIndex, 1)
                        zoom: Reader.zoom
                    }
                }
            }
        }

        // 点击分区：中间显隐工具条，两侧翻页（滚动模式下只显隐工具条）
        MouseArea {
            anchors.fill: parent
            enabled: !page.scrollMode
            propagateComposedEvents: true
            onClicked: function(mouse) {
                var w = width
                if (mouse.x < w * 0.3)
                    page.turn(-1)
                else if (mouse.x > w * 0.7)
                    page.turn(1)
                else
                    page.chrome = !page.chrome
                mouse.accepted = false
            }
            z: 1
        }

        MouseArea {
            anchors.fill: parent
            enabled: page.scrollMode
            propagateComposedEvents: true
            onClicked: function(mouse) {
                page.chrome = !page.chrome
                mouse.accepted = false
            }
            z: 1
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
        Behavior on opacity { NumberAnimation { duration: Theme.durationFast } }

        Row {
            anchors.left: parent.left
            anchors.leftMargin: Theme.spaceSm
            anchors.verticalCenter: parent.verticalCenter
            spacing: Theme.spaceXs

            AppIconButton {
                iconName: "back"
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

            AppText {
                text: qsTr("%1 / %2").arg(page.current + 1).arg(Math.max(1, Reader.pages.length))
                tone: "dim"
                anchors.verticalCenter: parent.verticalCenter
            }

            AppIconButton {
                iconName: "menu"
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
        Behavior on opacity { NumberAnimation { duration: Theme.durationFast } }

        Row {
            anchors.fill: parent
            anchors.margins: Theme.spaceSm
            spacing: Theme.spaceSm

            AppIconButton {
                iconName: "back"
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
                onClicked: page.turn(1)
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }

    // ---------------------------------------------------------------- 菜单
    Menu {
        id: readerMenu

        Menu {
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
        visible: Reader.loading && Reader.pages.length === 0

        Column {
            anchors.centerIn: parent
            spacing: Theme.spaceMd

            BusyIndicator {
                anchors.horizontalCenter: parent.horizontalCenter
                running: true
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
        visible: !Reader.loading && Reader.error !== ""
        iconName: "info"
        title: qsTr("章节加载失败")
        description: Reader.error
        tone: "danger"
        actionText: qsTr("重试")
        onActionClicked: Reader.open(page.params.chapterId, page.params.label || "")
    }

    // ---------------------------------------------------------------- 动作
    function unitSource(unitIndex, offset) {
        var idx = unitIndex * page.unitSize + offset
        return idx < Reader.pages.length ? Reader.pages[idx] : ""
    }

    function turn(delta) {
        var next = page.current + delta * page.unitSize
        if (next < 0 || next >= Reader.pages.length)
            return
        page.jumpTo(next)
    }

    function jumpTo(index) {
        page.current = Math.max(0, Math.min(index, Math.max(0, Reader.pages.length - 1)))
        if (page.scrollMode)
            scrollView.currentIndex = page.current
        else
            pageView.goTo(Math.floor(page.current / page.unitSize), true)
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
        else
            return
        event.accepted = true
    }
}
