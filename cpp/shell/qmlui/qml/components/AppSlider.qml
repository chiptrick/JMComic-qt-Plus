// 数值设置：滑块 + 可直接键入的输入框 + 单位。
// 旧层的滑块配的是只读 QLabel（无法键入），范围只写在描述文案里，
// 而且下拉存的是索引而不是数值——配置文件里看不到真实值。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: root

    property real value: 0
    property real from: 0
    property real to: 100
    property real stepSize: 1
    property string unit: ""
    property bool editable: true
    property int decimals: 0

    signal edited(real value)

    implicitWidth: 280
    implicitHeight: Theme.touchMin

    function _format(v) {
        return decimals > 0 ? Number(v).toFixed(decimals) : String(Math.round(v))
    }

    function _commit(text) {
        var v = parseFloat(text)
        if (isNaN(v))
            return
        v = Math.min(to, Math.max(from, v))
        if (v !== root.value) {
            root.value = v
            root.edited(v)
        }
        field.text = _format(root.value)
    }

    Row {
        anchors.fill: parent
        spacing: Theme.spaceSm

        Slider {
            id: slider
            width: parent.width - fieldRow.implicitWidth - Theme.spaceSm
            height: parent.height
            from: root.from
            to: root.to
            stepSize: root.stepSize
            value: root.value
            enabled: root.editable
            focusPolicy: Qt.StrongFocus
            onMoved: {
                root.value = value
                field.text = root._format(value)
                root.edited(value)
            }

            background: Rectangle {
                x: slider.leftPadding
                y: slider.height / 2 - height / 2
                width: slider.availableWidth
                height: Math.max(2, Math.round(4 * Theme.fontScale))
                radius: height / 2
                color: Theme.dividerStrong

                Rectangle {
                    width: slider.visualPosition * parent.width
                    height: parent.height
                    radius: parent.radius
                    color: Theme.accent
                }
            }

            handle: Rectangle {
                x: slider.leftPadding + slider.visualPosition * (slider.availableWidth - width)
                y: slider.height / 2 - height / 2
                width: Math.round(20 * Theme.fontScale)
                height: width
                radius: width / 2
                color: Theme.surface
                border.width: 2
                border.color: Theme.accent
            }
        }

        Row {
            id: fieldRow
            height: parent.height
            spacing: Theme.spaceXs
            anchors.verticalCenter: parent.verticalCenter

            TextField {
                id: field
                Accessible.name: qsTr("当前数值")
                width: Math.max(Math.round(64 * Theme.fontScale), implicitWidth)
                height: Theme.touchMin - 8
                anchors.verticalCenter: parent.verticalCenter
                text: root._format(root.value)
                readOnly: !root.editable
                horizontalAlignment: Text.AlignHCenter
                selectByMouse: true
                color: Theme.text
                font.pixelSize: Theme.fontBody
                font.family: Theme.fontFamily
                background: Rectangle {
                    radius: Theme.radiusSm
                    color: Theme.surface
                    border.width: 1
                    border.color: field.activeFocus ? Theme.accent : Theme.divider
                }
                onAccepted: root._commit(text)
                onEditingFinished: root._commit(text)
            }

            AppText {
                text: root.unit
                variant: "caption"
                tone: "dim"
                visible: root.unit !== ""
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }
}
