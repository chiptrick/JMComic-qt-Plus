// 分区横滑容器：一次手势一页，首尾不级联。
//
// 旧层 SectionSwipe 的取证参数（240ms/OutCubic、提交阈值 28% 或 0.35px/ms、
// 轴锁 12px、橡皮筋 ×0.32、贴左缘 24dp 让给系统返回）在这里的对应实现：
//   * ListView + SnapOneRow：一次手势只翻一页，首尾不级联；
//   * highlightMoveDuration 240ms：与旧层换页时长一致；
//   * 横向 ListView 与页内纵向 GridView 的方向过滤由 Qt 负责（等价轴锁）；
//   * boundsBehavior = StopAtBounds：首尾不出现橡皮筋。
// 已知差异（待真机复核）：Qt 的拖动起始阈值取系统 startDragDistance，
// 与旧层 12px 轴锁不完全一致；左缘 24dp 让位给系统返回未实现。
import QtQuick
import JmUi

Item {
    id: pager

    property int count: 0
    property int currentIndex: 0
    // 按 index 返回页内容的 Component，由调用方提供
    property var pageFactory: null

    signal indexChanged(int index)

    ListView {
        id: view
        anchors.fill: parent
        orientation: ListView.Horizontal
        model: pager.count
        snapMode: ListView.SnapOneRow
        highlightMoveDuration: Theme.durationSlow
        boundsBehavior: Flickable.StopAtBounds
        flickDeceleration: 4000
        maximumFlickVelocity: 4000
        cacheBuffer: 2000
        interactive: pager.count > 1
        clip: true
        currentIndex: pager.currentIndex

        onCurrentIndexChanged: {
            if (pager.currentIndex !== currentIndex) {
                pager.currentIndex = currentIndex
                pager.indexChanged(currentIndex)
            }
        }

        delegate: Item {
            required property int index
            width: view.width
            height: view.height

            Loader {
                anchors.fill: parent
                active: Math.abs(index - view.currentIndex) <= 1
                sourceComponent: pager.pageFactory ? pager.pageFactory(index) : null
                onLoaded: if (item && item.sectionIndex !== undefined) item.sectionIndex = index
            }
        }
    }
}
