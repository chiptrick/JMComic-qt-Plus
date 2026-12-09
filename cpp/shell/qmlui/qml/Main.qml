import QtQuick
import QtQuick.Controls
import JmUi

ApplicationWindow {
    id: root
    width: 1280
    height: 800
    visible: true
    title: qsTr("JMComic")
    color: Theme.bg

    Label {
        anchors.centerIn: parent
        text: "QML 页面层骨架"
        color: Theme.text
        font.pixelSize: Theme.fontTitle
    }
}
