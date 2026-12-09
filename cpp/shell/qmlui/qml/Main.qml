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

    AppShell {
        anchors.fill: parent
    }
}
