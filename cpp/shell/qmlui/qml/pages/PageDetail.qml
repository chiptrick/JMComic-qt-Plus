// 占位页面：作品详情（待实现为真实页面）。
import QtQuick
import JmUi

Item {
    id: page
    property var params: ({})
    property string pageId: "detail"
    property string pageTitle: qsTr("作品详情")

    AppText {
        anchors.centerIn: parent
        text: page.pageTitle
        variant: "title"
    }
}
