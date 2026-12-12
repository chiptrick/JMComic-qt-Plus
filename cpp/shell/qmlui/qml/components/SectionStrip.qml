// 分区栏（首页顶部的分区切换）。
//
// 旧层的自绘 SectionStrip 是不可回退项：QTabBar 在触屏上滑不动且 press/release
// 会被当成点击。这里同样自绘——可拖动滚动、点击切换、高亮跟随当前分区。
import QtQuick
import JmUi

Item {
    id: strip

    property var titles: []
    property int currentIndex: 0

    signal selected(int index)

    implicitHeight: Theme.touchMin

    Flickable {
        id: flick
        anchors.fill: parent
        contentWidth: row.implicitWidth
        flickableDirection: Flickable.HorizontalFlick
        boundsBehavior: Flickable.StopAtBounds
        clip: true

        Row {
            id: row
            height: parent.height
            spacing: Theme.spaceXs

            Repeater {
                model: strip.titles
                delegate: Item {
                    required property int index
                    required property string modelData
                    width: label.implicitWidth + Theme.spaceLg * 2
                    height: flick.height

                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: 2
                        radius: Theme.radiusMd
                        color: strip.currentIndex === index ? Theme.accentSoft : "transparent"
                        Behavior on color {
                            enabled: Theme.motionEnabled
                            ColorAnimation { duration: Theme.durationFast }
                        }
                    }

                    AppText {
                        id: label
                        anchors.centerIn: parent
                        text: modelData
                        tone: strip.currentIndex === index ? "accent" : "dim"
                        variant: strip.currentIndex === index ? "subtitle" : "body"
                    }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: strip.selected(index)
                    }
                }
            }
        }
    }

    NumberAnimation {
        id: stripScroll
        target: flick
        property: "contentX"
        duration: Theme.durationBase
        easing.type: Easing.OutCubic
    }

    // 当前分区滚进可视范围
    onCurrentIndexChanged: {
        var x = 0
        for (var i = 0; i < currentIndex && i < row.children.length; ++i)
            x += row.children[i].width + row.spacing
        var targetX = Math.max(0, Math.min(x - flick.width / 2 + 60,
                                           flick.contentWidth - flick.width))
        if (Theme.motionEnabled) {
            stripScroll.stop()
            stripScroll.to = targetX
            stripScroll.start()
        } else {
            flick.contentX = targetX
        }
    }
}
