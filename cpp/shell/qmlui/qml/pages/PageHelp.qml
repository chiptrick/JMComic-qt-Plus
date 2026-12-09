// 占位页面：帮助（待实现为真实页面）。
import QtQuick
import JmUi

Item {
    id: page
    property var params: ({})
    property string pageId: "help"
    property string pageTitle: qsTr("帮助")

    AppText {
        anchors.centerIn: parent
        text: page.pageTitle
        variant: "title"
    }
}
