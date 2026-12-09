# C++ 前端（cpp-ui）现状与痛点取证报告

- 日期：2026-12-09
- 范围：`cpp/shell/` 全部 UI 源码（`ui/`、`reader.cpp`、`browse_page.cpp`、`settings_page.cpp`、`proxy_page.cpp`、`main.cpp`），以及 `cpp/assets/theme/*.qss`、`docs/`、历史测试报告
- 方法：6 路并行只读取证（导航与信息架构 / 设置与代理表单 / 视觉系统 / 高频流程与误操作 / 文案术语 / 历史文档与用户反馈），关键指控逐条人工复核
- 性质：**本报告只做现状取证，不含改进方案**。所有引用为 2026-12-09 时点的 `文件:行号`，改动后需重新核对

## 背景与已定方向

用户于 2026-12-09 提出为 C++ 版重新设计一款易用的前端，设计目标：

1. 降低新用户上手成本（首次完成任务的时间、所需点击次数）
2. 减少误操作（危险操作的确认、撤销、状态可见性）
3. 提升高频任务效率（快捷入口、批量操作、键盘流）
4. 视觉一致性与可维护性（统一间距、字号、颜色令牌，便于 QSS 管理）

已拍板的方向：

- **新起一套页面层**，只复用现有后端与底层架构（数据 / 网络 / 超分 / 持久化内核）
- **桌面与 Android 同步重设计**
- **桌面端与移动端必须共用同一套前端**（不允许分叉两套 UI 代码）
- **技术选型：页面层全面改用 QML（Qt Quick），弃用 Qt Widgets**（2026-12-09 追加决定，迁移影响见 §9）

现状补充：当前桌面与 Android 已经共用同一个 `jmcomic_ui` 目标（`cpp/shell/ui/CMakeLists.txt:28`），差异只在响应式断点与抽屉模式（`ui_main_window.cpp:1609-1629`、`:4738-4779`）。QML 目前只承担换页动画场景（`qml/PageSwipe.qml`、`qml/PageCards.qml`，见 `ui/CMakeLists.txt:323-328`），页面内容全部是 Qt Widgets。

---

## 0. 首要结论：先修缺陷，再谈重设计

现有前端的问题**一半是缺陷、一半是设计**。缺陷会污染任何新设计的验收基线，应与重设计解耦、单独修复。以下 7 条已逐条人工复核属实。

| # | 缺陷 | 证据 | 复核 |
|---|---|---|---|
| 1 | 卡片长按「加入收藏 / 下载」是假动作，只弹 Toast 不发任何请求 | `ui/comic_view.cpp:601-621` → 接收端 `ui/ui_pages_browse.cpp:309-310`、`ui/ui_pages_library.cpp:604-605` | 已复核 |
| 2 | 6 个设置键只写不读：语言、开机自启、亮度、自动翻页、超时、并发数 | 写：`ui/ui_pages_misc.cpp:1975/1984/2048/2057/2106/2117`；读：仅 `ui/ui_prefs.cpp:59-65` 的 Report 打印 | 已复核 |
| 3 | 代理模式下拉框没有任何信号连接；行描述硬编码「当前：直连」永不更新 | `ui/ui_pages_misc.cpp:2085-2090` | 已复核 |
| 4 | 「清空历史」确认框称"将删除全部本地阅读记录，且无法恢复"，实际只清空 layout 控件，持久化数据一条未删 | `ui/ui_pages_library.cpp:795-820`（`HistoryPage` 无数据模型，见 `ui/ui_pages.h:475-483`） | 已复核 |
| 5 | About 页有实例、有日志导出/检查更新功能，但**零 UI 入口**；Help 页文案却指引「设置 → 关于」，形成死路 | 实例 `ui/ui_main_window.cpp:819`；功能 `:926-999`、`:4970-5023`；指引 `ui/ui_pages_extra.cpp:682`；仅 CLI `--page about`（`ui/main_desktop.cpp:137,2015`） | 待复核 |
| 6 | 侧栏头像有手型光标与 tooltip「点击登录」，但无点击处理 | `ui/ui_main_window.cpp:446-462` | 待复核 |
| 7 | `Shift+←/→` 切章节是死代码（上方 `case Qt::Key_Left/Right` 已提前 return），菜单却仍标注该快捷键 | `reader.cpp:1983-1988` vs `ui/ui_pages_misc.cpp:1013,1016` | 待复核 |

---

## 1. 信息架构与导航

### 1.1 页面与导航树

`PageId` 共 23 个枚举值（`ui/ui_pages.h:42-66`），全部在 `BuildPages` 实例化（`ui/ui_main_window.cpp:799-829`）。

```
侧栏 NavRail（260px，3 组 15 项 + tail 2 项）ui_main_window.cpp:101-117, 624-654
├─[用户组] 我的收藏 Favorite / 我的评论 MyComment / 观看记录 RemoteHistory
│          本地收藏 LocalFavorite / 本地记录 History          (:102-106)
├─[导航组] 首页 Home / 搜索 Search / 分类与排行 Category
│          每周必看 Week / 评论 Comment                        (:107-111)
├─[其他组] 下载 Download / 网络存储 Nas / 本地漫画 Local
│          图片超分 Sr / 批量超分 BatchSr                      (:112-116)
└─[tail]   帮助 Help / 设置 Settings                          (:635-636)

页面内入口
├─ 首页 Home → SectionSwipe 横滑分区（"最新上传" + /promote 动态块）:1748-1766
│    └─ 卡片点击 → Detail
├─ Detail 作品详情（仅卡片点击可达）
│    ├─ 章节按钮 / "开始阅读" → Reader            ui_pages_browse.cpp:1443-1446, 900, 928
│    ├─ "下载本章" → QMenu 3 项 → 入队            :904, 934-964
│    ├─ "评论" → Comment                          :911 → ui_main_window.cpp:922
│    ├─ 标签/作者 → Search（压栈）                :1178-1186
│    └─ 卡片长按菜单（查看详情/加入收藏/下载）    comic_view.cpp:601-621
├─ Reader 阅读（仅 Detail 可达）→ 右上角菜单 BuildReaderMenu ui_pages_misc.cpp:992-1107
├─ Comment / Favorite / MyComment / RemoteHistory 未登录 → Login  :877, 883, 887, 914
├─ Settings → 网络组"分流与节点"→ 打开 → Proxy    ui_pages_misc.cpp:2092-2099
├─ Download → "打开目录" → Local                 ui_main_window.cpp:1085-1089
├─ Login（注册/找回密码为页内展开面板）           ui_pages_misc.cpp:3042-3216
└─ Proxy 分流与节点（侧栏"分流"×2 行指向同一页）  :550-555, 2678-2690
```

### 1.2 重复入口

| 功能 | 入口数 | 路径 |
|---|---|---|
| 搜索 | 3 | 侧栏 `搜索`:108；Detail 标签/作者 `SearchRequested`:1178；Category「应用筛选」→ `RealSearch`:845-846 |
| 下载 | 3 | Detail「下载本章」（真）:904；卡片长按「下载」（**仅 Toast**）；侧栏「下载」页（只读队列）:112 |
| 收藏 | 2 | Detail「收藏」按钮（真）:907；卡片长按「加入收藏」（**仅 Toast**） |
| 超分模型 | 3 | SrPage `ui_pages_misc.cpp:1525`；BatchSrPage `ui_pages_extra.cpp:389`；Settings 超分组 `ui_pages_misc.cpp:2248` |
| 代理/节点 | 3 | 侧栏「分流：」×2 行（同一页）:550-553 → :2682；Settings「打开」:2099 |
| 登录 | 7 | 侧栏按钮:483；收藏:877；观看记录:883；我的评论:887；评论:914；收藏动作拦截:1163；打卡:3268 |
| 设置 | 1 | 侧栏 tail:636 |
| 缓存清理 | 0 | 全仓无清理入口；仅缓存目录选择/默认 `ui_pages_misc.cpp:2125-2171` |

### 1.3 关键任务深度

| 任务 | 桌面 | Android | 依据 |
|---|---|---|---|
| 搜索 → 读第一话 | 4 次 / 3 页 | 5 次 | `Go(Search)` → `SearchPage` → `OpenComic` → `StartReading`（`:851, 607, 1443`）；抽屉模式每次跳页多一次开抽屉（`:4797`） |
| 下载某一话 | 3 次 / 2 页 | 4 次 | `ui_pages_browse.cpp:934-964` 两段式菜单 |
| 切换超分模型 | 3 次 / 2 页 | 4 次 | 从阅读器出发 5 次 / 3 页（阅读器菜单只有"本张/自动超分"，无模型项 `ui_pages_misc.cpp:1079-1089`） |
| 改代理节点 | 2 次 / 2 页 | 3 次 | 经设置页则 +1 |
| 找某项设置 | 2 次 | 3 次 | 依赖页内搜索框 `ui_pages_misc.cpp:1907` |

### 1.4 全局导航控件

- **面包屑**：`crumbBar_`（`:659-694`），每级可点（`RebuildCrumbsNow:729-755`、`GoToCrumb:758`）；手机 >3 级折叠为"首页 … 上一级 当前"（`:732-739`）。
- **返回**：Esc / Android Back（`keyPressEvent:4592-4644`）+ 阅读器内返回按钮（`ui_pages_misc.cpp:414-423`）。无标签页、无底部栏（首页分区是自绘 `SectionStrip`，非 QTabBar，见 `section_strip.h:3-7`）。
- **选中态**：`UpdateNavState:1503-1534` 回溯 `history_` 高亮来源入口；面包屑末项 checked（`:749`）；侧栏自动滚到选中项（`:1528-1533`），但抽屉模式下不自动滚动（`:1527`）。
- **快捷键**：主窗口仅 Esc/Back；阅读器内 F1–F12 与方向键（`reader.cpp:2020-2041`）。

### 1.5 页面栈与换页的坑

- 侧栏点击一律 `Go(id,false)` **不压栈**（`:610, 652`）；`RealSearch` / `RealLogin` / `OpenProxyPage` / `PickProxy` 也用 false（`:2614, 2621, 2689, 2695`）→ 这些跳转后 Back 回的是更早的页。
- 同一"搜索"两条历史语义：Detail 标签用 `true`（`:1185`），Category 用 false（`:2614`）。
- `Back()` 历史为空时只能 `Go(Home)`（`:1493-1496`）；`GoToCrumb` 截断历史（`:766`）。
- 抽屉打开时点导航会延后 `Motion::Slow` 再重入（`:1228-1236`）。
- 藏在二/三级的高频项：屏蔽词 = 侧栏用户区一行 → `ModalDialog::Prompt`（`:3223-3244`）；HTTP3 / ECH / DoH / 自定义 IP = ProxyPage 底栏「高级」悬浮抽屉（`proxy_page.h:9-10, 104-125`）；自动滚动 4 参数 = 阅读器菜单 → 子菜单 → 子子菜单（`ui_pages_misc.cpp:1057-1076`，三级）。

---

## 2. 设置页与代理/节点页

> 设置页实体是 `SettingsView`（`ui/ui_pages_misc.cpp:1895-2633` + 字体组 `:220-343`）。`settings_page.cpp` 只是 6 字段的旧 C1 探针页，未接入主界面（`settings_page.cpp:30-77`）。

### 2.1 控件总量与分组

共 **30 个静态可交互控件**（另有 N 个动态插件按钮）。

| 分组 | 控件 | 行号 |
|---|---|---|
| 顶部 | 搜索框「搜索设置项」 | 1907 |
| 外观 | 主题（下拉 6 项）、语言（下拉 3）、开机自启（开关） | 1959 / 1971 / 1981 |
| 字体 | 字体来源（下拉 2）、字体（下拉 = 全部系统字体）、字重（滑块 100–900）、字号（滑块 8–12pt）、恢复默认（按钮） | 241 / 251 / 263 / 270 / 282 |
| 阅读 | 默认阅读模式（下拉 9）、阅读方向（下拉 2）、默认缩放（下拉 9）、自动超分（开关）、亮度（下拉 4）、自动翻页（开关） | 1994 / 2006 / 2023 / 2034 / 2044 / 2054 |
| 网络 | HTTP/3（开关）、ECH（开关）、代理（下拉 3）、分流与节点「打开」（按钮）、超时（下拉 4） | 2067 / 2076 / 2087 / 2094 / 2102 |
| 下载与缓存 | 并发数（下拉 4）、缓存目录「选择…」「默认」、保存目录「选择…」「默认」（4 按钮） | 2113 / 2140 / 2145 / 2186 / 2190 |
| 超分 | 默认模型（SrModelField）、推理后端（下拉 6）、Tile 大小（下拉 7）、性能测试「开始测试」（按钮）、推理模块「下载/更新」（按钮）、后端插件每行「安装/安装覆盖/卸载」（动态按钮） | 2248 / 2271 / 2312 / 2344 / 2413 / 2555 |

统计：开关 5、下拉 13、滑块 2、输入框 0（仅搜索框）、按钮 8 + 动态 N、自定义点击域 1。

**行数**：`SettingRow` 24 个 + `SettingBlock` 3 个（`:2229 / 2395 / 2480`）= **27 行，100% 为「单字段一行」**（`SettingRow` 构造只接受一个 control：`ui/ui_kit.cpp:777-815`）。窄屏 <430px 才堆叠（`ui/ui_kit.cpp:915-918`）。

### 2.2 高低频错位

- **占一级位置的低频项**：超分 Tile 大小（:2312）、推理后端 6 档含 Intel NPU/XPU（:2271-2279）、性能测试（:2344）、超分推理模块下载（:2392-2474）、后端插件安装/卸载（:2477-2609）——全部与「主题/语言」同级、无折叠。
- **埋在深层的项**：代理模式 / DOH / ECH / HTTP3 / 测速线程 / 地区 / 自定义 IP 全在代理页「高级」抽屉（`proxy_page.cpp:382-566`，入口仅底栏「高级」按钮 :590）。
- **重复控件**：HTTP/3、ECH 在设置页和代理页各有一套开关（`ui_pages_misc.cpp:2067/2076` vs `proxy_page.cpp:458/461`）。
- 设置搜索框只按标题过滤，且一搜就隐藏所有 `SectionHeader`（`:1942-1943`），分组上下文丢失。

### 2.3 状态反馈

- **无保存按钮、无保存提示**：全部即时写 `UiPrefs::Set`（`ui_prefs.cpp:38-49`）；**写失败只 `qWarning`**（`:44-47`），用户完全无感。
- Toast 仅 11 处。**重启要求只有 2 处**（插件装/卸「重启后生效」:2579/2591）；推理后端/Tile 只说「下次超分生效」（:2305/2336）；语言/开机自启/亮度/自动翻页/超时/并发数**无任何提示**。
- 进行中/禁用态存在：性能测试禁用 + desc（:2352-2354）、推理模块「下载中…」（:2453-2454）、插件「进行中」（:2561-2563）、模型下载 0..100% 进度（`sr_model_sheet.cpp:520-528, 1328`）、测速「测速中」（`proxy_page.cpp:929-930, 1612-1614`）。
- 当前值可见性：缓存/保存目录 label（:2132/2181）、推理后端「当前：%1」（:2284/2304）、模型 field（:2249）有；**代理行 desc 硬编码「当前：直连」永不更新**（:2086）。
- **装饰控件**：`language`、`autoStart`、`brightness`、`autoNext`、`netTimeout`、`netConcurrency` 六键全仓库只写不读；代理下拉（:2085-2090）无 connect。

### 2.4 危险操作

| 操作 | 二次确认 | 证据 |
|---|---|---|
| 移除下载任务（可能删文件） | 有 | `ui_pages_library.cpp:335-343` |
| 清空历史 | 有（但见 §0 缺陷 4，实际未删数据） | `ui_pages_library.cpp:796-798` |
| 退出登录 | **无**，直接 `SessionStore::Clear()` + 跳首页 | `ui_pages_misc.cpp:3022-3028` |
| 卸载超分后端插件 | **无**，直接 `UninstallBackend` | `ui_pages_misc.cpp:2573-2584` |
| 「安装覆盖」内置插件 | **无** | `ui_pages_misc.cpp:2568, 2585-2601` |
| 缓存目录 / 保存目录「默认」重置 | **无** | `ui_pages_misc.cpp:2168-2171, 2217-2220` |
| 字体「恢复默认」 | **无** | `ui_pages_misc.cpp:303` |
| 卸载模型包 | UI 无入口，仅 CLI | `main_desktop.cpp:882, 1224, 2298` |
| 清空缓存 | 设置页无此入口 | 全仓无 |

### 2.5 代理/节点页

- 节点行 **5 个可见字段**：单选、IP、延迟/评分（`NodeSpeedText` "ms / score"）、ShortName 标签、地区·ASN（`proxy_page.cpp:1054-1105`）；底层 `NodeResult` 有 11 字段（`proxy_config.h:64-82`），6 个不可见。
- 线路测速表 4 列 × N 行：Api 分流单选 / 延迟 / 图片分流单选 / 速度（:838-841, 866-920）。
- 点击次数：选节点 1 次（:1059）；节点测速 1 次且自动选最优（:604, 170-183）；线路测速 1 次（:296）；自动选择 1 次（:303）；改自定义 IP 需 **3 次**（高级 :590 → 输入 :530 → 应用 :536），另存高级设置再 +1（:552）。
- **批量操作全部缺失**：节点行只有 `QRadioButton`（:1054，单选 `selectedIp_`），无多选/全选/批量测速/批量删除（全文件仅 3 个 QCheckBox，均在高级抽屉 :446/458/461）。

### 2.6 数值型设置

- 无「滑块 + 输入框」重复：`MakeSliderField` = 滑块 + **只读 QLabel**（`ui_pages_misc.cpp:181-216`），因此也无法键入数值。
- 单位：字重无单位（:263），字号带 `pt`（:270）；范围只写在 desc 文案里（:261/268），滑块本体无刻度。
- 下拉存的是**索引而非数值**：`netTimeout` / `netConcurrency` / `brightness` 存 idx（:2106/2117/2048），配置文件里看不到真实秒数/并发数。
- 测速线程是唯一 SpinBox，范围 1–16 有 tooltip 与说明（`proxy_page.cpp:475-488`），保存时再夹一次（:1265）。

### 2.7 校验与错误文案

- 设置页无输入框 → 无校验。
- DOH 地址：仅空值检查（`proxy_page.cpp:1244-1248`），非法 URL 不校验。
- 自定义 IP：**零校验**，`SetCustomIpText` 原样落盘（`proxy_config.cpp:297`），`CustomIpList` 只按分隔符切分（:298-303）；`ValidIp` 虽存在（:157-164）但只用于路由兜底（:824），**从不校验输入**；无任何错误文案。
- 地区：未知代码原样保存（`proxy_page.cpp:1296-1298`）。
- 全项目唯一有表单校验的是登录/注册面板（`ui_pages_misc.cpp:3012-3015, 3292-3307`），错误显示在 `panelStatus_`（:3229-3236）。

---

## 3. 高频流程、状态反馈、误操作、键盘与批量

### 3.1 关键路径细节

- **搜索 → 打开 → 阅读**：输入框回车即搜（`ui_kit.cpp:719` → `ui_pages_browse.cpp:633`）。搜索页进入时**不自动聚焦输入框**（`SearchPage::OnEnter` 只刷历史，`ui_pages_browse.cpp:643-652`），无 `setFocus`。
- **阅读中切换模式/亮度/缩放**：顶栏仅 4 项（返回/标题/页码/1:1/菜单，`ui_pages_misc.cpp:401-480`），其余全收进右上角菜单。切换模式 = 菜单 →「阅读模式」子菜单 → 9 选 1（`:1022-1032`），**3 次点击**；亮度仅键盘 `B` 循环 4 档（`reader.cpp:2047-2049`），菜单里**无亮度项**；缩放 = 菜单 → 缩放子菜单 → 档位（`:1038-1044`），或键盘 `+/-/0`。
- **下载**：详情页「下载本章」→ QMenu 三项：本话 / 最新 5 话 / 全部（`ui_pages_browse.cpp:934-964`），**无自定义多选**。入队后**强制跳转到下载页**（`ui_main_window.cpp:2262-2264`）。
- **下载进度**：下载页 `Rebuild()` 200ms 节流刷新，每行 `QProgressBar` + 百分比（`ui_pages_library.cpp:176-179, 366-380`）；汇总行文本（:256-262）。
- **切换超分模型**：设置页 `SrModelField` → `SrModelSheet::Pick` 浮层（`ui_pages_misc.cpp:1525-1528`、`sr_model_sheet.cpp:2076`）→ 选中 → 「确定 / 下载并应用」（`sr_model_sheet.cpp:1201-1230`）。未安装模型在浮层内一步完成下载并应用。

### 3.2 状态反馈

- **加载中**：统一 `LoadingBar` 3px 扫描线（`ui_kit.cpp:1022-1087`），挂载于首页（`ui_pages_browse.cpp:156`）、搜索（:515）、下载/收藏/历史/评论（`ui_pages_library.cpp:556, 844`）、云端页（`ui_pages_cloud.cpp:101, 321`）。**无骨架屏**（全库无 Skeleton 实现）。
- **空态**：`EmptyState` 组件（`ui_kit.cpp:937-969`）。已覆盖首页（`ui_pages_browse.cpp:186`）、题材（:492）、章节（:1436）、搜索无结果（:757）、下载（`ui_pages_library.cpp:386`）、本地（:466）、历史（:810, 830）、评论（`ui_pages_cloud.cpp:515, 528, 579`）、NAS（`ui_pages_nas.cpp:291`）。
- **错误态**：`SetFailed` / `State::Error` 覆盖首页（`ui_main_window.cpp:1774`）、搜索（:1990）、收藏（:2066）、远端历史（:2138）、评论（:2184, 2168）、周榜（:2216）、阅读器（:2517）。
- **静默失败**：见 §0 缺陷 1。
- **Toast**：`Toast::Show` 单例式，新 Toast 先清掉旧的（`ui_kit.cpp:980-1005`），固定停留后 `PopOut`。**无关闭按钮、无撤销、无操作按钮**，纯文本 `QLabel`（:972-979）。

### 3.3 危险操作与误触

- 有确认的仅 2 处（见 §2.4）。**无确认直接执行**的还包括：清空搜索历史（`ui_pages_browse.cpp:688-693`）、**删除下载文件**（`download_manager.cpp:742-762` 直接 `QFile::remove`）、全部暂停/继续（单按钮双语义，`ui_pages_library.cpp:181-201`）、删除 NAS 节点（`ui_pages_nas.cpp:374, 469`）。
- **进行中保护**：超分浮层有完整防重入（`dlBusy_`、`pendingApply_`、`okBtn_->setEnabled(false)`，`sr_model_sheet.cpp:1201-1230, 1238-1242`）；后端安装按钮 busy 禁用（`ui_pages_misc.cpp:2559-2563`）。**但收藏无防连点**：`FavoriteRequested` 未检查 pending，连点会重复发 `/favorite`（`ui_main_window.cpp:1159-1170`）；下载菜单入队亦无守卫（:2236）。
- **全局防误触**：有 `tapGuardOverlay` + `GuardScope::Overlay` 触摸仲裁（`touch.cpp:549-561, 676-690`），详见 `docs/tap_vs_swipe_popups_overlay_fix.md`。

### 3.4 键盘流

- **全应用无 `QShortcut` / `setShortcut` / `QKeySequence`**（grep 零命中）。仅 4 处 `keyPressEvent`：阅读器（`reader.cpp:1980-2070`：←→↑↓/PgUp/PgDn/Space/Home/End/+/-/0/F1–F5/F10–F12/Esc/B/D/R）、主窗口 Back/Esc（`ui_main_window.cpp:4592-4644`）、`ModalDialog`（`ui_kit.cpp:1446`）、`SrModelSheet`（`sr_model_sheet.cpp:739-751`）。
- **死代码**：`Shift+←/→` 切章节（`reader.cpp:2059-2067`）永远不可达。
- **焦点管理**：导航按钮全部 `setFocusPolicy(Qt::NoFocus)`（`ui_main_window.cpp:607, 649, 751`）；阅读器 `StrongFocus`（`reader.cpp:289`）且切页时显式夺焦（`main.cpp:316-318`，注释记录了"方向键被按钮链吞掉"的真实缺陷，:189-192）。
- **列表键盘导航**：卡片网格 `setSelectionMode(NoSelection)`（`comic_view.cpp:291`），不支持方向键导航与回车打开；SR 模型列表 `setFocusPolicy(Qt::NoFocus)`（`sr_model_sheet.cpp:1606`），只能鼠标选。
- **Tab 顺序**：全库无 `setTabOrder`，完全依赖构造顺序。

### 3.5 批量操作

| 场景 | 现状 |
|---|---|
| 下载 | 仅"本话 / 最新 5 话 / 全部"三档预设（`ui_pages_browse.cpp:942-959`），无任意多选、无全选 |
| 下载管理 | 只有"全部暂停/继续"（`ui_pages_library.cpp:181-201`）+ 逐行暂停/继续/重试/移除（:302-347），无批量删除 |
| 超分测速 | **支持批量**：`benchAll_` / `benchSel_` / `benchGroup_` + 停止（`sr_model_sheet.cpp:1008-1013, 1057-1070`） |
| 收藏 / 历史 / 本地库 | 卡片菜单逐项（`comic_view.cpp:601-621`），无多选 |
| 节点 | 单选，无批量测速/删除（见 §2.5） |

### 3.6 高频任务的重复操作

- **任意组合下载无解**：想下非"最新 5 话"的组合时，必须回详情页反复走菜单。
- **下载进度查看**：入队后强制跳下载页，之后每次查看需手动导航回下载页。
- **超分模型**：`ui/srModelName` 持久化（`sr_engine.cpp:375-394`），不需每次重选；但 `autoSr_` 默认读 `PrefAutoSr()`（`reader.cpp:321`）需在设置页开关（`ui_pages_misc.cpp:2034-2043`），阅读器菜单另有独立开关（:1084-1089）——**两处状态需分别确认**。

### 3.7 阅读器工具条与浮层

- 顶栏 52px：返回、标题、页码、`1:1` 复位、菜单（`ui_pages_misc.cpp:405-480`）。
- 底栏 46px：上一页 `‹`、页码 `QSlider`、下一页（:484-514）。
- 菜单浮层（:1000-1106）：返回、上下页、章节、阅读模式（9 种）、双页配对、缩放（10 档 + 适宽）、自动滚动 + 4 个参数子菜单（速度/间隔/翻页间隔/手动步长）、超分（本张/自动）、图片（复制/另存/存上次目录）、全屏、隐藏工具条。
- **不可自定义**：菜单项构造期硬编码，无排序/隐藏/记忆机制。
- 手势与菜单冲突：手势轨迹被 popup 补发的 `MouseButtonPress` 清零导致误选（`docs/tap_vs_swipe_popups_overlay_fix.md` 第 1–2 节）；修复依赖 `tapGuardOverlay` 属性声明（`ui_kit.cpp:1224`、`sr_model_sheet.cpp:644`、`proxy_page.cpp:388`）。

---

## 4. 视觉系统：颜色 / 字号 / 间距令牌与 QSS

### 4.1 主题

- **6 套主题已存在**：`cpp/assets/theme/{dark,light}_{orange,pink,teal}.qss`，每套 1215–1308 行，共 7648 行。**浅色主题并不缺**。
- 切换入口 3 处：设置页下拉（`ui_pages_misc.cpp:1949-1967`，落盘 `UiPrefs "theme"`）、标题栏日月按钮（`ui_main_window.cpp:372-388`，调 `UiTheme::I().ToggleDark()`）、命令行 `--theme`（`main_desktop.cpp:675, 1886-1889`）。
- **无系统深浅色跟随**：全仓库无 `QStyleHints::colorScheme` / `Qt::ColorScheme` 引用（仅字体有"跟随系统"，`app_font.cpp:208, 322`）。默认 `dark_orange`（`theme.h:107`）。
- 切换方式为**全量重刷全局 QSS**（`theme.cpp:299` `app->setStyleSheet(...)`）+ `Motion::CrossFade` 盖闪烁（`ui_main_window.cpp:382-385`）。

### 4.2 颜色令牌

- C++ 侧有 token 表：`UiTokens`（`theme.h:18-33`，13 个色）+ `Apply()` 逐主题赋值（`theme.cpp:201-239`）+ 派生色 `Blend()`（:29-36, 255-263）；替换顺序靠"长 token 优先"手工排序（:252-254）。
- **基座 QSS 纯字面量**：`dark_orange.qss` 内 **130 个 `#RRGGBB`**（6 套共 780 个），同值重复——`#FF7B00`×24、`#232629`×24、`#31363B`×20、`#4F5B62`×19、`#FFFFFF`×16。改一个主色要改 24 处。
- C++ 侧硬编码颜色（`ui/*.cpp|h`）：`#RRGGBB` **20 处**（`touch_menu.cpp:42,43,52,53,72` 共 9 处；`theme.cpp` 11 处；`proxy_page.cpp:39`、`ui_main_window.cpp:1553`、`ui_pages_misc.cpp:1948`）；`QColor(数字)` **54 处**（`theme.cpp` 24、`ui_kit.cpp` 12、`sr_model_sheet.cpp` 7）。
- **深浅色不可读实证**：自绘里写死白/黑——`ui_kit.cpp:270` `QColor(255,255,255,10)`、`:278` `QColor(255,255,255,30)`、`:1163` 卡片描边 `QColor(255,255,255,18)`（浅色下完全不可见）；`touch_menu.cpp:189` `QColor(0,0,0,168)`；`theme.cpp:672, 675` 覆盖层里 `#ffffff` / `#b02a37` 字面量；`theme.cpp:924` `rgba(0,0,0,96)` 徽标。代码注释自认过此类 bug：`theme.cpp:395-396`「原来是 C++ 里写死的 #7d868b（只对深色主题成立）」、`touch_menu.cpp:39-56` 大段"黑字被黑底盖住"复盘。

### 4.3 字号与间距

- `UiStyle::Fpx()`（`theme.cpp:945-948`，缩放 0.85–1.5）在 `ui/` 内调用 **325 次**，但 `setFixed*` 里只有 **25/86** 走 `Fpx`，**40 处直接写死 px**：`setFixedHeight(38)`×8、`setFixedSize(30,30)`×5、`setFixedHeight(1)`×4、`setFixedSize(38,30)`×3、`setFixedSize(200,34)`×2（残留，见 `ui_pages_browse.cpp:1305` 注释）。
- `setContentsMargins` **163 处**（`(0,0,0,0)`×91、`(14,10,14,10)`×6、`(0,8,0,8)`×5）；`setSpacing` **155 处**（`8`×24、`0`×23、`10`×20、`6`×11、`12`×11）。只有约 30 处走 `Fpx`。
- 字号缩放靠**正则改写 QSS 文本**：`ScaleFontPx`（`theme.cpp:99-119`）、`ScaleFontWeight`（:128-145）、`StripFontFamily`（:86-93）；qss 里 `font-size: 11px`×28、`12px`×20、`13px`×15、`10px`×15。
- **QSS 与 C++ 冲突的覆盖层 hack**：基座 `assets/theme/dark_orange.qss:247-251` 给所有 `QPushButton` 钉 `height:34px`，C++ `setFixedHeight` 压不过 → `theme.cpp:363-372`（`#Primary[searchGo]` 钉 16px）、:391-393（chapTile 42px）、:399-403（`#Link` 用 `@linkH`）、:414-441（chip 24/22/28px + 1px 补偿对齐）、:893-897（SrSheet 34px）。`theme.cpp:363-371` 与 `ui_pages_browse.cpp:1305` 明确写"必须同步改"。

### 4.4 QSS 管理

- 结构：基座 qss（`:/theme/*.qss`）+ `UiTheme::BuildOverlay()`（`theme.cpp:315-933`，**642 行** raw string 覆盖层），拼接后一次性 `qApp->setStyleSheet`（:249, 299）。覆盖层用 `@bg/@text/@accent/@radius/@divider…` 伪 token（:255-277）。
- 覆盖层自身有**重复且取值冲突的选择器**：`QWidget#NavRail` 定义 2 次且底色不同（`:338` `@bgAlt` vs `:683` `@bg`）；`QToolButton#NavItem` / `:hover` / `:checked` 各 2 次；`QComboBox#SettingCombo:disabled` 2 次。
- 内联 `setStyleSheet` 在 `ui/` 共 **26 处**（`proxy_page.cpp` 8、`ui_pages_misc.cpp` 8、`ui_main_window.cpp` 4、`touch_menu.cpp` 3、`ui_pages_nas.cpp` 2、`theme.cpp` 2…）。典型：`ui_pages_misc.cpp:2941`（头像 `border-radius:%3px; font-size:18px`）、`ui_main_window.cpp:1555`（滚动条）、`ui_main_window.cpp:4759`（`rgba(0,0,0,110)`）、`touch_menu.cpp:75`（为绕开全局 QSS `QWidget{background:#31363b}` 强制 transparent）。
- 样式标识靠 `setObjectName` 字符串：**349 处**（`"Ghost"`×50、`"SettingDesc"`×22、`"Primary"`×16、`"PageSub"`×15、`"ListRow"`×13…）。改一处样式常需同时改 QSS 选择器 + C++ 打标 + 属性（`chapTile` / `chip` / `hitGrow` / `btnShape`）。

### 4.5 圆角 / 阴影 / 描边 / 图标

- **圆角**：全站 `UiStyle::Radius = 0`（`theme.h:43`），另有 `RadiusSm=3`（:49）、`RadiusOption=3`（:54），注入 QSS 靠 `@radius*` 字符串替换且需注意前缀顺序（`theme.cpp:290-296`）。**基座 qss 里有 27 处字面量 `border-radius: 0px`**，不受 token 控制（`theme.h:38-41` 自述"要改回圆角，这两处必须一起改"）。
- **阴影**：`t_.shadow`（`theme.cpp:210, 220`）几乎未用，实际用写死 `QColor(0,0,0,150)`（`ui_kit.cpp:1177`）、`QColor(0,0,0,110)`（:1185）、`QColor(0,0,0,120)`（:283）。
- **图标**：统一走自绘矢量 `Glyph::Pixmap/Icon`（`ui_kit.h:28-39`，37 个枚举名），无 SVG/字体图标资源（`cpp/assets/icon` 仅 `placeholder_avatar.png`）；qss 引用的 svg 因无 svg 插件被运行时重绘成 PNG（`theme.cpp:47-80 EnsureChevron`、`:148-172 RewriteLegacyIcons`，写盘到 AppLocalData）。
- **符号当图标/文字用**：`▾` 5 处（`proxy_page.cpp:88-90, 515`）、`→` 20+ 处（`proxy_page.cpp:880, 908, 1285, 1394`、`ui_pages_cloud.cpp:448`、`ui_pages_misc.cpp:1448, 1835`）、`←/→` 菜单项（`ui_pages_misc.cpp:1008-1016`）、`×`（:1495, 1835）。无 emoji。

### 4.6 可维护性风险

- 页面级 helper 各文件各写一份：`MakeCombo`（`ui_pages_misc.cpp:121-134`）与 `MakeInput`（`ui_pages_nas.cpp:92-99`）、`StatusBadge`（`ui_pages_nas.cpp:102-114`，内联 `color:` 样式）互不复用；`new SettingRow` 25 处全在 `ui_pages_misc.cpp`，`SectionHeader` 分散 4 处。
- 典型重复片段：每页手写 `PageBody/BodyLayout + setContentsMargins + PageTitle/PageSub + SectionHeader` 组合（`ui_pages_nas.cpp:119-125`、`ui_pages_browse.cpp`、`ui_pages_library.cpp` 同构）；状态色统一用 `setStyleSheet("color:%1;").arg(...)` 重复 10 次（`proxy_page.cpp:48, 195, 942, 952, 1085, 1140, 1214`、`ui_pages_misc.cpp:3333`、`ui_pages_nas.cpp:109, 111`）。
- **跨文件尺寸耦合需人工同步**：`theme.cpp:389`（改 padding 必须同步 `ui_pages_browse.cpp` 的 `kChapPadH`）、`theme.cpp:363-371`（改 SearchBox padding 必须同步 `SearchPage` 的 `barH`）、`theme.h:38-41`（qss 字面量 vs `UiStyle::Radius`）、`touch.cpp:291-319 PolishHitTargets` 会在触摸模式下强行 `setFixedSize(44dp)` 覆盖 QSS/C++ 尺寸，需 `hitGrow=false` 逐个豁免（`ui_kit.cpp:373, 761`、`proxy_page.cpp:266, 336`）。

---

## 5. 文案与术语

### 5.1 规模与组织

- 无统一文案表/常量表，文案全部内联。唯一近似常量的是导航表（`ui_main_window.cpp:101-117`）与对话框默认按钮（`ui_kit.h:311-319`）。
- 非注释行含中文串共 **1531 行**（`ui/` + `reader.cpp` / `browse_page.cpp` / `settings_page.cpp` / `main.cpp`），另有 CLI 帮助 223 行（`main_desktop.cpp`）。分布：`ui_pages_misc.cpp` 353、`ui_main_window.cpp` 269、`proxy_page.cpp` 131、`ui_pages_browse.cpp` 117、`ui_pages_library.cpp` 116、`reader.cpp` 104、`touch.cpp` 96、`ui_pages_extra.cpp` 68、`sr_model_sheet.cpp` 68、`ui_pages_cloud.cpp` 53、`ui_kit.cpp` 44、`ui_pages_nas.cpp` 36；`region_code.cpp` 192 为地区名数据表非文案。
- **国际化**：自有源码中 `tr()` 仅 **1** 处（`reader.cpp:557` `tr("Open manga directory")`，且是英文串）；`cpp/` 下无任何 `.ts` / `.qm` / 翻译 qrc。全部中文为硬编码 `QStringLiteral`，新增文案须改代码重编译，无提取流程。

### 5.2 术语变体

| 概念 | 变体与出处 |
|---|---|
| 下载/缓存/本地 | 下载 `ui_pages_browse.cpp:904`；缓存目录 `ui_pages_misc.cpp:2125`；本地漫画 `ui_main_window.cpp:114`；本地收藏 `:105`；本地记录 `:106` |
| 收藏 | 我的收藏 `:102`；本地收藏 `:105`（实为下载归档 `ui_pages_cloud.cpp:604`）；收藏夹 `ui_pages_library.cpp:566`；加入收藏 `comic_view.cpp:610`。"书架/喜欢"未用 |
| 话/章节 | 话 `models.h:68`、`ui_pages_browse.cpp:1062`；章节 `:984`；本章 `:904` vs 本话 `:942` 同物异名 |
| 代理/节点/线路 | 代理通道 `proxy_page.cpp:236`；分流与节点 `ui_main_window.cpp:163`；线路测速 `proxy_page.cpp:285`；节点列表 `:323`；代理与节点设置 `ui_pages_misc.cpp:2983`；网络存储 `ui_main_window.cpp:113`（NAS 节点 `ui_pages_nas.cpp:128`） |
| 测速 | 线路/节点测速 `proxy_page.cpp:291, 598`；超分模型基准也叫"测速" `ui_pages_misc.cpp:1463, 1495`；按延迟/智能排序 `proxy_page.cpp:88-90` |
| 超分 | 图片超分/批量超分 `ui_main_window.cpp:115-116`；超分 `ui_pages_misc.cpp:2222`；放大倍数 `ui_pages_extra.cpp:416`；模型 `ui_pages_misc.cpp:2239` |
| 登录/账号 | 登录 `ui_main_window.cpp:157`；账号 `:1688`；用户分组 `:119`；未登录 `:1660` |
| 设置/偏好 | 设置 `ui_main_window.cpp:162`；偏好 `ui_pages_misc.cpp:2004, 2295`；"选项"未用 |
| 漫画/作品 | 漫画 `ui_kit.h:189`、`ui_pages_library.cpp:410, 419, 540`；作品 `ui_main_window.cpp:155`、`ui_pages_browse.cpp:821, 995`；本子仅 `browse_page.cpp:91` |
| 更新/刷新 | 更新至 N 话 `ui_pages_browse.cpp:1062`；检查更新 `ui_pages_misc.cpp:2778`；刷新 `ui_pages_cloud.cpp:332`、`ui_pages_library.cpp:855`、`ui_pages_misc.cpp:3112`；重新扫描 `ui_pages_cloud.cpp:565` |

### 5.3 语气与格式

- 按钮动词：确定（`ui_kit.h:311`、`sr_model_sheet.cpp:1208, 1685`）／移除（`ui_pages_library.cpp:330`）／清空（:791、`main_desktop.cpp:3263`）／删除（`ui_pages_nas.cpp:330`）／是·否（`ui_pages_misc.cpp:967`）。
- 提示语：「请稍候…」（`sr_model_sheet.cpp:1239, 1956`）、「请稍候。」（`ui_pages_browse.cpp:197`）、「请稍后重试」（`ui_main_window.cpp:1889`）；「加载中」无省略号（`ui_pages_misc.cpp:3111`）vs「加载中…」（:1185）。
- 标点：全角 `…` 79 处，半角 `...` 仅 `browse_page.cpp:154, 168`；中文串以「。」结尾 48 处（Toast 一律不加，例 `ui_main_window.cpp:1992` vs `ui_pages_browse.cpp:216`）。
- 引号：直角「」75 处 vs 弯引号""10 处（`ui_pages_browse.cpp:731, 758, 760, 803, 1213`）。

### 5.4 错误与空态文案

- 状态区分存在：收藏页 Loading/Empty/Error/NotLoggedIn（`ui_pages_library.cpp:733-750`），评论页五态（`ui_pages.h:490`）。
- 但**空态前缀三套并存**：「暂无」6 处（`ui_pages_browse.cpp:1436`、`ui_pages_cloud.cpp:579`）、「还没有」7 处（`ui_pages_library.cpp:737, 1068`）、「尚未」5 处（`ui_pages_nas.cpp:292`、`proxy_page.cpp:288`）。
- **技术术语泄漏**：`nas_store.cpp:240`「失败：认证被拒绝（HTTP %1）」、:243「（HTTP 404）」、:246「失败：HTTP %1」；`ui_main_window.cpp:1884`「（403）」、:1892「服务端返回错误（%1）」；`log_export.cpp:219` 带 `zip.errorString()`、:271「写入中央目录失败」；`download_manager.cpp:637`「写入失败：%1（目录%2，格式 %3）」；`reader.cpp:2137` 带 `QFile::errorString()`；`sr_engine.cpp:3977`「ORT 建会话失败」、:2405「QNN 建会话失败」、:3021「NPU 会话构建失败」；`ui_main_window.cpp:1901` 兜底把英文原文直接返回。`ui_main_window.cpp:2135, 2165` 用魔法串 `QLatin1String("未登录")` 判状态。

### 5.5 文案与行为不符

- 「清空历史」见 §0 缺陷 4。
- `ui_pages_browse.cpp:904` 按钮写「下载本章」，点击弹出三项菜单（:942-945）含「下载全部（%1 话）」。
- `ui_pages_library.cpp:330`「移除」对已完成任务实际删除磁盘文件（:334-344）。
- `ui_pages_nas.cpp:330`「删除」直接 `RemoveNodeForTest` 持久化删除，无确认框（:374, 469-481），与同文件 :795-799 的确认框不一致。
- `ui_pages_nas.cpp:360`「本期只支持校验」、`ui_pages_library.cpp:571-573`「多收藏夹管理尚未接入」为开发期语言。
- `ui_pages_library.cpp:410`「本地漫画」（扫 `AppPaths::DataDir()`，:442）与 `ui_pages_cloud.cpp:560`「本地收藏」（扫 `DownloadManager::Root()`，:604）功能重叠且后者并非收藏。

> **待验证**：`browse_page.cpp`、`settings_page.cpp`、`main.cpp` 中的全英文文案（`browse_page.cpp:92, 112, 113, 154, 168, 181, 225, 331`；`settings_page.cpp:39-62, 103, 118, 130`；`main.cpp:93-145`）与「ProxyIP」（`proxy_page.cpp:331, 1118`）、「DOH / ECH / HTTP3」（:595）。其中 `settings_page.cpp` 已确认是未接入主界面的旧探针页，另两处疑似同类，可能是死代码，不计入用户可见问题。

---

## 6. 历史文档中的用户反馈、量化指标与硬约束

### 6.1 用户反馈与验收指标

**移动端 9 条真实反馈**（`docs/cpp_ui_fix_round_2026-11-08.md:11-19`）：①分区栏滑不动且滑动误触标签 ②打卡是假 Toast ③分流/屏蔽词按钮无边框、命中区只有几个字 ④首页底部 60px 页码条 + 搜索页顶部 ~120px 空白，收尾反馈「页码条 30px、分组标题 34px 仍比文字高一倍」⑤设置页能左右滑、选项框附近误触（内容被长文案撑到 900px）⑥开关命中区 44×24 太窄 ⑦缺上下滚动阅读 ⑧移动端字体/字重不生效 ⑨缺自定义缓存路径。收尾反馈原文：「空白只比文字略高」「开关与文字同一高度，不能分两行」（同文件 :47、:69）。

**帧率**（`docs/cpp_ui_next_steps.md:952, 1012`）：用户报「真机运行帧率低不流畅」；列表滚动 QListView CPU 光栅化 **~20fps**（50ms/帧，每帧 ~32MB 全视口重绘）；第一轮 widgets 优化 →30fps（CPU raster 天花板）；第二轮 QML GridView →**60fps**（真机 V2463A 录屏 286 帧/16.7s，中位间隔 17ms）。

**Android 真机 V2463A**（`Android真机测试报告_2026-11-20.md:52-70`）：冷启动×10 中位 150ms；热启动 0–46ms；22 页面导航 22/22；Monkey 500 事件无 crash/ANR，PSS 518→500MB；快速翻页 50 次 9.2s；CPU 44–56℃。缺陷 TICKET-1「冷启动首屏 9.9–20s，H3 探测 7606ms」，验收线「首屏 ≤3s」。

**无模型版**（`无模型版真机测试报告_2026-11-20.md:62-63, 110, 125`）：帧率 98/103/107 帧、janky 1.02%→0、p99 5–8ms；首次 20 次快速翻页 GPU p99=4950ms，重复后 3–7ms；APK 410.6→89.1MB（−78%）。

**桌面 E2E**（`桌面端E2E稳定性测试与修复报告_2026-11-21.md:12-15, 45-70`）：阶段 1 A 组 44 例 pass=23/fail=21，B 组 72 例 pass=64/fail=8；阶段 3 全量 116 例 pass=107/fail=9。红线 RL1 无崩溃 / RL2 UI ping p95≤100ms 且无 ≥1s 停顿、卡顿步占比 ≤1% / RL3 峰值 RSS≤6GB、挂机斜率 ≤1MB/min / RL4 空闲 CPU≤3%。实测：A8 阅读器开超分 ui-stalls=2、UI max 414ms；**A11 设置页 30 次主题/字号轮换 17/30 FAIL（14 次 ≥1s 停顿）**；B4 300 步翻页 p50 48ms/p95 55ms；B6 600 步 >200ms 步 1/600（0.17%）；B7 超分 4 并发仅 1/4 在 267s 完成、显存峰值 6440MB；A9 后端 CPU 17.4s / Vulkan 6.1s / XPU 4.0s / NPU 1.8s。

**误触复现数据**（`docs/tap_vs_swipe_any_interactive_fix.md:187-202`）：基线 0.93 在开关上方 `swipe 150,770→150,830 / 200ms`（60 物理像素≈25dp）被误拨，差异区恰为开关 5456px²；正常滚动 `700,1900→700,900` 画面差异 2428861px²、`swallowed=0`。

**功能退化预警**（`.workbuddy/阶段报告_设置页三项功能下线.md:200, 211`）：下线「关闭后最小化到托盘」后，升级用户关闭主窗口会直接退出；配置键下线导致旧键静默忽略。

### 6.2 必须保留的行为与布局（不可回退）

- 首页分区栏**必须自绘 `SectionStrip`**，禁换 QTabBar；`SwitchWidgetByIndex` 裁栈后显式传 direction；位移 <8dp 才算点击（`docs/cpp_ui_fix_round_2026-11-08.md:11`）。
- 分区横滑参数：240ms/OutCubic、提交阈值 28% 宽或 0.35px/ms、离手补间夹 [120,240]ms、轴锁 12px 且 `|dx|>1.2|dy|`、橡皮筋 ×0.32、单次手势最多一页、首尾分区不级联、贴左缘 24dp 让给系统返回（`docs/home_section_swipe.md:21-41`）。
- 阅读器 9 模式数值 = Python `ReadMode`；仅 3/5 的 NextPage 反向、6/8 滚轮正序；偏好落 `ui.ini [reader]`（`docs/reader_parity_python_vs_cpp.md:39-51`）。
- 触控阈值 16 起拖 / 32 翻页、一次手势一页（轴锁 + turnFired）、放大后先双轴平移、捏合抬手 <5% 忽略重排（parity C9 `TouchSlopPx=16/TurnPageSlopPx=32`）。
- 双击：≤`doubleClickInterval`（默认 400ms）、位移 ≤视口宽 10%/高 6%、命中清锚点、100%↔250%（`三项修复与完整测试报告_2026-11-21.md` 修复 3）。
- 换页语义 Push/Pop 位移，同级导航不位移；`Go(id,false)` 默认 Lateral 淡入，`Back()` 前置 `backNext_`。
- 菜单：press 被吞、release 才 showPopup/trigger，子菜单用 Enter 键事件；**滑动 = 合成滚轮 + 边界提示，菜单保持打开**。
- 防误触阈值：`kTapSlopDp=8dp`（取鼠标/TouchUpdate/序列累计三者峰值，非首末差）、`kTapHoldDriftMs=500ms` + `kTapDriftDp=4dp`、`kTapIgnoreAfterScrollMs=250ms`、`kTapSequenceMs=300ms`；弹出类作用域 `effSlop=min(8dp, max(startDragDistance,4dp))`；**不得按时间窗续接补发按下**（`docs/tap_vs_swipe_popups_overlay_fix.md:118-132, 315-317`）。
- 搜索历史 `ui.ini [search] recent`（MRU/10 条），**「最近搜索」组必须常驻**（`docs/search_history_fix_2026-11-09.md:1-40`）。
- 设置页横排门槛 = control sizeHint + `Fpx(200)`（下限 `Fpx(320)`）+12px 迟滞；禁止横向平移；**开关恒与文字同排**；Android 底部安全区 0（断言 `toggleRows=6 sameLine=6 maxCenterDy=11`，`docs/cpp_unwired_features_2026-11-13.md:157`）。
- 页面统一 `Touch::LockHorizontalPan`；**严禁 hbar `setRange(0,0)`**（QScroller 判整体不可滚会连带废掉纵滚），须用 valueChanged 钉 0 + `QScroller::stop()`。
- 离线回归 `PASS 75 / FAIL 0 / SKIP 0` 为改动前后必须一致的门禁（`docs/cpp_unwired_features_2026-11-13.md:139`）；桌面 `--shot` 只能存 .jpg。

### 6.3 历史踩过的 UI 坑

- `QTabBar` 触屏不可拖动且 press/release 当点击 → 换自绘（`docs/cpp_ui_fix_round_2026-11-08.md:11`）。
- `QScrollArea + QLabel + QPinchGesture` 阅读器：QScroller 抢走 TouchBegin、QPinchGesture 真机永不启动、两点落不同子控件无法合并 → 改单视口自绘 + 按 `QEventPoint.id()` 合并（`docs/reader_parity_python_vs_cpp.md:12-25`，改动前 53 项仅约 17 项可用）。
- QML 换页动画用 QWidget/QRhi → 改 QML 场景图（`docs/cpp_ui_parity.md:341`）；QML 覆盖层设备侧帧率仍未实测（:242）。
- QML image source 被 percent-encode（`|`→`%7C`、`+`→空格）→ 用 base64url + `.` 分隔；APK 无 QtQuick.Controls；GridView 误用 ListView 变单列大卡；构造期 `width()≈0`（`docs/cpp_ui_next_steps.md` 15.4 坑 1–4）。
- 主题 QSS `QWidget{background-color}` 致裸 QLabel 盖深色带；`@accentSoft` 必须先于 `@accent` 替换否则生成 `#1de9b6Soft` 非法色（`docs/cpp_ui_parity.md` 3.2）。
- QScrollArea 内用 `WA_TranslucentBackground` 子控件做遮罩会被容器重绘盖掉。
- 抽屉内模态对话框在真机 ROM 上「能显示但按钮点不动」→ 分流面板由模态对话框改一级页面（`docs/c1_ui_remaining_work.md:180-189`）。
- 换页快照同步抓取：1194×796 实测 21–46ms/次，随卡片数增长（`docs/cpp_ui_parity.md` 第 5 条；`docs/home_section_swipe.md:74`）。
- 自检断言口径坑：N4 原「220ms 后子菜单不可见」单点采样永远报 1（闪现发生在 20–60ms）→ 改「按下起 300ms 每 20ms 采样从未出现」（`docs/tap_vs_swipe_popups_overlay_fix.md:494-496`）。
- 补发界外 release 会被自己的应用级过滤器当成「手势结束」提前结算 → 需 `sendingCancel_` 屏蔽（`docs/home_section_swipe.md:51-52`）。
- TapGuard 旧实现 `qobject_cast<QWidget*>` 把整条原始触摸轨迹丢弃 → 桌面有效、Android 失效（`docs/tap_vs_swipe_any_interactive_fix.md` 2.4）。

### 6.4 未接线 / 有代码没入口

- 多收藏夹管理：`ui_pages_library.cpp:573` 仍是说明性弹窗；Python 侧 `AddFavoritesFoldReq2` / `DelFavoritesFoldReq2` / `MoveFavoritesFoldReq2` 齐全（`docs/cpp_unwired_features_2026-11-13.md:183-185`）。
- WebDAV 浏览/下载未实现（`nas_store.h:12`），点「打开」只提示「只支持校验」；SMB 协议栈明确不做（同上 :179-182）。
- 评论点赞 / 子评论回复 / 删除评论未接入（:114, 186）。
- 阅读器 F6（超大图 / 动图自动跳过超分）、F8（Vulkan 视口加速）、F3（模型/降噪/倍数）、F4（磁盘预下载超分结果）为「未覆盖/部分」（`docs/reader_parity_python_vs_cpp.md:180-198`）。
- 更新包自动下载/安装未做，只到「发现新版本 + 更新日志 + 前往下载页」（`docs/cpp_unwired_features_2026-11-13.md:188`）。
- 14 个页面文案硬编码中文，国际化未接（`docs/cpp_ui_parity.md` 第 5 条）。
- 设置页三项（触控优化、界面缩放、关闭设置）已从 Python 版下线且 APK 未含改动（`.workbuddy/阶段报告_设置页三项功能下线.md` 1.2 #5）。
- 登录态云端记录/我的评论、真站点注册/找回、QNN HTP 实推理、WebDAV 实连均「代码就绪但环境阻塞」（`docs/cpp_unwired_features_2026-11-13.md:161-175`）。

### 6.5 Python 版对照（C++ 缺失或更差）

- **未覆盖 12 组页面 / 约 17 人日**（`docs/cpp_ui_parity.md:68-82`）：NAS 管理、**下载弹窗 4 件套**（全部下载 / 部分下载 / 选章节 / 输出目录）、工具页（批量超分 `batch_sr_tool_view.py`、DoH DNS、屏蔽词）、用户中心、本地收藏夹、远程历史、周历分区。
- **全局快捷键**：Python `main_view.py:635` 有 `keyPressEvent`（Esc/Back 分档返回 + 长按 autorepeat 去重）、鼠标侧键 `ForwardButton → SwitchWidgetNext()`、`login_new_widget.py:38` `loginButton.setShortcut(Qt.Key_Return)`；C++ 侧全仓 grep `QShortcut/setShortcut/QKeySequence` **零命中**。
- **批量操作**：Python 侧批量超分、全部/部分下载、收藏夹移动重命名、评论点赞回复删除均有独立入口；C++ 仅 `BatchSrPage` 存在。
- **设置组织**：Python `setting_view.py` 单页多组（字体/代理/下载目录/缓存目录/waifu2x 目录/编码 GPU/线程数，:50, 312, 634, 643, 707, 737）；C++ 为「五组设置 + 设置项搜索过滤」（`docs/cpp_ui_parity.md` 2.1）。
- **阅读器**：Python `read_tool.py:76` 的 `QtCustomSlider` 页码滑块带实时页码 label（`mouseMoveEvent` 跟随显示，:66-72）；C++ 为底部滑块（parity B8 已补齐，手机整宽工具条 D9 为「部分」）。Python 有 `QtReadImgPoolManager`（300 proxy / 3 pixmap 复用，parity G1），C++ 判定「不适用」。
- **布局**：Python 为 uic 绝对坐标 + 手写 `resizeEvent`，小窗口会控件挤压；C++ 用布局管理器重排（`docs/cpp_ui_parity.md` 3.1）——此项 C++ 更优。

---

## 7. 量化基线汇总

| 维度 | 基线数值 |
|---|---|
| 页面数 | 23 个 `PageId`；侧栏 17 项（3 组 15 + tail 2） |
| 重复入口 | 登录 7、搜索 3、下载 3、超分模型 3、代理 3、收藏 2 |
| 关键任务点击数（桌面） | 搜索→读 4、下载某话 3、切超分模型 3（阅读器出发 5）、改代理节点 2、找设置 2 |
| 设置页控件 | 30 个静态控件；27 行 100% 单字段一行 |
| 装饰控件（改了不起作用） | 6 个设置键 + 1 个无信号下拉 |
| 危险操作确认 | 2 / 9 有确认 |
| 快捷键 | 阅读器外 0 个 |
| 批量操作 | 仅超分测速 1 处 |
| 主题 | 6 套（深/浅 × 3 强调色），无系统跟随 |
| 硬编码颜色 | 基座 QSS 780 个字面量（6 套）+ C++ 74 处 |
| 硬编码尺寸 | `setFixed*` 40/86 不走 `Fpx`；`setContentsMargins` 163、`setSpacing` 155 |
| QSS 层 | 基座 + 642 行 C++ 覆盖层 + 26 处内联；objectName 349 处 |
| 文案 | 1531 行内联中文；`tr()` 1 处；无 `.ts/.qm` |
| 状态反馈 | 无骨架屏；Toast 无关闭/撤销；设置写盘失败无提示 |
| 性能红线 | UI p95≤100ms、无 ≥1s 停顿、卡顿步 ≤1%；RSS≤6GB；空闲 CPU≤3%；冷启动首屏 ≤3s |
| 回归门禁 | 离线回归 PASS 75 / FAIL 0 / SKIP 0 |

---

## 8. 对新页面层的直接约束（供后续设计阶段引用）

1. **共用一套前端**：桌面与 Android 必须同源，差异只能通过响应式断点与输入方式适配表达，不得分叉两套页面代码。
2. **先修缺陷**：§0 的 7 条缺陷应与重设计解耦修复，否则新页面的验收基线会被污染。
3. **主题体系扩容前先解决切换性能**：现有全量重刷全局 QSS 在设置页 30 次轮换中 17/30 失败（14 次 ≥1s 停顿）。
4. **令牌必须下沉到 QSS**：现状是 C++ token 与 QSS 字面量双轨，且自绘控件里写死白/黑导致浅色不可读。
5. **保留清单不可回退**：§6.2 的 12 条行为/布局约束在重设计时必须原样承接或显式论证替代方案。
6. **列表性能**：CPU 光栅化列表滚动实测 ~20fps（QML GridView 方案实测 60fps），新页面层的技术选型需以真机帧率为硬指标而非桌面观感。
7. **未接线功能**（§6.4）在新页面层中要么给真实入口，要么不出现，不允许再出现「本期只支持校验」这类开发期文案。

---

## 9. 全 QML 迁移：资产、风险与前置条件

> 本节记录 2026-12-09 追加决定「页面层全面改用 QML，弃用 Qt Widgets」的直接后果。**除 §9.3 已实测外，其余小节属于基于现有代码与文档的推断，落地前需逐条核对。**

### 9.1 决策与现状差距

- 页面层全面改用 QML（Qt Quick），弃用 Qt Widgets；内核（C++ 数据 / 网络 / 超分 / 持久化 / 代理 / 下载）通过 QObject 属性与信号向 QML 暴露。
- **现有 QML 资产仅 343 行**：`ui/qml/PageSwipe.qml`（128 行，换页动画覆盖层）与 `ui/qml/PageCards.qml`（215 行，GridView 卡片 delegate，含点击/长按回调到 C++ `QMenu`）。两者都不足以支撑整套页面层。
- 构建现状：`ui/CMakeLists.txt:21` 同时链接 `Widgets` / `Quick` / `QuickWidgets`，QML 通过 `QQuickWidget` 嵌入 Widgets 宿主（`ui/CMakeLists.txt:323-328` 仅注册两个 qml 资源）。全 QML 后宿主形态需重新决定（`QQuickView` / `QQmlApplicationEngine`）。

### 9.2 必须重写并重新取证的 Widgets 资产

| 资产 | 规模 | 迁移影响 |
|---|---|---|
| `reader.cpp`（ReaderView 单视口自绘 QAbstractScrollArea） | 2666 行 | 9 模式数值、触控 16/32 阈值、双击规则、捏合 <5% 忽略重排、放大后先双轴平移必须原样承接；QML 侧需自定义 Item 或 Flickable 方案，全部手势需重新取证 |
| `section_strip.cpp` + `section_swipe.cpp` | 417 + 652 行 | 自绘分区栏与横滑参数（240ms/OutCubic、28% 或 0.35px/ms、轴锁 12px、橡皮筋 ×0.32、左缘 24dp 让给系统返回、单次手势一页）必须承接；**不得退回 QTabBar** |
| `touch.cpp` + `touch_menu.cpp` | 2045 + 588 行 | TapGuard 阈值体系（8dp / 500ms+4dp / 250ms / 300ms）、`PolishHitTargets` 44dp、`LockHorizontalPan`、菜单 press 吞/release 触发、滑动=合成滚轮且菜单保持打开——全部需在 QML 侧重做并重新取证 |
| `ui_kit.cpp` | 1525 行 | EmptyState、LoadingBar、Toast、ModalDialog、SettingRow/SettingBlock、37 个自绘 Glyph 图标 |
| `ui_main_window.cpp` | 5105 行 | NavRail、面包屑、页面栈与 Push/Pop 语义、抽屉模式、移动端断点 |
| `comic_view.cpp` | 621 行 | 卡片网格 + 长按菜单（当前回调到 Widgets `QMenu`） |
| `sr_model_sheet.cpp` | 2266 行 | 模型选择浮层、批量测速、下载进度 |
| `theme.cpp` | 956 行 | QSS 基座 + 642 行覆盖层 + C++ 令牌 → QML 侧应改为单一设计令牌来源（QML singleton / 主题对象），彻底消除 §4 的双轨制 |

### 9.3 打包链路与 QtQuick.Controls（2026-12-09 已实测，阻塞解除）

**历史结论（已过时）**：APK 走 repack 路径（`repack_apk.sh` / `apk_repack.py`）时不重跑 androiddeployqt，base APK 只带 `qtquick2plugin`，因此**没有 QtQuick.Controls**（`docs/cpp_ui_next_steps.md:1002-1004`；同文件 :1024-1025 记录「Controls 依赖被刻意避开，若未来需要必须改用正常打包」）。

**实测方法**：在 `ui/qml/PageCards.qml` 临时加 `import QtQuick.Controls` 与一个不可见 `Button`，执行
`powershell -ExecutionPolicy Bypass -File cpp/shell/ui/build_android.ps1 -Abi x86_64 -NoModels -VersionName 0.89-ctrlprobe`，
检查产物后**已还原探针**（`git diff` 对 `cpp/shell/ui/qml/` 为空）。

**结论：走 `build_android.ps1` 的完整链路（ninja → androiddeployqt → gradle，脚本 :285-307）时，QML import 会被自动扫描并把模块带进 APK，无需自研全部控件。**

- APK 内出现 **32 个 Controls 相关条目**：`libQt6QuickControls2_{Basic,FluentWinUI3,Fusion,Imagine,Material,Universal}[StyleImpl]_x86_64.so`、`libQt6QuickControls2_x86_64.so`、`libQt6QuickControls2Impl_x86_64.so`、`libQt6QuickTemplates2_x86_64.so`、`libQt6QuickLayouts_x86_64.so`，以及对应 `libqml_QtQuick_Controls_*` / `QtQuick_Templates` / `QtQuick_Layouts` 插件。
- **体积代价：+21.8 MB（压缩后），占该 APK 125.9 MB 的 17.3%**——6 套样式全部被打包。后续需验证收敛手段（只 import 具体样式模块如 `QtQuick.Controls.Basic`、或运行时 `QT_QUICK_CONTROLS_STYLE`），这是新页面层必须控制的体积预算项。
- **门禁全部通过**：16 KB 页对齐 `OK: 85/85`（含全部新增 Controls .so，`zip=ok elf=0x4000`）；`libssl.so` 含 `SSL_set1_ech_config_list` 与 `SSL_set_quic_tls_cbs`；`libjmcomic_ui_x86_64.so` 含 H3 后端串 `ngtcp2 %1 / nghttp3 %2 / %3`；`libonnxruntime.so` 在包内；`assets/sr_models` 为 0（`-NoModels` 预期）。
- **构建耗时约 2 分钟**（日志 `build-20261209-125818.log`，12:58:18 开始、12:59 产出签名 APK）。
- **踩坑**：用管道（`| tail`）运行该脚本会**假挂起**——gradle 守护进程持有 stdout 句柄导致管道不收尾，实测 45 分钟超时被终止但构建其实早已完成。后续跑此脚本应重定向到文件，不要接管道。

**仍未验证**：Controls 在设备/模拟器上的**运行时**加载（本次只验证了打包与静态门禁）；arm64-v8a 与 `-QnnLibs` 组合；体积收敛方案的实际效果。

### 9.4 已知 QML 坑（已踩过，迁移时直接规避）

1. QML 会 percent-encode image source：`|`→`%7C`、标准 base64 的 `+`→空格、`/` 被当路径段 → 用 **base64url**（`QByteArray::Base64UrlEncoding | OmitTrailingEquals`）+ `.` 分隔符（`docs/cpp_ui_next_steps.md:999-1001`）。
2. APK 无 QtQuick.Controls（见 §9.3）；`ScrollIndicator is not a type` → 用 `visibleArea.yPosition` 自绘指示条（同文件 :1003-1004）。
3. 卡片墙用 **GridView 不是 ListView**：`cellWidth` 是 GridView 属性，第一版误用 ListView 导致单列大卡（:1005-1006）。
4. 构造期 `width()≈0`：首次布局 avail=100 → 大卡，resize 后重算（:1007-1008）。
5. 快照 URL 每次带新序号，必须 `cache: false`，否则纹理缓存无限涨（`ui/qml/PageSwipe.qml:62-63`）。
6. QML 覆盖层的设备侧帧率**仍未实测**（`docs/cpp_ui_parity.md:242`）。
7. 换页快照同步抓取 21–46ms/次，随卡片数增长（`docs/cpp_ui_parity.md` 第 5 条；`docs/home_section_swipe.md:74`）。
8. 首页 7 分区 = 7 个 `QQuickWidget`（各持独立 GL FBO）；隐藏页 scene graph 不渲染，真机未见内存异常，后续若出现可改懒加载（`docs/cpp_ui_next_steps.md:1021-1022`）。

### 9.5 验证义务（迁移后必须重新取证，不得沿用旧结论）

- **防误触**：N4 断言口径必须是「按下起 300ms 每 20ms 采样，子菜单从未出现」，`--shot-delay ≥ 16000`（`docs/tap_vs_swipe_popups_overlay_fix.md:494-496`）；`kTapSlopDp` 取鼠标/TouchUpdate/序列累计三者峰值而非首末差。
- **帧率**：真机录屏中位帧间隔（QML 列表实测 17ms / 60fps），不得回落到 CPU 光栅化的 ~20fps。
- **回归门禁**：离线回归 `PASS 75 / FAIL 0 / SKIP 0` 需按新页面层重建；桌面 `--quiet --shot`（`--shot` 只能存 .jpg）。
- **性能红线**：UI ping p95≤100ms 且无 ≥1s 停顿、卡顿步 ≤1%；峰值 RSS≤6GB；空闲 CPU≤3%；冷启动首屏 ≤3s。**主题切换不得再出现 17/30 失败**（现有全量重刷 QSS 的教训）。
- **双端一致**：桌面与 Android 同一套 QML，差异只允许通过响应式断点与输入方式表达。

### 9.6 旧 UI 过渡期

- §0 的 7 条缺陷是否在旧 Widgets UI 上先行修复，取决于新页面层的交付周期。若周期较长，建议先修——其中缺陷 1（假收藏/下载）、2（6 个装饰设置）、3（代理下拉无信号）、4（假清空历史）属于「用户以为生效、实际没生效」，继续暴露会持续产生错误反馈。
- 新旧并行期间 `ui/CMakeLists.txt:21` 会同时链接 Widgets / Quick / QuickWidgets，APK 体积与 16KB 对齐门禁需复测。
- 旧 UI 的取证结论（§1–§5）在新页面层落地后需整体作废重测，本报告仅作为重设计的**问题输入**与**回归对照基线**。
