// 阅读器里的单页图片：未到货显示占位，缩放围绕中心。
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

    Image {
        id: img
        anchors.centerIn: parent
        width: parent.width * root.zoom / 100
        height: parent.height * root.zoom / 100
        source: root.source !== "" ? "file:///" + root.source : ""
        fillMode: Image.PreserveAspectFit
        asynchronous: true
        cache: true
        visible: root.source !== ""
    }

    AppText {
        anchors.centerIn: parent
        text: qsTr("加载中…")
        tone: "faint"
        visible: root.source === ""
    }
}
