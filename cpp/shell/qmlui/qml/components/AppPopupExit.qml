// Popup / Menu / Dialog 的统一退场：120ms 淡出 + 轻微缩小。
import QtQuick
import JmUi

Transition {
    enabled: Theme.motionEnabled
    NumberAnimation { property: "opacity"; from: 1; to: 0
                      duration: Theme.durationFast; easing.type: Easing.InCubic }
    NumberAnimation { property: "scale"; from: 1; to: 0.98
                      duration: Theme.durationFast; easing.type: Easing.InCubic }
}
