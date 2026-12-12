// Toast 管理（单例）：全应用唯一的一条消息通道。
//
// 用 ListModel 按 id 增量 append/remove：已有 Toast 的 delegate 与计时器不会
// 因为新增/关闭一条而被整体重建，剩余停留时间保持不变。
pragma Singleton
import QtQuick

QtObject {
    id: root

    property ListModel model: ListModel {}
    // 操作回调不能塞进 ListModel（QVariant 不保存 JS 函数），按 id 单独存。
    property var actions: ({})

    readonly property ListModel list: model

    function show(text, opts) {
        var o = opts || {}
        var id = Date.now() + Math.floor(Math.random() * 1000)
        if (o.onAction)
            root.actions[id] = o.onAction
        model.append({
            id: id,
            text: text,
            tone: o.tone || "text",          // text | danger | success
            actionText: o.actionText || "",
            duration: o.duration !== undefined ? o.duration : 3200
        })
        return id
    }

    function has(id) {
        for (var i = 0; i < model.count; ++i) {
            if (String(model.get(i).id) === String(id))
                return true
        }
        return false
    }

    function dismiss(id) {
        for (var i = 0; i < model.count; ++i) {
            if (String(model.get(i).id) === String(id)) {
                model.remove(i)
                break
            }
        }
        if (root.actions[id] !== undefined)
            delete root.actions[id]
    }

    function clear() {
        while (model.count > 0)
            model.remove(0)
        root.actions = ({})
    }

    function invokeAction(id) {
        var fn = root.actions[id]
        if (typeof fn === "function")
            fn()
    }
}
