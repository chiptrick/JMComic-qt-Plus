// 占位页面：首页（待实现为真实页面）。
import QtQuick
import JmUi

Item {
    id: page
    property var params: ({})
    property string pageId: "home"
    property string pageTitle: qsTr("首页")

    AppText {
        anchors.centerIn: parent
        text: page.pageTitle
        variant: "title"
    }
}
