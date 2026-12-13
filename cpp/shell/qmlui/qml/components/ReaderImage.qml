// 阅读器里的单页图片：未到货显示占位，缩放围绕中心。
//
// 动图：统一用 AnimatedImage —— 它是 Image 的子类，静态图只显示首帧、行为与
// Image 一致，GIF / APNG / 动画 WebP 则自动播放。这样不需要按扩展名或文件头
// 做判断（下载落盘统一是 .jpg，靠后缀判断不可靠）。
import QtQuick
import JmUi

Item {
    id: root

    property string source: ""
    property int zoom: 100

    Rectangle {
        anchors.fill: parent
        color: Theme.bgAlt
    }

    AnimatedImage {
        id: img
        objectName: "readerImage"
        anchors.centerIn: parent
        width: parent.width * root.zoom / 100
        height: parent.height * root.zoom / 100
        source: root.source !== "" ? "file:///" + root.source : ""
        fillMode: Image.PreserveAspectFit
        asynchronous: true
        cache: true
        // 页面不可见时不推进帧：离开阅读器后仍在解码动图会白白吃 CPU
        playing: root.visible
        visible: root.source !== ""
    }

    AppText {
        anchors.centerIn: parent
        text: qsTr("加载中…")
        tone: "faint"
        visible: root.source === ""
    }
}
