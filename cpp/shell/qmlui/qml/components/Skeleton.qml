// 骨架屏。旧层只有 3px 扫描线 LoadingBar，列表加载时整页空白。
import QtQuick
import JmUi

Rectangle {
    id: root

    property bool running: true

    color: Theme.surfaceAlt
    radius: Theme.radiusSm
    clip: true

    // 微光条按设计从左侧移入，越界检查对它豁免
    Rectangle {
        property bool regressIgnore: true
        width: parent.width * 0.6
        height: parent.height
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0.0; color: "transparent" }
            GradientStop { position: 0.5; color: Theme.withAlpha(Theme.text, 0.06) }
            GradientStop { position: 1.0; color: "transparent" }
        }
        // 关闭动效时保留静态骨架底色，但不显示移动的微光条。
        opacity: root.running && Theme.motionEnabled ? 1 : 0

        SequentialAnimation on x {
            running: root.running && Theme.motionEnabled
            loops: Animation.Infinite
            NumberAnimation { from: -parent.width * 0.6; to: parent.width; duration: 1200; easing.type: Easing.InOutQuad }
        }
    }
}
