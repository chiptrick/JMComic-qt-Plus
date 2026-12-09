// 占位页面：评论（待实现为真实页面）。
import QtQuick
import JmUi

Item {
    id: page
    property var params: ({})
    property string pageId: "comments"
    property string pageTitle: qsTr("评论")

    AppText {
        anchors.centerIn: parent
        text: page.pageTitle
        variant: "title"
    }
}
