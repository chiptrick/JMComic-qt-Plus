// 关于：版本、更新检查、构建信息。
import QtQuick
import JmUi

Item {
    id: page

    property var params: ({})
    property string pageId: "about"
    property string pageTitle: qsTr("关于")

    Flickable {
        anchors.fill: parent
        contentHeight: body.implicitHeight + Theme.spaceXxl
        clip: true

        Column {
            id: body
            width: parent.width
            padding: Theme.spaceMd
            spacing: Theme.spaceMd

            AppCard {
                width: parent.width
                height: head.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: head
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceXs

                    AppText { text: qsTr("JMComic"); variant: "title" }
                    AppText {
                        text: qsTr("版本 %1 · QML 页面层").arg(About.version)
                        tone: "dim"
                    }
                }
            }

            AppCard {
                width: parent.width
                height: update.implicitHeight + Theme.spaceLg * 2

                Column {
                    id: update
                    anchors.fill: parent
                    anchors.margins: Theme.spaceLg
                    spacing: Theme.spaceSm

                    AppText {
                        text: About.hasUpdate
                              ? qsTr("发现新版本 %1").arg(About.newVersion)
                              : qsTr("检查更新")
                        variant: "subtitle"
                    }

                    AppText {
                        text: About.error
                        tone: "danger"
                        wrap: true
                        width: parent.width
                        visible: About.error !== ""
                    }

                    AppText {
                        text: About.changelog
                        tone: "dim"
                        wrap: true
                        width: parent.width
                        visible: About.changelog !== ""
                    }

                    AppButton {
                        text: About.checking ? qsTr("检查中…") : qsTr("检查更新")
                        busy: About.checking
                        onClicked: About.checkUpdate()
                    }
                }
            }
        }
    }
}
