// 图标：把旧层 C++ 自绘的 Glyph（37 个）移植到 QML。
//
// 为什么不用 Image / SVG 文件：该构建没有 svg 图片插件（旧层因此要在运行时把
// qss 里的 svg 重绘成 PNG 写盘）。QtQuick.Shapes 直接吃路径数据，没有插件依赖。
//
// 坐标沿用旧层的 24x24 设计网格与 1.7 线宽，缩放由 Shape 的 Scale 变换完成，
// 所以线宽、端点风格与旧层一致。颜色只来自 color 属性或 Theme，不写死字面量。
//
// 可用 name：
//   home grid search heart download folder clock comment sparkle gear info user
//   back play plus check close minimize maximize refresh trash pause sun moon
//   chevronRight star speed bookmark calendar server layers menu
import QtQuick
import QtQuick.Shapes
import JmUi

Item {
    id: root

    property string name: ""
    property int size: Math.round(20 * Theme.fontScale)
    property color color: Theme.text
    property real strokeWidth: 1.7

    implicitWidth: size
    implicitHeight: size

    readonly property string _path: buildPath(name)
    readonly property bool _filled: isFilled(name)

    Shape {
        width: 24
        height: 24
        transform: Scale {
            xScale: root.width / 24
            yScale: root.height / 24
        }
        ShapePath {
            strokeColor: root._filled ? "transparent" : root.color
            fillColor: root._filled ? root.color : "transparent"
            strokeWidth: root.strokeWidth
            Behavior on strokeColor {
                enabled: Theme.motionEnabled
                ColorAnimation { duration: Theme.durationFast }
            }
            Behavior on fillColor {
                enabled: Theme.motionEnabled
                ColorAnimation { duration: Theme.durationFast }
            }
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: root._path }
        }
    }

    Component.onCompleted: {
        if (name !== "" && !knownNames().includes(name))
            console.warn("AppIcon: unknown icon name:", name)
    }

    // ------------------------------------------------------------ 几何工具
    function f(v) { return Math.round(v * 100) / 100 }

    // 圆：四段三次贝塞尔，避免 SVG 弧的 sweep 方向歧义
    function circle(cx, cy, r) {
        var k = 0.5522847498 * r
        return "M" + f(cx - r) + " " + f(cy) +
               " C" + f(cx - r) + " " + f(cy - k) + " " + f(cx - k) + " " + f(cy - r) + " " + f(cx) + " " + f(cy - r) +
               " C" + f(cx + k) + " " + f(cy - r) + " " + f(cx + r) + " " + f(cy - k) + " " + f(cx + r) + " " + f(cy) +
               " C" + f(cx + r) + " " + f(cy + k) + " " + f(cx + k) + " " + f(cy + r) + " " + f(cx) + " " + f(cy + r) +
               " C" + f(cx - k) + " " + f(cy + r) + " " + f(cx - r) + " " + f(cy + k) + " " + f(cx - r) + " " + f(cy) + " Z"
    }

    // 弧：按 Qt 约定（0 度在 3 点钟、逆时针为正）采样成折线
    function arc(cx, cy, r, startDeg, sweepDeg) {
        var steps = Math.max(8, Math.round(Math.abs(sweepDeg) / 6))
        var d = ""
        for (var i = 0; i <= steps; ++i) {
            var a = (startDeg + sweepDeg * i / steps) * Math.PI / 180
            d += (i === 0 ? "M" : " L") + f(cx + r * Math.cos(a)) + " " + f(cy - r * Math.sin(a))
        }
        return d
    }

    function rect(x, y, w, h) {
        return "M" + f(x) + " " + f(y) + " H" + f(x + w) + " V" + f(y + h) + " H" + f(x) + " Z"
    }

    function rays(cx, cy, r0, r1, count) {
        var d = ""
        for (var i = 0; i < count; ++i) {
            var a = i * Math.PI * 2 / count
            d += " M" + f(cx + r0 * Math.cos(a)) + " " + f(cy + r0 * Math.sin(a)) +
                 " L" + f(cx + r1 * Math.cos(a)) + " " + f(cy + r1 * Math.sin(a))
        }
        return d
    }

    // ------------------------------------------------------------ 图标表
    function knownNames() {
        return ["home", "grid", "search", "heart", "download", "folder", "clock", "comment",
                "sparkle", "gear", "info", "user", "back", "play", "plus", "check", "close",
                "minimize", "maximize", "refresh", "trash", "pause", "sun", "moon",
                "chevronRight", "star", "speed", "bookmark", "calendar", "server", "layers", "menu",
                "pencil"]
    }

    function isFilled(n) {
        return n === "play" || n === "star" || n === "sparkle" || n === "pause" || n === "bookmark"
    }

    function buildPath(n) {
        switch (n) {
        case "home":
            return "M4 11 L12 4 L20 11 M6.5 9.6 L6.5 20 L17.5 20 L17.5 9.6"
        case "grid":
            return rect(4, 4, 7, 7) + " " + rect(13, 4, 7, 7) + " " + rect(4, 13, 7, 7) + " " + rect(13, 13, 7, 7)
        case "search":
            return circle(11, 11, 6.2) + " M15.6 15.6 L20 20"
        case "heart":
            return "M12 20 C4 14.5 3 9.5 5.6 6.6 C8 4 11 5 12 7.4 " +
                   "C13 5 16 4 18.4 6.6 C21 9.5 20 14.5 12 20"
        case "download":
            return "M12 3.5 L12 15 M7.2 10.4 L12 15.4 L16.8 10.4 M4 19.5 L20 19.5"
        case "folder":
            return "M3 6.5 L10 6.5 L11.8 8.8 L21 8.8 L21 19 L3 19 Z"
        case "clock":
            return circle(12, 12, 8.2) + " M12 7.4 L12 12.2 L15.6 14"
        case "comment":
            return rect(3.2, 4.2, 17.6, 12.8) + " M8 17 L8 20.6 L12.2 17"
        case "sparkle":
            return "M12 3 C12.8 8.4 15.6 11.2 21 12 C15.6 12.8 12.8 15.6 12 21 " +
                   "C11.2 15.6 8.4 12.8 3 12 C8.4 11.2 11.2 8.4 12 3 Z"
        case "gear":
            return circle(12, 12, 3.4) + " " + circle(12, 12, 7.4) + rays(12, 12, 7.4, 9.6, 8)
        case "info":
            return circle(12, 12, 8.4) + " M12 10.8 L12 16.4 " + circle(12, 7.9, 0.7)
        case "user":
            return circle(12, 8.4, 3.8) +
                   " M4.8 20 C5.6 15.4 8.4 13.6 12 13.6 C15.6 13.6 18.4 15.4 19.2 20"
        case "back":
            return "M14.5 5 L7.5 12 L14.5 19"
        case "play":
            return "M8.5 5.5 L19 12 L8.5 18.5 Z"
        case "plus":
            return "M12 5 L12 19 M5 12 L19 12"
        case "check":
            return "M4.5 12.5 L9.6 17.6 L19.5 6.8"
        case "close":
            return "M6 6 L18 18 M18 6 L6 18"
        case "minimize":
            return "M5 12 L19 12"
        case "maximize":
            return rect(5.5, 5.5, 13, 13)
        case "refresh":
            return arc(12, 12, 7.5, 60, 300) + " M18.2 4.4 L18.2 9.2 L13.4 9.2"
        case "trash":
            return "M4.5 6.5 L19.5 6.5 M9.4 6.5 L9.4 4.2 L14.6 4.2 L14.6 6.5 " +
                   "M6.6 6.5 L7.6 20 L16.4 20 L17.4 6.5"
        case "pencil":
            return "M4.5 19.5 L5.6 15.1 L15.6 5.1 L18.9 8.4 L8.9 18.4 Z " +
                   "M13.4 7.3 L16.7 10.6"
        case "pause":
            return rect(7.4, 5.2, 3.4, 13.6) + " " + rect(13.2, 5.2, 3.4, 13.6)
        case "sun":
            return circle(12, 12, 4.2) + rays(12, 12, 6.4, 9, 8)
        case "moon":
            return "M15.6 3.8 C9.2 5.2 7.4 13.4 12.4 17.6 C14.4 19.2 17.2 19.4 19.4 17.8 " +
                   "C12.8 17.2 10.2 8.6 15.6 3.8"
        case "chevronRight":
            return "M9.5 5.5 L16 12 L9.5 18.5"
        case "star": {
            var d = "M12 3.4"
            for (var i = 0; i < 5; ++i) {
                var a = Math.PI / 2 + i * 4 * Math.PI / 5
                d += " L" + f(12 + Math.cos(a) * 8.5) + " " + f(12 - Math.sin(a) * 8.5)
            }
            return d + " Z"
        }
        case "speed":
            return arc(12, 14.6, 8.4, 20, 140) + " M12 15.6 L15.6 10.4"
        case "bookmark":
            return "M6.5 4.5 L17.5 4.5 L17.5 20 L12 16 L6.5 20 Z"
        case "calendar":
            return rect(3.6, 5.4, 16.8, 15) + " M3.6 9.8 L20.4 9.8 M8.2 3.4 L8.2 7 " +
                   "M15.8 3.4 L15.8 7 M8.2 13.2 L8.2 16.4 M12 13.2 L12 16.4"
        case "server":
            return rect(3.6, 4.6, 16.8, 6.2) + " " + rect(3.6, 13.2, 16.8, 6.2) +
                   " M7 7.7 L7.4 7.7 M7 16.3 L7.4 16.3"
        case "menu":
            return "M4 7 L20 7 M4 12 L20 12 M4 17 L20 17"
        case "layers":
            return "M12 3.4 L20.4 8 L12 12.6 L3.6 8 Z M3.6 12 L12 16.6 L20.4 12 " +
                   "M3.6 15.8 L12 20.4 L20.4 15.8"
        default:
            // 未知图标：渲染一个不显眼的占位点，避免布局塌陷
            return circle(12, 12, 2)
        }
    }
}
