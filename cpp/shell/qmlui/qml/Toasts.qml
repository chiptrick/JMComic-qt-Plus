// Toast 管理（单例）：全应用唯一的一条消息通道。
//
// 旧层 Toast 是单例式「新 Toast 顶掉旧的」，且没有关闭按钮、没有撤销、没有操作按钮。
// 这里支持队列、主动关闭与一个可选操作按钮（用于「撤销」）。
pragma Singleton
import QtQuick
import JmUi

QtObject {
    id: root

    property var items: []

    signal changed

    function show(text, opts) {
        var o = opts || {}
        var item = {
            id: Date.now() + Math.floor(Math.random() * 1000),
            text: text,
            tone: o.tone || "text",          // text | danger | success
            actionText: o.actionText || "",
            onAction: o.onAction || null,
            duration: o.duration !== undefined ? o.duration : 3200
        }
        root.items = root.items.concat([item])
        root.changed()
        return item.id
    }

    function dismiss(id) {
        root.items = root.items.filter(function(i) { return i.id !== id })
        root.changed()
    }

    function clear() {
        root.items = []
        root.changed()
    }
}
