// 作品卡片。属性名与模型角色名一致，GridView 会自动填充。
// 封面 source 由 C++ 模型直接给出完整 image://covers/... 串，QML 不再拼 URL
//（旧层的 percent-encode 坑就出在拼串上）。
import QtQuick
import JmUi

Item {
    id: card

    required property string id
    required property string title
    required property string metaText
    required property string coverSource
    required property int index
    // 分类（模型角色 category）。列表接口没给分类时为空串，此时不显示分类行。
    property string category: ""

    signal activated(string comicId)
    signal longPressed(string comicId, real globalX, real globalY)

    // 标题行数：0 = 隐藏，1..3 = 行数，4 = 不限（按 99 行处理）
    readonly property int titleLines: Settings.titleLines === 4 ? 99 : Settings.titleLines
    readonly property bool showCategory: Settings.showCategory && category !== ""

    implicitWidth: 160
    implicitHeight: cover.height + Theme.spaceXs
                   + (Settings.titleLines > 0 ? label.implicitHeight + Theme.spaceXs : 0)
                   + meta.implicitHeight
                   + (showCategory ? Theme.spaceXs + cat.implicitHeight : 0)

    scale: mouse.down ? 0.975 : 1
    Behavior on scale {
        enabled: Theme.motionEnabled
        NumberAnimation { duration: Theme.durationFast; easing.type: Easing.OutCubic }
    }

    Column {
        anchors.fill: parent
        spacing: Theme.spaceXs

        Rectangle {
            id: cover
            width: card.width
            height: width * 4 / 3
            radius: Theme.radiusMd
            color: Theme.surfaceAlt
            clip: true

            Image {
                anchors.fill: parent
                source: card.coverSource
                fillMode: Image.PreserveAspectCrop
                asynchronous: true
                sourceSize.width: card.width
                sourceSize.height: card.height
            }

            Rectangle {
                anchors.fill: parent
                color: Theme.withAlpha(Theme.text, 0.06)
                opacity: mouse.containsMouse || mouse.down ? 1 : 0
                Behavior on opacity {
                    enabled: Theme.motionEnabled
                    NumberAnimation { duration: Theme.durationFast }
                }
            }
        }

        AppText {
            id: label
            width: parent.width
            text: card.title
            visible: Settings.titleLines > 0
            maximumLineCount: card.titleLines
            wrapMode: Text.WordWrap
            elide: Text.ElideRight
            font.pixelSize: Theme.fontCaption
        }

        AppText {
            id: meta
            width: parent.width
            text: card.metaText
            variant: "caption"
            tone: "dim"
            visible: card.metaText !== ""
        }

        AppText {
            id: cat
            width: parent.width
            text: card.category
            variant: "caption"
            tone: "accent"
            visible: card.showCategory
            font.pixelSize: Math.round(Settings.categorySize * Theme.fontScale)
        }
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        onClicked: {
            // 横向滑分区时松手的 release 不要被当成卡片点击
            if (!Nav.swipeLocked)
                card.activated(card.id)
        }
        onPressAndHold: function(mouse) {
            if (Nav.swipeLocked)
                return
            var g = card.mapToGlobal(mouse.x, mouse.y)
            card.longPressed(card.id, g.x, g.y)
        }
    }
}
