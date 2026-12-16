// 应用外壳：导航 + 页面栈 + 全局顶栏 + 桌面侧栏 / 移动底栏。
//
// 信息架构（相对旧层 17 个侧栏项收敛为 4 个顶层页签）：
//   home 首页 / category 分类与排行 / library 书架（收藏·本地·历史）
//   me 我的（下载队列·批量下载·账号·设置·超分·代理·网络存储·帮助·关于）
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

    // ------------------------------------------------------------ 过渡风格
    // 换页不再所有页面一律横滑：按**目标页的样式**选动效，页面自己的性格才立得住。
    //   slide —— 列表下钻（详情 / 评论 / 搜索）：横向位移，沿用已取证的行为
    //   sheet —— 「我的」下的设置类子页：自下而上浮起，底下的页面同时后退变暗
    //   fade  —— 沉浸式页面（阅读器）：整页淡入 + 轻微放大，不位移
    readonly property var pageMotion: ({
        "reader": "fade",
        "settings": "sheet", "proxy": "sheet", "sr": "sheet",
        "downloads": "sheet", "account": "sheet", "help": "sheet", "about": "sheet",
        "nas": "sheet"
    })
    // push / pop 进入用：目标页的风格
    property string enterStyle: "slide"
    // pop 退出用：被弹出的那一页的风格（退出必须与它进来时对称）
    property string leaveStyle: "slide"

    function motionOf(page) {
        return pageMotion[page] !== undefined ? pageMotion[page] : "slide"
    }

    readonly property var tabs: [
        { id: "home", title: qsTr("首页"), icon: "home" },
        { id: "category", title: qsTr("分类"), icon: "grid" },
        { id: "library", title: qsTr("书架"), icon: "heart" },
        { id: "me", title: qsTr("我的"), icon: "user" }
    ]

    // ------------------------------------------------------------ 页面注册表
    Item {
        id: registry
        // 注册表必须声明式绑定：StackView.initialItem 在组件完成之前就求值，
        // 而 Component.onCompleted 要到之后才执行。此前 map 在 onCompleted 里才
        // 赋值，initialItem 首次求值为 undefined，且 var 属性赋值不会让绑定重新
        // 求值，结果是正常启动时栈为空、首页永不创建（只有 --page/--regress
        // 这类主动导航过的路径才掩盖了它）。
        readonly property var map: ({
            "home": cHome, "category": cCategory, "library": cLibrary,
            "downloads": cDownloads, "me": cMe, "search": cSearch,
            "detail": cDetail, "reader": cReader, "settings": cSettings,
            "proxy": cProxy, "sr": cSr,
            "account": cAccount,
            "help": cHelp, "about": cAbout, "nas": cNas, "comments": cComments,
            "myComments": cMyComments, "allComments": cAllComments,
            "subComments": cSubComments
        })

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
        Component { id: cAccount; PageAccount {} }
        Component { id: cHelp; PageHelp {} }
        Component { id: cAbout; PageAbout {} }
        Component { id: cNas; PageNas {} }
        Component { id: cComments; PageComments {} }
        Component { id: cMyComments; PageMyComments {} }
        Component { id: cAllComments; PageAllComments {} }
        Component { id: cSubComments; PageSubComments {} }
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
        case "downloads":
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
        shell.enterStyle = motionOf(t.page)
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

    // 打开搜索：若当前已在搜索页，不重复压栈（否则会出现一层套一层的搜索页，
    // 返回键像是在搜索页里出不去），而是把当前搜索页复位为初始态。
    function openSearch(params) {
        var p = params || ({ autoFocus: true })
        var item = stack.currentItem
        if (item && item.pageId === "search") {
            if (p.keyword && item.startKeywordSearch)
                item.startKeywordSearch(p.keyword)
            else if (item.resetSearchPage)
                item.resetSearchPage()
            return
        }
        Nav.push("search", p)
    }

    function popPage() {
        if (stack.busy || stack.depth <= 1)
            return
        rememberFocus()
        // 退场必须与进场对称：按**被弹出的这一页**的风格收回去，
        // 否则「浮起来的抽屉」会被横滑收走，「淡入的阅读器」会被横滑推出。
        var cur = stack.currentItem
        shell.leaveStyle = motionOf(cur && cur.pageId ? cur.pageId : "")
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

            // 四条过渡各自只动一条属性会"风格写死"；这里统一把 x / y / opacity / scale
            // 都挂上，由 shell.enterStyle / leaveStyle 决定哪一条真正产生位移，
            // 其余的 from == to，等于空跑（时长一致，busy 语义不变）。
            pushEnter: Transition {
                enabled: Theme.motionEnabled
                NumberAnimation { property: "x"; from: shell.enterStyle === "slide" ? stack.width : 0; to: 0
                                  duration: Theme.durationBase; easing.type: Easing.OutCubic }
                NumberAnimation { property: "y"; from: shell.enterStyle === "sheet" ? stack.height : 0; to: 0
                                  duration: Theme.durationBase; easing.type: Easing.OutCubic }
                NumberAnimation { property: "opacity"; from: shell.enterStyle === "fade" ? 0 : 1; to: 1
                                  duration: Theme.durationBase; easing.type: Easing.OutCubic }
                NumberAnimation { property: "scale"; from: shell.enterStyle === "fade" ? 0.96 : 1; to: 1
                                  duration: Theme.durationBase; easing.type: Easing.OutCubic }
            }
            pushExit: Transition {
                enabled: Theme.motionEnabled
                NumberAnimation { property: "x"; from: 0; to: shell.enterStyle === "slide" ? -stack.width * 0.25 : 0
                                  duration: Theme.durationBase; easing.type: Easing.OutCubic }
                NumberAnimation { property: "opacity"; from: 1
                                  to: shell.enterStyle === "fade" ? 0 : (shell.enterStyle === "sheet" ? 0.5 : 1)
                                  duration: Theme.durationBase; easing.type: Easing.OutCubic }
                NumberAnimation { property: "scale"; from: 1; to: shell.enterStyle === "sheet" ? 0.96 : 1
                                  duration: Theme.durationBase; easing.type: Easing.OutCubic }
            }
            popEnter: Transition {
                enabled: Theme.motionEnabled
                NumberAnimation { property: "x"; from: shell.leaveStyle === "slide" ? -stack.width * 0.25 : 0; to: 0
                                  duration: Theme.durationBase; easing.type: Easing.OutCubic }
                NumberAnimation { property: "opacity"; from: shell.leaveStyle === "fade" ? 0
                                                                     : (shell.leaveStyle === "sheet" ? 0.5 : 1)
                                  to: 1
                                  duration: Theme.durationBase; easing.type: Easing.OutCubic }
                NumberAnimation { property: "scale"; from: shell.leaveStyle === "sheet" ? 0.96 : 1; to: 1
                                  duration: Theme.durationBase; easing.type: Easing.OutCubic }
            }
            popExit: Transition {
                enabled: Theme.motionEnabled
                NumberAnimation { property: "x"; from: 0; to: shell.leaveStyle === "slide" ? stack.width : 0
                                  duration: Theme.durationBase; easing.type: Easing.OutCubic }
                NumberAnimation { property: "y"; from: 0; to: shell.leaveStyle === "sheet" ? stack.height : 0
                                  duration: Theme.durationBase; easing.type: Easing.OutCubic }
                NumberAnimation { property: "opacity"; from: 1; to: shell.leaveStyle === "fade" ? 0 : 1
                                  duration: Theme.durationBase; easing.type: Easing.OutCubic }
                NumberAnimation { property: "scale"; from: 1; to: shell.leaveStyle === "fade" ? 0.96 : 1
                                  duration: Theme.durationBase; easing.type: Easing.OutCubic }
            }

            onWidthChanged: if (busy && currentItem) {
                currentItem.x = 0
                currentItem.y = 0
                currentItem.scale = 1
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
            // 顶层页签是同级切换：不位移只淡入（沿用旧层已取证的行为），
            // 但补上缓动——原来缺 easing.type 是线性，和全站的 OutCubic 不是一套。
            replaceEnter: Transition {
                enabled: Theme.motionEnabled
                NumberAnimation { property: "opacity"; from: 0; to: 1
                                  duration: Theme.durationBase; easing.type: Easing.OutCubic }
            }
            replaceExit: Transition {
                enabled: Theme.motionEnabled
                NumberAnimation { property: "opacity"; from: 1; to: 0
                                  duration: Theme.durationBase; easing.type: Easing.OutCubic }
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
                    onClicked: shell.openSearch({ autoFocus: true })
                }
            }
        }
    }

    // ------------------------------------------------------------ 桌面侧栏
    Rectangle {
        id: rail
        width: shell.compact ? 0 : Math.round(76 * Theme.fontScale)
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
                    width: Math.round(64 * Theme.fontScale)
                    height: Math.round(56 * Theme.fontScale)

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
            shell.openSearch({ autoFocus: true })
            event.accepted = true
        }
    }

    Component.onCompleted: {
        syncNav()
        forceActiveFocus()
    }
}

