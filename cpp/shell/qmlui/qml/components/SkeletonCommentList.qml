// 评论卡片骨架：与评论页 AppCard 的结构一致（头部用户/等级 -> 正文 -> 关联作品 -> 操作行）。
import QtQuick
import JmUi

Column {
    id: root

    property int count: 4
    property bool withAlbum: false
    property bool withActions: true
    // 加载占位允许被容器裁剪；越界门禁不对装饰性骨架报错。
    property bool regressIgnore: true

    clip: true
    spacing: Theme.spaceSm

    Repeater {
        model: root.count

        AppCard {
            width: root.width
            height: content.implicitHeight + Theme.spaceLg * 2

            Column {
                id: content
                anchors.fill: parent
                anchors.margins: Theme.spaceLg
                spacing: Theme.spaceXs

                Row {
                    spacing: Theme.spaceSm

                    Skeleton {
                        width: Math.round(64 * Theme.fontScale)
                        height: Theme.fontCaption
                    }
                    Skeleton {
                        width: Math.round(36 * Theme.fontScale)
                        height: Theme.fontCaption
                    }
                }

                Skeleton {
                    width: content.width
                    height: Theme.fontBody
                }
                Skeleton {
                    width: Math.round(content.width * 0.65)
                    height: Theme.fontBody
                }

                Item {
                    width: parent.width
                    height: root.withAlbum ? Theme.touchMin + Theme.spaceMd : 0
                    visible: root.withAlbum

                    Skeleton {
                        id: albumIcon
                        width: Theme.fontBody + 4
                        height: width
                        radius: Theme.radiusSm
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Skeleton {
                        width: Math.round((parent.width - albumIcon.width - Theme.spaceSm) * 0.55)
                        height: Theme.fontBody
                        anchors.left: albumIcon.right
                        anchors.leftMargin: Theme.spaceSm
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }

                Item {
                    width: parent.width
                    height: root.withActions ? Theme.touchMin : 0
                    visible: root.withActions

                    Row {
                        spacing: Theme.spaceSm
                        anchors.verticalCenter: parent.verticalCenter

                        Repeater {
                            model: 2
                            delegate: Skeleton {
                                width: Math.round(Theme.touchMin * 1.6)
                                height: Theme.touchMin
                                radius: Theme.radiusMd
                            }
                        }
                    }
                }
            }
        }
    }
}
