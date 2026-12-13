// 应用外壳：导航 + 页面栈 + 全局顶栏 + 桌面侧栏 / 移动底栏。
//
// 信息架构（相对旧层 17 个侧栏项收敛为 5 个顶层页签）：
//   home 首页 / category 分类与排行 / library 书架（收藏·本地·历史）
//   downloads 下载 / me 我的（账号·设置·超分·代理·网络存储·帮助·关于）
// 搜索是全局入口（顶栏 + 快捷键），不再是与首页并列的侧栏项。
//
// 换页语义沿用旧层已取证的行为：push/pop 位移，同级切换不位移只淡入。
import QtQuick
import QtQuick.Controls
import JmUi

Item {
    id: shell

    readonly property bool compact: width < 900
    // 窄屏（<600dp）：页面自己据此切单列布局
    readonly property bool narrow: width < 600
    // 根页「再按一次返回键退出」的时间戳
    property double lastBackAt: 0
    // 每个页面最近一次获得焦点的控件；pop 回去时优先恢复它。
    property var focusMemory: ({})
    // 过渡中再次切换顶层页签：记下最后一次意图，等过渡结束再执行。
    property var pendingSwitch: null

    readonly property var tabs: [
        { id: "home", title: qsTr("首页"), icon: "home" },
        { id: "category", title: qsTr("分类"), icon: "grid" },
        { id: "library", title: qsTr("书架"), icon: "heart" },
        { id: "downloads", title: qsTr("下载"), icon: "download" },
        { id: "me", title: qsTr("我的"), icon: "user" }
    ]

    // ------------------------------------------------------------ 页面注册表
    Item {
        id: registry
        property var map: ({})

        Component { id: cHome; PageHome {} }
        Component { id: cCategory; PageCategory {} }
        Component { id: cLibrary; PageLibrary {} }
        Component { id: cDownloads; PageDownloads {} }
        Component { id: cMe; PageMe {} }
        Component { id: cSearch; PageSearch {} }
        Component { id: cDetail; PageDetail {} }
        Component { id: cReader; PageReader {} }
        Component { id: cSettings; PageSettings {} }
        Component { id: cProxy; PageProxy {} }
        Component { id: cSr; PageSr {} }
        Component { id: cBatchSr; PageBatchSr {} }
        Component { id: cBatchAdd; PageBatchAdd {} }
        Component { id: cAccount; PageAccount {} }
        Component { id: cHelp; PageHelp {} }
        Component { id: cAbout; PageAbout {} }
        Component { id: cNas; PageNas {} }
        Component { id: cComments; PageComments {} }
        Component { id: cMyComments; PageMyComments {} }
        Component { id: cAllComments; PageAllComments {} }
        Component { id: cSubComments; PageSubComments {} }

        Component.onCompleted: map = {
            "home": cHome, "category": cCategory, "library": cLibrary,
            "downloads": cDownloads, "me": cMe, "search": cSearch,
            "detail": cDetail, "reader": cReader, "settings": cSettings,
            "proxy": cProxy, "sr": cSr, "batchSr": cBatchSr, "batchAdd": cBatchAdd,
            "account": cAccount,
            "help": cHelp, "about": cAbout, "nas": cNas, "comments": cComments,
            "myComments": cMyComments, "allComments": cAllComments,
            "subComments": cSubComments
        }
    }

    function componentFor(page) {
        return registry.map[page] || registry.map["home"]
    }

    function pageIds() {
        return Object.keys(registry.map)
    }

    // 回归门禁要遍历当前页的项树查右溢出
    function currentPageItem() {
        return stack.currentItem
    }

    function tabOf(page) {
        for (var i = 0; i < tabs.length; ++i) {
            if (tabs[i].id === page)
                return page
        }
        // 二级页面归属到它的顶层页签，保持侧栏/底栏高亮不丢
        switch (page) {
        case "detail":
        case "comments":
        case "myComments":
        case "reader":
            return "home"
        case "allComments":
            return "me"
        case "proxy":
        case "sr":
        case "batchSr":
        case "batchAdd":
        case "account":
        case "help":
        case "about":
        case "nas":
        case "settings":
            return "me"
        default:
            return Nav.activeTab
        }
    }

    function syncNav() {
        Nav.depth = stack.depth - 1
        var item = stack.currentItem
        Nav.currentPage = item && item.pageId ? item.pageId : ""
        Nav.currentParams = item && item.params ? item.params : ({})
        Nav.activeTab = tabOf(Nav.currentPage)
    }

    // 未知 pageId 不能只回落组件却把请求值写进 pageId：否则会出现
    // “home 的内容 + Nav.currentPage=不存在的 id”（D9）。
    function normalizeTarget(page, params) {
        if (registry.map[page] !== undefined)
            return { page: page, params: params || ({}) }
        console.warn("AppShell: unknown page '" + page + "', falling back to home")
        return { page: "home", params: ({}) }
    }

    function rememberFocus() {
        var item = stack.currentItem
        if (!item || !item.pageId)
            return
        var af = shell.Window.activeFocusItem
        if (af)
            focusMemory[item.pageId] = af
    }

    function restoreFocus() {
        var item = stack.currentItem
        if (!item)
            return
        // 页面自己在 Component.onCompleted 里已经聚焦了输入框时，不要抢走。
        var p = shell.Window.activeFocusItem
        while (p) {
            if (p === item)
                return
            p = p.parent
        }
        var saved = focusMemory[item.pageId]
        if (saved) {
            try {
                if (saved.visible) {
                    saved.forceActiveFocus()
                    return
                }
            } catch (e) {
                // 上次页面实例已销毁：回落到页面根。
            }
        }
        item.focus = true
        item.forceActiveFocus()
    }

    function pushPage(page, params) {
        if (stack.busy)
            return
        rememberFocus()
        var t = normalizeTarget(page, params)
        stack.push(componentFor(t.page), { params: t.params, pageId: t.page })
        syncNav()
    }

    function switchTab(page, params) {
        if (stack.busy) {
            pendingSwitch = { page: page, params: params || ({}) }
            return
        }
        rememberFocus()
        // 顶层切换不压栈：先把栈清到根，再同级淡入
        var t = normalizeTarget(page, params)
        while (stack.depth > 1)
            stack.pop(null, StackView.Immediate)
        stack.replace(componentFor(t.page), { params: t.params, pageId: t.page })
        syncNav()
    }

    // reset 明确保持「瞬切」语义（启动/回首页/测试用），不与 push/pop 的位移混用。
    function resetTo(page, params) {
        if (stack.busy)
            return
        rememberFocus()
        var t = normalizeTarget(page, params)
        while (stack.depth > 1)
            stack.pop(null, StackView.Immediate)
        stack.replace(componentFor(t.page), { params: t.params, pageId: t.page },
                      StackView.Immediate)
        syncNav()
    }

    function popPage() {
        if (stack.busy || stack.depth <= 1)
            return
        rememberFocus()
        stack.pop()
        syncNav()
    }

    // ------------------------------------------------------------ 返回键层级
    // 找出当前页里所有打开着的弹层（确认框 / 下载面板…）。Popup 不是 QQuickItem
    // 子项，但会作为 QObject 进入父 Item 的 data 列表，所以遍历 data 而不是 children。
    function openDialogs(item, depth) {
        var out = []
        if (!item || depth > 6)
            return out
        var d = item.data
        if (!d)
            return out
        for (var i = 0; i < d.length; ++i) {
            var c = d[i]
            if (!c || c === item)
                continue
            // 弹层判据：可见 + 有 close() + 是模态框或确认框。
            // 只认 visible/close 的话，普通 Item 也可能被误判成弹层。
            if (c.visible !== undefined && c.close !== undefined
                    && (c.modal !== undefined || c.confirmText !== undefined)) {
                if (c.visible)
                    out.push(c)
                continue
            }
            if (c.children !== undefined)
                out = out.concat(shell.openDialogs(c, depth + 1))
        }
        return out
    }

    // 返回键的三层：先关弹层 → 再退页面 → 根页 2 秒内再按一次才退出。
    // Android 上误触返回键直接退出应用是用户最常抱怨的一点。
    function handleBack() {
        var dlgs = shell.openDialogs(stack.currentItem, 0)
        if (dlgs.length > 0) {
            dlgs[dlgs.length - 1].close()
            return
        }
        if (Nav.canGoBack()) {
            Nav.pop()
            return
        }
        var now = Date.now()
        if (shell.lastBackAt > 0 && now - shell.lastBackAt < 2000) {
            Qt.quit()
            return
        }
        shell.lastBackAt = now
        Toasts.show(qsTr("再按一次返回键退出"), { tone: "text" })
    }

    Connections {
        target: Nav
        function onPushRequested(page, params) { shell.pushPage(page, params) }
        function onPopRequested() { shell.popPage() }
        function onSwitchRequested(page, params) { shell.switchTab(page, params) }
        function onResetRequested(page, params) { shell.resetTo(page, params) }
    }

    // ------------------------------------------------------------ 布局
    Item {
        id: content
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.left: shell.compact ? parent.left : rail.right
        anchors.right: parent.right

        StackView {
            id: stack
            anchors.top: topBar.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            clip: true
            initialItem: registry.map["home"]

            pushEnter: Transition {
                enabled: Theme.motionEnabled
                NumberAnimation { property: "x"; from: stack.width; to: 0
                                  duration: Theme.durationBase; easing.type: Easing.OutCubic }
            }
            pushExit: Transition {
                enabled: Theme.motionEnabled
                NumberAnimation { property: "x"; from: 0; to: -stack.width * 0.25
                                  duration: Theme.durationBase; easing.type: Easing.OutCubic }
            }
            popEnter: Transition {
                enabled: Theme.motionEnabled
                NumberAnimation { property: "x"; from: -stack.width * 0.25; to: 0
                                  duration: Theme.durationBase; easing.type: Easing.OutCubic }
            }
            popExit: Transition {
                enabled: Theme.motionEnabled
                NumberAnimation { property: "x"; from: 0; to: stack.width
                                  duration: Theme.durationBase; easing.type: Easing.OutCubic }
            }

            onWidthChanged: if (busy && currentItem) {
                currentItem.x = 0
                currentItem.opacity = 1
            }
            onHeightChanged: if (busy && currentItem) currentItem.y = 0

            onBusyChanged: {
                Nav.busy = busy
                if (!busy && shell.pendingSwitch) {
                    var p = shell.pendingSwitch
                    shell.pendingSwitch = null
                    shell.switchTab(p.page, p.params)
                }
            }
            onCurrentItemChanged: {
                syncNav()
                Qt.callLater(restoreFocus)
            }
            replaceEnter: Transition {
                enabled: Theme.motionEnabled
                NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.durationBase }
            }
            replaceExit: Transition {
                enabled: Theme.motionEnabled
                NumberAnimation { property: "opacity"; from: 1; to: 0; duration: Theme.durationBase }
            }
        }

        // -------------------------------------------------------- 顶栏
        Rectangle {
            id: topBar
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            height: Theme.touchMin + Theme.spaceSm
            color: Theme.bg

            Row {
                anchors.left: parent.left
                anchors.leftMargin: Theme.spaceSm
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.spaceXs

                AppIconButton {
                    iconName: "back"
                    accessibleName: qsTr("返回")
                    visible: stack.depth > 1
                    onClicked: Nav.pop()
                }

                AppText {
                    id: titleLabel
                    variant: "subtitle"
                    anchors.verticalCenter: parent.verticalCenter
                    text: {
                        var item = stack.currentItem
                        return item && item.pageTitle ? item.pageTitle : qsTr("JMComic")
                    }
                }
            }

            Row {
                anchors.right: parent.right
                anchors.rightMargin: Theme.spaceSm
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.spaceXs

                AppIconButton {
                    iconName: "search"
                    accessibleName: qsTr("搜索")
                    onClicked: Nav.push("search", { autoFocus: true })
                }
            }
        }
    }

    // ------------------------------------------------------------ 桌面侧栏
    Rectangle {
        id: rail
        width: shell.compact ? 0 : 76
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        color: Theme.bgAlt
        visible: !shell.compact
        Behavior on width {
            enabled: Theme.motionEnabled
            NumberAnimation { duration: Theme.durationBase; easing.type: Easing.OutCubic }
        }

        Column {
            anchors.top: parent.top
            anchors.topMargin: Theme.spaceLg
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: Theme.spaceSm

            Repeater {
                model: shell.tabs
                delegate: Item {
                    required property var modelData
                    width: 64
                    height: 56

                    Rectangle {
                        anchors.fill: parent
                        radius: Theme.radiusMd
                        color: Nav.activeTab === modelData.id ? Theme.accentSoft : "transparent"
        Behavior on color {
            enabled: Theme.motionEnabled
            ColorAnimation { duration: Theme.durationFast }
        }
                    }

                    Column {
                        anchors.centerIn: parent
                        spacing: 2

                        AppIcon {
                            name: modelData.icon
                            size: Theme.fontBody + 6
                            color: Nav.activeTab === modelData.id ? Theme.accent : Theme.textDim
                            anchors.horizontalCenter: parent.horizontalCenter
                        }

                        AppText {
                            text: modelData.title
                            variant: "caption"
                            tone: Nav.activeTab === modelData.id ? "accent" : "dim"
                            anchors.horizontalCenter: parent.horizontalCenter
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: Nav.go(modelData.id)
                    }
                }
            }
        }
    }

    // ------------------------------------------------------------ 移动底栏
    Rectangle {
        id: bottomBar
        height: shell.compact ? Theme.touchMin + Theme.spaceSm : 0
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        color: Theme.bgAlt
        visible: shell.compact
        Behavior on height {
            enabled: Theme.motionEnabled
            NumberAnimation { duration: Theme.durationBase; easing.type: Easing.OutCubic }
        }

        Row {
            anchors.fill: parent
            anchors.margins: Theme.spaceXs

            Repeater {
                model: shell.tabs
                delegate: Item {
                    required property var modelData
                    width: (bottomBar.width - Theme.spaceXs * 2) / shell.tabs.length
                    height: parent.height

                    Column {
                        anchors.centerIn: parent
                        spacing: 2

                        AppIcon {
                            name: modelData.icon
                            size: Theme.fontBody + 4
                            color: Nav.activeTab === modelData.id ? Theme.accent : Theme.textDim
                            anchors.horizontalCenter: parent.horizontalCenter
                        }

                        AppText {
                            text: modelData.title
                            variant: "caption"
                            tone: Nav.activeTab === modelData.id ? "accent" : "dim"
                            anchors.horizontalCenter: parent.horizontalCenter
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: Nav.go(modelData.id)
                    }
                }
            }
        }
    }

    ToastHost {
        anchors.fill: parent
    }

    // ------------------------------------------------------------ 键盘 / 返回键
    focus: true
    Keys.onPressed: function(event) {
        if (event.key === Qt.Key_Escape || event.key === Qt.Key_Back) {
            shell.handleBack()
            event.accepted = true
        } else if ((event.key === Qt.Key_F && (event.modifiers & Qt.ControlModifier))
                   || event.key === Qt.Key_Slash) {
            Nav.push("search", { autoFocus: true })
            event.accepted = true
        }
    }

    Component.onCompleted: {
        syncNav()
        forceActiveFocus()
    }
}
