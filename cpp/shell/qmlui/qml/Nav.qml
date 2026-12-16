// 跳转意图总线（单例）。
//
// 页面只管发意图，真正的栈操作在 AppShell 里做——这样桌面侧栏、移动底栏、
// 键盘快捷键、Android 返回键走的是同一条路径。
//
// 语义（沿用旧层已取证的换页规则，不允许改）：
//   push   压栈，位移进入（进入下一级）
//   pop    出栈，位移返回
//   go     顶层切换：不压栈、不位移，同级淡入
//   reset  清栈并落到某页（用于「回首页」）
pragma Singleton
import QtQuick

QtObject {
    id: nav

    property string currentPage: ""
    property var currentParams: ({})
    property int depth: 0
    // StackView 是否正在过渡：AppShell 维护，页面/回归可据此避免连点。
    property bool busy: false
    // 顶层页签 id，用于高亮侧栏/底栏
    property string activeTab: "home"
    // Pager 横向拖动已接管手势时为 true：卡片/页内点击处理器据此丢弃本次 release，
    // 避免横向滑动松手时误触卡片或阅读器翻页区（松手后经 callLater 解锁）。
    property bool swipeLocked: false

    signal pushRequested(string page, var params)
    signal popRequested
    signal switchRequested(string page, var params)
    signal resetRequested(string page, var params)

    function push(page, params) { nav.pushRequested(page, params || ({})) }
    function pop() { if (nav.depth > 0) nav.popRequested() }
    function go(page, params) { nav.switchRequested(page, params || ({})) }
    function reset(page, params) { nav.resetRequested(page, params || ({})) }
    function canGoBack() { return nav.depth > 0 }
}
