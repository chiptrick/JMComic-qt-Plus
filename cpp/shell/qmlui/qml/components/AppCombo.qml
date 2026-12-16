// 下拉。旧层的下拉把「索引」落盘而不是数值，配置里看不到真实值；
// 这里由调用方传 model（[{label, value}]）并对外暴露 value，落盘由调用方决定。
import QtQuick
import QtQuick.Controls
import JmUi

ComboBox {
    id: control
    objectName: "appCombo"

    // [{label: "10 秒", value: 10}]
    property var options: []
    // 名字不能叫 value / valueChanged（ComboBox 已有同名信号），
    // 信号也不能叫 optionValueChanged（会与属性自带的变更信号重名）。
    property var optionValue: null

    signal valuePicked(var optionValue)

    implicitHeight: Theme.touchMin
    hoverEnabled: true
    font.pixelSize: Theme.fontBody
    font.family: Theme.fontFamily
    focusPolicy: Qt.StrongFocus

    textRole: "label"
    valueRole: "value"
    model: control.options

    onActivated: function(index) {
        var v = control.options[index] ? control.options[index].value : null
        control.optionValue = v
        control.valuePicked(v)
    }

    Component.onCompleted: {
        for (var i = 0; i < options.length; ++i) {
            if (options[i].value === optionValue) {
                currentIndex = i
                break
            }
        }
    }

    // 外部把 optionValue 改成别的值（例如 VM 刷新后回落默认值）时同步选中项：
    // 只在 Component.onCompleted 里同步的话，绑定值变了下拉还停在旧选项上。
    onOptionValueChanged: {
        for (var i = 0; i < options.length; ++i) {
            if (options[i].value === optionValue) {
                currentIndex = i
                break
            }
        }
    }

    background: Rectangle {
        radius: Theme.radiusMd
        color: control.enabled ? Theme.surface : Theme.surfaceAlt
        border.width: 1
        border.color: control.activeFocus || control.hovered ? Theme.accent : Theme.divider
        Behavior on color {
            enabled: Theme.motionEnabled
            ColorAnimation { duration: Theme.durationFast }
        }
        Behavior on border.color {
            enabled: Theme.motionEnabled
            ColorAnimation { duration: Theme.durationFast }
        }
    }

    contentItem: AppText {
        leftPadding: Theme.spaceMd
        rightPadding: Theme.spaceXl
        text: control.displayText
        color: control.enabled ? Theme.text : Theme.textFaint
    }

    indicator: AppIcon {
        name: "chevronRight"
        size: Theme.fontBody
        color: Theme.textDim
        rotation: 90
        x: control.width - width - Theme.spaceMd
        y: (control.height - height) / 2
    }

    delegate: ItemDelegate {
        width: control.width
        height: Theme.touchMin
        highlighted: control.highlightedIndex === index
        contentItem: AppText {
            text: modelData.label
            color: highlighted ? Theme.accent : Theme.text
        }
        background: Rectangle {
            color: highlighted ? Theme.surfaceHover : "transparent"
        }
    }

    popup: Popup {
        enter: AppPopupEnter {}
        exit: AppPopupExit {}
        y: control.height + Theme.spaceXs
        width: control.width
        implicitHeight: Math.min(contentItem.implicitHeight + Theme.spaceSm,
                                 Math.round(320 * Theme.fontScale))
        padding: Theme.spaceXs

        contentItem: ListView {
            clip: true
            implicitHeight: contentHeight
            model: control.popup.visible ? control.delegateModel : null
            currentIndex: control.highlightedIndex
        }

        background: Rectangle {
            radius: Theme.radiusMd
            color: Theme.overlay
            border.width: 1
            border.color: Theme.divider
        }
    }
}
