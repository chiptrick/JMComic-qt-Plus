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
        // 关闭动效/低性能档时保留静态骨架底色，但不显示移动的微光条。
        opacity: root.running && Theme.shimmerEnabled ? 1 : 0
        visible: opacity > 0
        Behavior on opacity {
            enabled: Theme.motionEnabled
            NumberAnimation { duration: Theme.durationFast }
        }

        SequentialAnimation on x {
            id: shimmerAnim
            // 页面不可见/隐藏即停，避免后台页面无限循环。
            running: root.visible && root.running && Theme.shimmerEnabled
            loops: Animation.Infinite
            NumberAnimation {
                from: -parent.width * 0.6
                to: parent.width
                duration: Math.max(1, Theme.durationSlow * 5)
                easing.type: Easing.InOutQuad
            }
        }
    }

    // resize 时 from/to 绑定会变，必须重启才能覆盖新的宽度。
    onWidthChanged: if (shimmerAnim.running) shimmerAnim.restart()
}
