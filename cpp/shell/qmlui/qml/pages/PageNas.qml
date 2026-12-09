// 占位页面：网络存储（待实现为真实页面）。
import QtQuick
import JmUi

Item {
    id: page
    property var params: ({})
    property string pageId: "nas"
    property string pageTitle: qsTr("网络存储")

    AppText {
        anchors.centerIn: parent
        text: page.pageTitle
        variant: "title"
    }
}
