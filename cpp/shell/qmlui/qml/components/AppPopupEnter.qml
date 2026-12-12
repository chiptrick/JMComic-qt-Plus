// Popup / Menu / Dialog 的统一入场：180ms 淡入 + 轻微缩放落位。
import QtQuick
import JmUi

Transition {
    enabled: Theme.motionEnabled
    NumberAnimation { property: "opacity"; from: 0; to: 1
                      duration: Theme.durationBase; easing.type: Easing.OutCubic }
    NumberAnimation { property: "scale"; from: 0.98; to: 1
                      duration: Theme.durationBase; easing.type: Easing.OutCubic }
}
