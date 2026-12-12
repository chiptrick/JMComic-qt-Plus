// 文本：字号与颜色只走令牌，避免页面里散落 pixelSize / color 字面量。
import QtQuick
import JmUi

Text {
    id: root

    // body | caption | subtitle | title | display
    property string variant: "body"
    // text | dim | faint | accent | danger | success | onAccent
    property string tone: "text"
    property bool wrap: false

    font.family: Theme.fontFamily
    font.pixelSize: {
        switch (variant) {
        case "caption": return Theme.fontCaption
        case "subtitle": return Theme.fontSubtitle
        case "title": return Theme.fontTitle
        case "display": return Theme.fontDisplay
        default: return Theme.fontBody
        }
    }
    color: {
        switch (tone) {
        case "dim": return Theme.textDim
        case "faint": return Theme.textFaint
        case "accent": return Theme.accent
        case "danger": return Theme.danger
        case "success": return Theme.success
        case "onAccent": return Theme.onAccent
        default: return Theme.text
        }
    }
    Behavior on color {
        enabled: Theme.motionEnabled
        ColorAnimation { duration: Theme.durationFast }
    }
    wrapMode: wrap ? Text.WordWrap : Text.NoWrap
    elide: wrap ? Text.ElideNone : Text.ElideRight
    verticalAlignment: Text.AlignVCenter
}
