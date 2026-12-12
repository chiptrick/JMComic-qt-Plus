// 统一滚动条：覆盖 moving / flicking，位置随 visibleArea 更新。
// 不接收输入，只做视觉提示。
import QtQuick
import JmUi

Item {
    id: root

    property Flickable target: null
    property bool horizontal: false

    visible: target !== null
             && (horizontal ? target.contentWidth > target.width + 1
                            : target.contentHeight > target.height + 1)
    opacity: target && (target.moving || target.flicking) ? 1 : 0
    Behavior on opacity {
        enabled: Theme.motionEnabled
        NumberAnimation { duration: Theme.durationFast }
    }

    Rectangle {
        width: root.horizontal
               ? Math.max(24, target.visibleArea.widthRatio * target.width)
               : 3
        height: root.horizontal
                ? 3
                : Math.max(24, target.visibleArea.heightRatio * target.height)
        radius: width / 2
        color: Theme.dividerStrong
        x: root.horizontal
           ? target.visibleArea.xPosition * target.width
           : target.width - width - 2
        y: root.horizontal
           ? target.height - height - 2
           : target.visibleArea.yPosition * target.height
    }
}
