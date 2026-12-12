# 动画全场景覆盖审查报告

- 日期：2026-12-12
- 审查目标：动画全场景覆盖（页面状态 / 交互 / 异常边界 / 环境适配 / 可访问性）
- 审查对象：`cpp/shell/qmlui/`（当前唯一前端）
- 审查方式：静态全量阅读 `qml/`（43 个 `.qml`）、`core/`（Theme / 各 ViewModel / Regression）、`main.cpp`、`CMakeLists.txt`、`tests/` 与 `tools/` 门禁脚本
- 文档状态：**静态审查，未做运行时验证**。标注「需实机验证」的条目以录屏 / 回归结果为准。

---

## 0. 结论摘要

1. 当前前端只有 QML 一套：Widgets 页面层已在 `fe75526 refactor: delete the widget page layer` 删除。`cpp/shell/ui/` 只剩内核文件与构建产物，旧的 `motion.*` / `page_transition.*` / `ui_kit.*` / `ui_main_window.*` 均已不存在，`cpp/shell/reader.cpp` 只属于 `c1shell` 目标（其 `JM_UI_MOTION` 分支已是死代码）。
2. 全站动效声明只有 **12 处**（StackView Transition 6 + `Behavior on` 4 + 显式动画 2），另有 BusyIndicator 9 处、ProgressBar 3 处、Timer 4 处（其中 2 处为测试工具）。`ColorAnimation` / `PropertyAnimation` / `ParallelAnimation` / `states` / `transitions` / `AnimatedImage` / 弹层 `enter`·`exit` / 涟漪 **全部为 0**。
3. 三处硬伤：
   - **P0**：阅读器点击/键盘/滑块翻页与首页分区点击的 Pager 过渡疑似被自身绑定吞掉（硬跳 + `from == to` 空动画），只有手势路径有动画；
   - **P0**：没有任何全局动效开关，`--no-anim` 能力丢失，`Theme.duration*` 是 `CONSTANT` 运行时不可改；
   - **P0**：完全不支持系统「减少动效」。
4. 旧层 `docs/cpp_motion_design.md` 定义的状态过渡（交叉淡出 / 封面淡入 / 涟漪 / 工具条滑入滑出 / Toast 落位）在 QML 层大面积未承接。

| 维度 | P0 | P1 | P2 | 小计 |
|---|---|---|---|---|
| 1 页面/组件状态 | 0 | 3 | 3 | 6 |
| 2 交互场景 | 1 | 4 | 3 | 8 |
| 3 异常与边界 | 0 | 3 | 4 | 7 |
| 4 环境适配 | 2 | 2 | 2 | 6 |
| 5 可访问性 | 0 | 4 | 1 | 5 |
| **合计** | **3** | **16** | **13** | **32** |

---

## 1. 现状取证

### 1.1 动效基础设施

| 项目 | 现状 | 证据 |
|---|---|---|
| 时长令牌 | `durationFast=120` / `durationBase=180` / `durationSlow=240`，**均为 `CONSTANT`** | `core/theme.h:71-73,140-142` |
| 缓动曲线 | Theme **不提供**曲线令牌，全部硬编码在 QML | `AppShell.qml:168-180`、`AppSwitch.qml:33`、`Pager.qml:239`、`Skeleton.qml:30` |
| 曲线一致性 | OutCubic 与 Linear 混用（4 处未指定 easing，退化 Linear） | `AppShell.qml:183,186`、`PageReader.qml:160,216`、`ComicGrid.qml:62` |
| 动效开关 | **无**（无 `motionEnabled` / `reducedMotion` / `motionScale`） | `core/theme.h` 全文、`core/vm_settings.h:16-32` |
| 命令行开关 | 仅 `--page/--smoke/--shot/--size/--regress`；未知参数致命退出 | `main.cpp:123-140,162` |
| 减少动效检测 | **无**（`QStyleHints` 仅用于 `colorScheme`） | `core/theme.cpp:82-87,97-108` |
| 低性能降级 | **无**（未设 graphics API、无软件渲染回退、无限循环动画不止） | `main.cpp` 全文 |
| 主题切换过渡 | **无**（`Rebuild()` 末尾单次 `emit changed()`，全量瞬时重求值） | `core/theme.cpp:236` |
| 动效回归覆盖 | **零**（`Regression.qml` 无 anim/opacity/transition/duration 断言） | `qml/Regression.qml` 全文 |

### 1.2 动效声明全量清单（12 处）

| # | 位置 | 类型 / 属性 | 时长 | 曲线 | 触发 |
|---|---|---|---|---|---|
| 1 | `AppShell.qml:166-169` | `pushEnter` / x | 180 | OutCubic | `Nav.push` |
| 2 | `AppShell.qml:170-173` | `pushExit` / x | 180 | OutCubic | `Nav.push` |
| 3 | `AppShell.qml:174-177` | `popEnter` / x | 180 | OutCubic | `Nav.pop` / Esc / 返回键 |
| 4 | `AppShell.qml:178-181` | `popExit` / x | 180 | OutCubic | 同上 |
| 5 | `AppShell.qml:182-184` | `replaceEnter` / opacity | 180 | **Linear** | `Nav.go`（`stack.replace`） |
| 6 | `AppShell.qml:185-187` | `replaceExit` / opacity | 180 | **Linear** | 同上 |
| 7 | `AppSwitch.qml:32-34` | `Behavior on x` | 120 | OutCubic | `checked` 变化（含程序化同步） |
| 8 | `ComicGrid.qml:62` | `Behavior on opacity`（滚动条） | 120 | **Linear** | `moving` 变化 |
| 9 | `PageReader.qml:160` | `Behavior on opacity`（顶工具条） | 120 | **Linear** | 中间点击 / 菜单 |
| 10 | `PageReader.qml:216` | `Behavior on opacity`（底工具条） | 120 | **Linear** | 同上 |
| 11 | `Skeleton.qml:27-31` | `SequentialAnimation on x` | **1200（硬编码）** | InOutQuad | `running` |
| 12 | `Pager.qml:234-240` | `NumberAnimation` / `_offset` | 240 | OutCubic | `goTo` / `_resync` / index 变化 |

> 另有：BusyIndicator 9 处（`AppButton:70`、`PageSearch:120/135`、`PageDetail:316`、`PageReader:185/342`、`PageLibrary:153`、`PageComments:37`、`PageCategory:66`）、ProgressBar 3 处（`PageSr:230`、`PageNas:258`、`PageAbout:153`）、Timer 4 处（`ToastHost:70`、`PageSr:34`、`Main:45`、`Regression:68`）。

---

## 2. 未覆盖场景清单

> 编号规则：`S`=状态，`I`=交互，`E`=异常边界，`V`=环境适配，`A`=可访问性。每条按「场景—当前表现—期望表现—影响等级—补齐建议—验收标准」记录。

### 2.1 页面 / 组件状态（默认、加载、空态、错误、禁用、只读）

#### S-01 加载 / 空态 / 错误 / 内容 四态切换全部硬切 — **P1**

- **场景**：首屏加载→内容、搜索→结果/空态/错误、收藏/历史/评论/详情/阅读器的状态切换。
- **当前表现**：15 个页面一律用 `visible:` 布尔硬切，无任何 opacity 过渡（`PageHome.qml:69-107`、`PageSearch.qml:115-155`、`PageLibrary.qml:120-175`、`PageComments.qml:37-51`、`PageDetail.qml:312-332`、`PageReader.qml:334-364` 等）。旧层「结果区交叉淡出 180ms / 封面淡入 180ms / chips 组交叉淡出 120ms」（`docs/cpp_motion_design.md:95-103`）未迁移。
- **期望表现**：内容替换有 120–180ms 淡入淡出；加载→失败的收束有明确动效，不出现「闪一下」。
- **影响等级**：中（状态跳变易被误读为卡顿/闪烁）。
- **补齐建议**：内容容器与 `EmptyState` 加 `Behavior on opacity`（`Theme.durationFast`），并加首次出现淡入；或统一用 `states`/`transitions` 表达四态。
- **验收标准**：`--regress` 新增「状态切换期间 opacity 连续变化」断言；录屏逐帧检查无 0 帧硬切。

#### S-02 加载态结束瞬间消失，样式自带的淡出被截断 — **P1**

- **场景**：任何 `BusyIndicator` 结束（请求返回/失败/取消）。
- **当前表现**：9 处 `BusyIndicator` 同时绑 `running` 与 `visible`，控件整体立即隐藏；Qt Basic `BusyIndicator.qml:28` 自带的 250ms `OpacityAnimator` 实际不会播放，且该 250ms 绕开了 Theme 的 120/180/240 体系。
- **期望表现**：停止时先淡出再隐藏，时长受 Theme 管辖。
- **影响等级**：中。
- **补齐建议**：改 `opacity` + `Behavior` + `visible: opacity > 0`（同 `PageReader.qml:159-160` 工具条做法）；自绘 contentItem 接管时长。
- **验收标准**：加载结束 200ms 内无「瞬灭」；全站无样式层硬编码时长。

#### S-03 更新包下载的不确定态进度条无任何视觉 — **P1**

- **场景**：总大小未知（`Update.total` ≤ 0）时的更新包下载。
- **当前表现**：`PageAbout.qml:153-175` 用自定义 `contentItem` 覆盖了 Basic 的 `ProgressBarImpl`，导致 `indeterminate: Update.total` 控制的分支完全失效，未知总大小期间显示一条静止空条。
- **期望表现**：未知总大小时有可见的不确定态动效。
- **影响等级**：中（弱网/大包场景下用户无法判断是否在下载）。
- **补齐建议**：自绘 contentItem 内补循环位移条（走 `Theme.durationSlow`），或按已收字节估算。
- **验收标准**：总量未知时进度条可见运动；`--regress` 增加对应断言。

#### S-04 进度条无补间，弱网下呈阶梯状 — **P2**

- **场景**：超分测速、下载队列、批量超分、NAS 传输。
- **当前表现**：`PageSr.qml:34-42` 500ms 轮询 + `:236` 直接绑 `Sr.bench.done`；`PageDownloads.qml:111`、`PageBatchSr.qml:274`、`PageNas.qml:258-279` 宽度直绑百分比，无插值。
- **期望表现**：进度变化有约 120ms 平滑。
- **影响等级**：低。
- **补齐建议**：进度值加 `Behavior`（避免给高频信号直接加，防止掉帧）。
- **验收标准**：进度变化连续无跳格。

#### S-05 骨架屏仅覆盖 2/17 页，且自身有 4 个缺陷 — **P2**

- **场景**：首屏/列表加载中的占位。
- **当前表现**：仅 `PageHome.qml:78,88-90` 与 `PageSr.qml:305-308`；`Skeleton.qml` 存在：时长 1200ms 硬编码不走 Theme（`:30`）、`running=false` 时 `opacity` 硬切（`:25`）、页面隐藏后 `loops: Infinite` 仍在跑（`:28-29`）、`from/to` 绑 `parent.width` 但 resize 不重启（`:30`）。
- **期望表现**：骨架屏覆盖主要列表页；时长走 Theme；隐藏即停；停止时淡出。
- **影响等级**：低。
- **补齐建议**：`duration` 改为 Theme 派生；`running: root.visible && root.running`；`visible: opacity > 0` + `Behavior on opacity`。
- **验收标准**：后台页面无动画在跑（QML profiler 或 regress 断言 `running === false`）。

#### S-06 禁用 / 只读态无过渡，且禁用态开关仍播放滑块动画 — **P2**

- **场景**：按钮禁用、开关禁用、下拉只读、滑块只读、列表行不可点、焦点环出现。
- **当前表现**：`AppSwitch.qml:22` 禁用只改 opacity，`:32-34` 的 `Behavior on x` 无 `enabled:` 守卫，程序化同步（`PageSettings.qml:127-130`、`PageProxy.qml:161-183`）时禁用开关照样滑；`AppButton.qml:23,44-50`、`AppIconButton.qml:27,43`、`AppCombo.qml:44,53`、`AppSlider.qml:16,100` 的禁用/只读颜色全为瞬切；焦点环 `visible: visualFocus` 瞬现。
- **期望表现**：禁用态不播放动效；颜色与焦点环变化有 120ms 过渡。
- **影响等级**：低。
- **补齐建议**：`Behavior on x { enabled: control.enabled; ... }`；颜色加 `ColorAnimation`。
- **验收标准**：禁用态开关切换不滑动；焦点环出现有淡入。

### 2.2 交互场景（悬停、按下、点击、拖拽、切换、展开/收起、滚动、路由切换）

#### I-01 阅读器/首页的 Pager 翻页过渡疑似被自身绑定吞掉 — **P0（需实机验证）**

- **场景**：阅读器点击两侧翻页、键盘左右键/空格、页码滑块跳页、首页分区栏点击切换。
- **当前表现**：`PageReader.qml:387-393` 的 `jumpTo()` 先写 `page.current`，触发 `Pager.qml:89` 的 `currentIndex` 绑定同步重求值；`Pager.qml:242-247`（此时 `_selfMove === false`）执行 `anim.stop(); _offset = _xFor(...)` 硬跳；随后 `goTo(同索引, true)` 因 `index === currentIndex`（`:160`）不再赋值，`anim.from = anim.to = target`（`:170-172`）跑 240ms 空动画。首页分区点击同理（`PageHome.qml:38`）。另：`goTo` 内 `pager.currentIndex = index`（`:161`）会解除外部绑定，行为会随「是否发生过手势翻页」而变化；`goTo` 在 `_offset === target` 时仍空跑 240ms。
- **期望表现**：所有翻页入口（点击两侧、键盘、页码滑块、分区栏）都有 240ms OutCubic 位移过渡，与手势路径一致。
- **影响等级**：高（最高频交互无过渡；手势有、点击无，观感不一致）。
- **补齐建议**：`jumpTo()` 改为先 `goTo()` 再同步 `page.current`；或 Pager 内部用 `Binding` 保持 `currentIndex` 绑定不被解除，并在外部赋值路径同样走动画；`goTo` 增加「已在目标位则跳过」短路。
- **验收标准**：桌面与真机录屏确认点击/键盘/滑块翻页均有位移过渡；`--regress` 断言翻页后 `anim.running === true` 且 `_offset` 连续变化；重复跳到当前页不触发空动画。

#### I-02 悬停 / 按下 / 点击均无反馈动效 — **P1**

- **场景**：桌面鼠标悬停、触屏按下、卡片/按钮点击。
- **当前表现**：全站无 hover 视觉（`AppSwitch.qml:13` 开了 `hoverEnabled` 却无任何 hover 表现；`AppButton`/`AppIconButton` 未开）；按下仅颜色瞬切（`AppButton.qml:44-50`、`AppIconButton.qml:27`、`AppListRow.qml:25`）；`ComicCard.qml:64-71`、`AppChip.qml:29-33` 连 pressed 着色都没有。旧层 320ms 涟漪（`docs/cpp_motion_design.md:72-80`）未迁移。
- **期望表现**：按下 90–120ms 内有可见反馈（底色/缩放），桌面端有 hover 过渡；触屏滑动时不误触发。
- **影响等级**：中（触控设备缺少按下确认感）。
- **补齐建议**：卡片按下 0.975 缩放 + 底色（90ms）、按钮 pressed 底色 `ColorAnimation`；桌面端加 hover 底色过渡。
- **验收标准**：按下 100ms 内有可见变化；滑动列表时不误触发。

#### I-03 弹层 / 菜单 / 确认框 / 下拉框瞬开瞬关 — **P1**

- **场景**：卡片长按菜单、排序菜单、阅读器菜单、批量下载面板、收藏夹对话框、NAS 节点表单、确认框、下拉框 popup。
- **当前表现**：项目未定义任何 `enter`/`exit`（`ConfirmDialog.qml`、`AppCombo.qml:78-97`、`PageHome.qml:110-126`、`PageSearch.qml:157-169`、`PageReader.qml:251-331`、`PageDetail.qml:262-309`、`PageLibrary.qml:257-467`、`PageNas.qml:341-462`）；Qt Basic 的 `Popup.qml:31`/`Dialog.qml:53` 本身也不定义 enter/exit。
- **期望表现**：遮罩 180ms 淡入 + 面板 10px 落位；关闭 120ms 反向。
- **影响等级**：中。
- **补齐建议**：为 `ConfirmDialog` 与 `AppCombo` 补 `enter`/`exit` Transition，其余 Menu/Dialog 统一封装。
- **验收标准**：打开/关闭均有 ≥120ms 过渡；危险确认框默认焦点仍在「取消」（`Regression.qml:359,687` 不得回退）。

#### I-04 Toast 无进出场动画，且队列实现会重置所有计时器 — **P1**

- **场景**：任意 Toast（成功/失败/撤销）。
- **当前表现**：`ToastHost.qml:14-16` 用 `Repeater { model: Toasts.items }`，而 `Toasts.qml:26/32/38` 每次 `show/dismiss/clear` 都整体替换数组，Repeater 全量销毁重建 delegate，`ToastHost.qml:70-74` 的 `Timer` 随之重启（已有 Toast 剩余时间被重置），并伴随瞬时闪动；同时无任何进出场动画。
- **期望表现**：新 Toast 180ms 落位 + 淡入，消失 120ms 淡出；队列增删不影响其他 Toast 的寿命。
- **影响等级**：中（Toast 停留时间错乱 + 闪动）。
- **补齐建议**：改用 `ListModel`（按 id `append`/`remove`）或把计时移入单例按 id 管理；delegate 加 opacity/y `Behavior` + `visible: opacity > 0`。
- **验收标准**：连续 show 3 条后 dismiss 其中一条，其余两条剩余时间不变、无闪动。

#### I-05 路由切换无守卫、无防抖，Immediate 与动画混用 — **P1**

- **场景**：快速连点导航、连续返回、抽屉/侧栏连续切换。
- **当前表现**：`AppShell.qml:112-134` 与 `Nav.qml:28-31` 无 `running`/`busy` 检查；`switchTab()` 先 `while (depth>1) pop(null, Immediate)` 再 `replace`（`:121-123`），会掐断进行中的 push/pop 过渡；`resetTo()` 全程 `Immediate`（`:127-134`），与 push/pop/replace 语义不一致。
- **期望表现**：过渡进行中连点不产生残影/错位页；同一语义只用一种过渡。
- **影响等级**：中。
- **补齐建议**：用 `StackView.busy` 守卫或过渡期间降级为 `Immediate`；`resetTo` 明确为「瞬切」或改用淡入。
- **验收标准**：连点导航 20 次无残影、无错位页；`--regress` 覆盖连点路径。

#### I-06 切换类选中态瞬切 — **P2**

- **场景**：chips 选中、主题/语言/强调色选择、侧栏导航高亮、底栏 tab 高亮。
- **当前表现**：仅 `AppSwitch` 有 120ms 滑块动画；`AppChip.qml:17-25`、`PageSettings.qml:49-54,68-73,99-104`、`AppShell.qml:264,274,281,323,330` 全部瞬切。
- **期望表现**：选中指示器有位移或颜色过渡（120–180ms）。
- **影响等级**：低。
- **补齐建议**：指示器 `Behavior on x` + `ColorAnimation`。
- **验收标准**：切换时有连续过渡。

#### I-07 展开 / 收起全站无动效 — **P2**

- **场景**：详情页批量条、下载页多选模式、侧栏/底栏宽度、分区栏自动滚动。
- **当前表现**：`PageDetail.qml:233`、`PageDownloads.qml:49`、`AppShell.qml:241,298`、`SectionStrip.qml:68` 均为瞬切；全站无折叠面板。
- **期望表现**：展开/收起有 180ms OutCubic 或至少淡入。
- **影响等级**：低。
- **补齐建议**：尺寸/透明度补间；注意布局形态变化必须立即成立（旧层结论，`docs/cpp_motion_design.md:126`）。
- **验收标准**：展开/收起连续过渡且不出现控件重叠。

#### I-08 滚动条覆盖不全且条件不完整 — **P2**

- **场景**：书架本地/历史、评论、NAS、超分、详情章节、阅读器滚动模式、批量超分。
- **当前表现**：仅 `ComicGrid.qml:54-63` 有自绘滚动条淡入淡出（120ms Linear，条件只含 `moving` 不含 `flicking`）；其余列表均无滚动条。
- **期望表现**：所有可滚动列表有统一滚动条，拖动与甩动都可见。
- **影响等级**：低。
- **补齐建议**：抽公共滚动条组件；条件改 `moving || flicking`。
- **验收标准**：所有列表滚动时滚动条可见并淡入淡出。

### 2.3 异常与边界（快速连点、中断、取消、回退、重复触发、弱网、超时）

#### E-01 无请求超时，加载动效可能无限期运行 — **P1**

- **场景**：弱网、黑洞代理、服务端不返回。
- **当前表现**：所有 ViewModel 的 `loading_`/`busy_` 只能靠内核回调清除；`HomeVm` 需两个请求都返回（`vm_home.cpp:112-118`），任一不返回则 `loading` 永久为 true，骨架屏无限 shimmer；`AppVm::busy_` 在 `SessionExpired`/`logout()` 路径不复位（`vm_app.cpp:99-127`），按钮 busy 自旋不结束。
- **期望表现**：弱网/黑洞代理下 15s 内进入错误态且动画停止；所有 busy/loading 在异常路径复位。
- **影响等级**：中（自旋动画永不结束，用户无从判断状态）。
- **补齐建议**：ViewModel 层加超时转错误态；异常路径统一复位 `busy_`。
- **验收标准**：断网/黑洞代理下 15s 内进入错误态且所有动画停止。

#### E-02 快速切换目标时旧响应覆盖新结果（无 token） — **P1**

- **场景**：详情页快速切换作品、分类页快速切换星期。
- **当前表现**：`DetailVm::open`（`vm_detail.cpp:73-89`）与回调（`:32-70`）不校验 albumId；`CategoryVm::loadWeekly`（`vm_category.cpp:43-50`）与回调（`:21-40`）不校验 day，先发后到的旧响应会覆盖新内容，界面闪回。
- **期望表现**：迟到响应被丢弃，界面不闪回。
- **影响等级**：中。
- **补齐建议**：加 generation token（可参照 `SearchVm` 的 `generation_`，`vm_search.cpp:36-39`）。
- **验收标准**：`--regress` 注入迟到响应，界面保持新目标且无闪回。

#### E-03 取消后仍可能被在飞回调改状态并弹成功提示 — **P1**

- **场景**：节点/线路测速中点击取消。
- **当前表现**：`ProxyVm::cancel()` 立即置 flag（`vm_proxy.cpp:211-217`），但内核稍后的 `NodesFinished` 仍会 `SetSelectedIp` 并 toast「节点测速完成，已选最优」（`:57-64`）。
- **期望表现**：取消即作废在飞结果，不再改状态、不弹成功提示。
- **影响等级**：中。
- **补齐建议**：加 cancel token，回调校验后丢弃。
- **验收标准**：取消后不再弹成功 toast、不改选中节点。

#### E-04 并发收藏的防连点失效 — **P2**

- **场景**：同时收藏多部作品时连点。
- **当前表现**：`ComicActions::pending_` 在 `FavoriteAddReady` 里整体 `clear()`（`vm_comicactions.cpp:20`）而非按 albumId 移除，多本并发时一本返回即放行另一本连点。
- **期望表现**：按作品维度防重入。
- **影响等级**：低。
- **补齐建议**：按 albumId 移除。
- **验收标准**：两本并发收藏时各自连点不重复发请求。

#### E-05 列表模型 reset 会打断任何入场动效 — **P2**

- **场景**：首页刷新、搜索新查询、收藏/历史切换。
- **当前表现**：`ComicListModel::setComics/clear` 走 `beginResetModel/endResetModel`（`comicmodel.cpp:109-115,127-135`），委托整体重建；`HomeVm::refresh()` 先清空 `sections_` 再发信号（`vm_home.cpp:87-93`）。
- **期望表现**：刷新不整块重建；追加走增量（`appendComics` 已是 `beginInsertRows`）。
- **影响等级**：低。
- **补齐建议**：能增量就增量；refresh 用 `refreshing` 覆盖态而非清空。
- **验收标准**：刷新时列表不整块重建闪动。

#### E-06 尺寸变化期间动画无落位兜底 — **P2**

- **场景**：拖动分页中窗口尺寸变化、软键盘弹出、窗口旋转。
- **当前表现**：`Pager._resync()` 在 `_phase !== 0` 时直接 return（`Pager.qml:175-180`），拖动中改尺寸不回正；StackView 过渡用 `stack.width` 作 from/to（`AppShell.qml:167-179`），过渡期间尺寸变化无落位兜底（旧层有「大于 8px 立即落位」）。
- **期望表现**：尺寸变化超过阈值立即落位，不出现错位/半页。
- **影响等级**：低。
- **补齐建议**：松手/过渡结束强制 resync；尺寸变化阈值落位。
- **验收标准**：运行中 resize、软键盘弹出后无错位。

#### E-07 页面销毁/隐藏时动画与轮询未显式停止 — **P2**

- **场景**：离开骨架屏页面、离开超分页、后台运行。
- **当前表现**：`PageReader.qml:40`、`PageBatchSr.qml:26` 的 `onDestruction` 只做业务清理；`PageSr.qml:34-42` 的 500ms 轮询 Timer 依赖绑定求值自动停；Skeleton 无限循环在隐藏页面仍跑。
- **期望表现**：页面不可见/销毁时不消耗动画与轮询。
- **影响等级**：低。
- **补齐建议**：`running` 统一绑 `visible`；`onDestruction` 显式停动画与 Timer。
- **验收标准**：后台页面无动画与轮询在跑。

### 2.4 环境适配（不同屏幕尺寸、暗黑模式、低性能设备、系统「减少动效」）

#### V-01 完全不支持系统「减少动效」 — **P0**

- **场景**：用户在系统中开启减少动效/移除动画（Android 动画缩放 0、桌面辅助功能）。
- **当前表现**：无 `prefers-reduced-motion` 等价物，无 Android `ANIMATOR_DURATION_SCALE` 读取；`QStyleHints` 仅用于 `colorScheme`（`theme.cpp:82-87,97-108`）。结果是 9 处自旋 + 无限 shimmer + 240ms 位移在系统关闭动效时照常播放。
- **期望表现**：系统开启「减少动效」后，位移/自旋/shimmer 全部停用，状态仍以静态形式可见。
- **影响等级**：高（前庭敏感用户；也是可访问性硬要求）。
- **补齐建议**：`main.cpp` 统一读取（Android 读 `Settings.Global.ANIMATOR_DURATION_SCALE`，桌面读系统设置或提供应用内开关），汇入 `Theme` 的动效开关。
- **验收标准**：系统减少动效开启时全站无位移/自旋/循环动画，且各状态仍可辨识。

#### V-02 全局动效开关能力丢失（`--no-anim` 不可用，时长为常量） — **P0**

- **场景**：动效回归对照、低性能设备、用户主动关闭动效。
- **当前表现**：`main.cpp:123-140` 只有 `--page/--smoke/--shot/--size/--regress` 五个选项，且 `parser.process()` 对未知选项致命（`:162`）；`Theme.durationFast/Base/Slow` 是 `CONSTANT`（`theme.h:71-73,140-142`），运行时不可改、不可按 `fontScale`/DPR 缩放；`vm_settings.h:16-32` 无任何动效项。旧 E2E 计划仍传 `--no-anim`（`tools/e2e/Run-Plan.ps1:104,113`，该套件已标记 RETIRED）。
- **期望表现**：提供 `--no-anim` 与设置项，关闭后所有动效退化为终值且逻辑等价。
- **影响等级**：高（无法做动效回归对照，无法响应用户诉求）。
- **补齐建议**：`Theme` 增 `motionEnabled`（NOTIFY `changed`）+ `--no-anim` + 设置页开关；所有动画时长统一走 `Theme.motionEnabled ? duration : 0`。
- **验收标准**：`--no-anim` 与设置开关下全部动效关闭且逻辑等价；`--regress` 在两种模式下均 PASS。

#### V-03 无低性能设备降级 — **P1**

- **场景**：低端机、软件渲染、高负载后台任务并行。
- **当前表现**：无帧率监测、无 `QQuickWindow::setGraphicsApi`/软件渲染回退、无动画预算（`main.cpp` 未设置任何渲染相关项）；无限循环动画不随负载停止。
- **期望表现**：低性能设备自动降级（关 shimmer、关位移、缩短时长），UI 不恶化。
- **影响等级**：中。
- **补齐建议**：启动按设备档位或实测帧率降级；与 V-02 的 `motionEnabled` 复用同一开关链路。
- **验收标准**：软件渲染/低端机下 UI p95 不劣于关闭动效的基线。

#### V-04 主题切换（深浅 / 强调色 / 系统跟随）整树瞬切 — **P1**

- **场景**：设置页切换主题/强调色、系统深浅色变化。
- **当前表现**：`Theme::Rebuild()` 末尾单次 `emit changed()`（`theme.cpp:236`），全属性共用一个信号，全量重求值 + 瞬时跳变；旧层有「整窗交叉淡出 180ms」盖住重排（`docs/cpp_motion_design.md:70`）。全站无 `ColorAnimation`。
- **期望表现**：切换有 180ms 过渡，无「闪一下」、无半新半旧。
- **影响等级**：中。
- **补齐建议**：切换时整窗截图叠淡出，或对主容器做交叉淡入。
- **验收标准**：切换主题/强调色/系统深浅变化时无闪烁。

#### V-05 时长不随屏幕尺寸 / DPR / 刷新率调整，多视口回归不覆盖运行时变化 — **P2**

- **场景**：不同分辨率/DPI/刷新率设备、运行时 resize。
- **当前表现**：时长为常量；`tools/regress_matrix.ps1` 只跑 6 个固定尺寸；`docs/mobile_desktop_test_gap_2026-12-11.md` A5 指出无运行时 resize/DPI 变化用例。
- **期望表现**：回归覆盖运行时 resize 与 DPI 变化；必要时按档位调时长。
- **影响等级**：低。
- **补齐建议**：回归加运行时 resize 用例；时长可按 DPR 档位缩放（需先解除 CONSTANT）。
- **验收标准**：resize 过程中无动画错位。

#### V-06 主题切换时开关「色/位不同步」 — **P2**

- **场景**：切换主题或强调色时正在显示/切换的开关。
- **当前表现**：`AppSwitch.qml:21` 轨道色瞬切，而滑块 `:32-34` 仍在 120ms 内滑动，观感半新半旧。
- **期望表现**：颜色与位移同步过渡。
- **影响等级**：低。
- **补齐建议**：轨道色加 `ColorAnimation`（同 S-06）。
- **验收标准**：切换主题/状态时无半新半旧。

### 2.5 可访问性（键盘操作、焦点管理、屏幕阅读器、动效降级）

#### A-01 页面切换无焦点管理 — **P1**

- **场景**：纯键盘用户连续 push/pop 导航、对话框关闭后回到页面。
- **当前表现**：`focus: true` 仅 `AppShell.qml:349`（根）与 `ConfirmDialog.qml:73`（「取消」）；StackView 换页后焦点可能留在已销毁项或回到根，Tab 起点不可预期。
- **期望表现**：进入新页焦点落到页面根或首个可交互项；返回时恢复上一页焦点。
- **影响等级**：中（纯键盘用户可用性）。
- **补齐建议**：页面根设 `focus: true` 并在 `StackView.onCurrentItemChanged` 时 `forceActiveFocus()`；返回时恢复。
- **验收标准**：键盘连续导航后 Tab 起点正确；`--regress` 断言 `activeFocus` 落点。

#### A-02 加载 / 进行中状态无屏幕阅读器标注 — **P1**

- **场景**：首屏加载、详情加载、评论加载、下载/超分进度。
- **当前表现**：9 处 `BusyIndicator`、3 处 `ProgressBar` 均无 `Accessible.role/name`（对比 `ToastHost.qml:30-32`、`EmptyState.qml:21-22` 已有）；读屏无法获知「正在加载/进度」。
- **期望表现**：加载开始/结束有可播报状态；进度条有 role/name 与当前值。
- **影响等级**：中。
- **补齐建议**：补 `Accessible.role/name`；加载开始与结束各发一次可播报事件（`AlertMessage` 或 Toast）。
- **验收标准**：读屏能播报「加载中」与「加载完成/失败」。

#### A-03 无动效降级路径（与 V-01 / V-02 同一根因） — **P1**

- **场景**：减少动效用户、键盘/读屏用户验证。
- **当前表现**：没有减少动效/关闭动效能力，键盘与读屏路径无法在无动画条件下验证。
- **期望表现**：减少动效开启后，键盘/读屏/焦点路径与有动画时完全一致。
- **影响等级**：中。
- **补齐建议**：随 V-01/V-02 一并落地，并在门禁中固定跑「动效开/关」两组。
- **验收标准**：两种模式下 a11y 用例均通过。

#### A-04 动画期间控件仍可交互、焦点环瞬现 — **P2**

- **场景**：阅读器工具条淡出中、按钮焦点移动。
- **当前表现**：`PageReader.qml:159,215` 工具条 `visible: opacity > 0`，淡出的 120ms 内按钮仍可点击；焦点环 `visible: visualFocus` 瞬现无过渡。
- **期望表现**：淡出期间不可交互；焦点环有淡入。
- **影响等级**：低。
- **补齐建议**：淡出期间 `enabled: false`；焦点环改 opacity + `Behavior`。
- **验收标准**：淡出中点击不触发动作。

#### A-05 可访问性与动效的自动化门禁缺失 — **P1**

- **场景**：改动动效后回归、多视口验证。
- **当前表现**：`tests/desktop/test_desktop_accessibility_i18n.py`、`test_desktop_accessibility_pages.py` 只做静态检查（`Accessible.name` / `qsTr` / `.ts` 完整性）；`qml/Regression.qml` 全文无 anim/opacity/transition/duration 断言；越界检查在遍历瞬间读几何（`regression.cpp:411-436`），动画进行中可能误报，只能靠 `regressIgnore` 人工豁免（`regression.cpp:397-399` + `Skeleton.qml:16`）。
- **期望表现**：动效与焦点时序有自动化断言；门禁不因动画误报。
- **影响等级**：中。
- **补齐建议**：新增动效断言（时长令牌、过渡 running、动效开/关两态、焦点落点）；越界检查加「动画进行中则等待落位或跳过」。
- **验收标准**：新增用例纳入 `--regress`，并在 `regress_matrix.ps1` 六个视口下全绿。

---

## 3. 已覆盖（本次不列为缺口）

| 项 | 现状 | 证据 |
|---|---|---|
| 页面路由位移 | push/pop 位移 + 同级 replace 淡入，180ms OutCubic，语义与旧层一致 | `AppShell.qml:166-187` |
| 手势分页 | 轴锁 12px、横向判据 dx 大于 1.2 倍 dy、橡皮筋 0.32、左缘 24dp 让位、28%/0.35px/ms 提交、240ms OutCubic；全站唯一做全打断守卫的动画 | `Pager.qml:32-38,120,165,178,245` |
| 开关 | 120ms OutCubic 滑块（仅缺 `enabled` 守卫） | `AppSwitch.qml:32-34` |
| 滚动条 | 淡入淡出 120ms（仅覆盖卡片网格，条件缺 `flicking`） | `ComicGrid.qml:54-63` |
| 骨架屏 | 机制可用（仅覆盖 2 页，4 个自身缺陷） | `Skeleton.qml`、`PageHome.qml:78,88-90` |
| 动效层取色 | Skeleton / 开关 / 工具条 / 滚动条 / Toast / 进度条全部走 Theme 绑定，深浅 6 主题正确 | `Skeleton.qml:10,22`、`AppSwitch.qml:21,30` 等 |
| 危险确认框焦点 | 默认聚焦「取消」，已有回归断言 | `ConfirmDialog.qml:73`、`Regression.qml:359,687` |

> 唯一例外：BusyIndicator 使用 Qt 默认 palette（非 Theme），已并入 S-02 的补齐建议。

---

## 4. 建议实施顺序

### 第一批（P0，阻断级，共用一条开关链路）

1. **I-01** Pager 翻页过渡被吞：先修 `jumpTo`/`goTo` 顺序与绑定解除问题，并补 `anim.running` 断言。
2. **V-02** 引入 `Theme.motionEnabled` + `--no-anim` + 设置项，时长由常量改为可运行时求值。
3. **V-01** 接入系统「减少动效」，复用同一 `motionEnabled` 链路。

### 第二批（P1，交互与状态）

4. **I-03** 弹层/菜单/确认框进出场。
5. **I-04** Toast 改 ListModel + 进出场动画。
6. **I-02** 按下反馈（卡片缩放 / 按钮 pressed 过渡）。
7. **S-01 / S-02 / S-03** 状态切换淡入、BusyIndicator 淡出、不确定态进度条。

### 第三批（P1，健壮性与可访问性）

8. **E-01** 请求超时与 busy 复位。
9. **E-02 / E-03** token 与取消语义。
10. **A-01 / A-02 / A-05** 焦点管理、加载态可播报、动效门禁。
11. **V-04** 主题切换过渡。
12. **V-03** 低性能降级。

### 第四批（P2，打磨）

13. S-04 / S-05 / S-06、I-05 / I-06 / I-07 / I-08、E-04 / E-05 / E-06 / E-07、V-05 / V-06、A-04。

---

## 5. 验收与回归建议

| 项 | 做法 |
|---|---|
| 动效开关 | `--regress` 在 `--no-anim` 与默认两态下都必须 PASS，且状态断言结果一致 |
| 减少动效 | 增加启动参数或环境变量模拟（如 `JM_REDUCED_MOTION=1`），断言无位移/自旋/循环动画 |
| 时序断言 | 在 `Regression.qml` 中对 `Transition.running`、`Behavior` 的 `targetValue`、`anim.running` 做采样断言 |
| 焦点断言 | 每个页面导航后断言 `activeFocus` 落到预期项；对话框关闭后断言焦点回归来源控件 |
| 门禁防误报 | `regression.cpp` 越界检查在检测到进行中的过渡时跳过或等待落位（替代单点 `regressIgnore`） |
| 录屏验收 | I-01 必须真机录屏逐帧确认点击/键盘翻页有位移；V-04 主题切换逐帧无闪白/半新半旧 |
| 多视口 | `tools/regress_matrix.ps1` 保持 6 视口，另加「运行时 resize」用例（对应 V-05） |

---

## 附录 A 关键文件索引

| 文件 | 作用 |
|---|---|
| `cpp/shell/qmlui/core/theme.h` / `theme.cpp` | 设计令牌单例；动效时长常量、颜色、主题模式 |
| `cpp/shell/qmlui/main.cpp` | 入口与命令行参数；无动效开关、无减少动效检测 |
| `cpp/shell/qmlui/qml/AppShell.qml` | 页面栈、6 条路由过渡、导航守卫缺失点 |
| `cpp/shell/qmlui/qml/components/Pager.qml` | 手势分页与 `goTo`/`onCurrentIndexChanged`（I-01 根因） |
| `cpp/shell/qmlui/qml/components/Skeleton.qml` | 骨架屏微光（S-05） |
| `cpp/shell/qmlui/qml/components/AppSwitch.qml` | 唯一带 Behavior 的表单控件（S-06 / V-06） |
| `cpp/shell/qmlui/qml/components/ToastHost.qml` / `qml/Toasts.qml` | Toast 队列与计时器重置（I-04） |
| `cpp/shell/qmlui/qml/pages/PageReader.qml` | 阅读器翻页入口、工具条淡入淡出（I-01 / A-04） |
| `cpp/shell/qmlui/qml/pages/PageAbout.qml` | 不确定态进度条失效（S-03） |
| `cpp/shell/qmlui/qml/Regression.qml` + `core/regression.cpp` | 离线门禁；动效零覆盖（A-05） |
| `tests/desktop/test_desktop_accessibility_*.py` | 可访问性静态门禁（仅名称/翻译） |
| `docs/cpp_motion_design.md` | 旧层动效规范，作为本报告「期望表现」的基线 |

## 附录 B 复查命令

```
# 全站动画声明清点
rg -n "Behavior on|NumberAnimation|PropertyAnimation|ColorAnimation|SequentialAnimation|ParallelAnimation|Transition|BusyIndicator|ProgressBar" cpp/shell/qmlui/qml

# 六视口离线回归
powershell -ExecutionPolicy Bypass -File tools\regress_matrix.ps1

# 可访问性静态门禁
python tests\desktop\test_desktop_accessibility_i18n.py
python tests\desktop\test_desktop_accessibility_pages.py
```

---

## 6. P0 处理结果（2026-12-12）

I-01 / V-01 / V-02 已实施并通过离线回归，实施细节、回归断言与结果见
`docs/anim_p0_implementation_2026-12-12.md`。

## 7. P1 处理结果（2026-12-12）

报告中的 16 项 P1 已全部实施，细节见 `docs/anim_p1_implementation_2026-12-12.md`。
回归扩展为默认 / `--no-anim` / `JM_REDUCED_MOTION=1` / `JM_LOW_PERF=1` 四种模式，
9 次矩阵全部 exit 0。

## 8. P2 处理结果（2026-12-12）

报告中的 13 项 P2 已全部实施，细节见 `docs/anim_p2_implementation_2026-12-12.md`。
至此报告内 P0/P1/P2 代码项全部完成；剩余仅为真机录屏、读屏、低端机性能等人工验收。
