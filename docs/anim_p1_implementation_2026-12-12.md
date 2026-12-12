# 动效 P1 实施记录

- 日期：2026-12-12
- 对应审查：`docs/anim_scene_coverage_audit_2026-12-12.md`
- 范围：报告全部 P1 条目（S-01/02/03、I-02/03/04/05、E-01/02/03、V-03/04、A-01/02/03/05）。

## S-01 状态切换淡入淡出

- 主要页面（首页、搜索、书架、评论、详情、阅读器、分类、下载、NAS、超分、批量超分、代理、账号）的
  加载 / 空态 / 错误 / 内容容器统一改为
  `opacity: <cond> ? 1 : 0` + `visible: opacity > 0` + `Behavior on opacity`。
- 时长走 `Theme.durationFast`，关闭动效时 Behavior 禁用并直接落终值。
- 页面切换等待时间在回归中从 160ms 提到 260ms，避免越界检查在淡入淡出期间误报。

## S-02 加载态淡出

- `AppBusy` 不再用 `visible: running` 硬切：
  - 出现/消失都走 `Theme.durationFast` 透明度过渡；
  - 淡出期间保持内部 spinner/静态圆环可见，直到 opacity 到 0；
  - 关闭动效或低性能档时显示静态圆环。

## S-03 更新包不确定态

- `PageAbout` 的自绘 contentItem 内增加循环位移条：
  - 总大小未知且动效开启时循环滑动；
  - 关闭动效/低性能档时保持静态 25% 进度；
  - 循环时长由 `Theme.durationSlow` 派生。

## I-02 悬停 / 按下反馈

- `AppButton` / `AppIconButton`：hover 底色、pressed 缩放 0.98/0.94、颜色 120ms 过渡。
- `ComicCard`：按下 0.975 缩放 + 封面蒙层。
- `AppChip` / `AppListRow` / `AppSwitch` / `AppCombo`：hover 底色/描边过渡。

## I-03 弹层 / 菜单 / 对话框

- 新增 `AppPopupEnter` / `AppPopupExit`：
  - 打开 180ms 淡入 + 0.98→1 落位；
  - 关闭 120ms 淡出 + 1→0.98。
- 已接到 `ConfirmDialog`、`AppCombo`、首页卡片菜单、搜索排序菜单、阅读器 3 个菜单、
  详情下载面板、书架 3 个对话框、NAS 节点对话框。
- 危险确认框默认焦点仍在「取消」。

## I-04 Toast

- `Toasts` 改为 `ListModel` 按 id `append/remove`，操作回调按 id 单独存放。
- `ToastHost` delegate 增加 180ms 落位淡入、120ms 淡出；退场动画有兜底 Timer。
- 新增/关闭一条 Toast 不会重建其他 delegate，也不会重置其他 Toast 的计时器。

## I-05 路由守卫

- `Nav.busy` 反映 `StackView.busy`。
- push/pop 在过渡中忽略连点；顶层切换记录最后一次 `pendingSwitch`，过渡结束再执行。
- `reset` 明确保持瞬切语义，不与 push/pop 的位移混用。

## E-01 请求超时与 busy 复位

- `JmApi` API 请求总预算改为 15s。
- `HomeVm` 增加 15s 看门狗；两个请求都失败时也会收口，不再让 loading 永久为 true。
- `AppVm` 在 `SessionExpired` / `logout` 路径强制复位 `busy_`。

## E-02 迟到响应

- `DetailVm` 回调按 `album.id` 丢弃旧作品响应。
- `SerializationReady` 信号回传 `day`；`CategoryVm` 丢弃旧星期响应。
- 两者都提供离线注入测试钩子。

## E-03 取消测速

- `ProxyVm` 的 `LinesFinished` / `NodesFinished` 回调先检查 `testing*` 标志；
  取消后不再选节点、不弹「已选最优」。
- 提供离线 `beginNodeTestForTest` / `simulateNodesFinishedForTest`。

## V-03 低性能档

- 新增加载档位：`JM_LOW_PERF=1` 或 `QSG_RHI_BACKEND=software` / `QT_QUICK_BACKEND=software`。
- 低性能档：关闭 shimmer、BusyIndicator 自旋改为静态圆环，动效时长减半（60/90/120）。

## V-04 主题切换过渡

- `Main.qml` 增加主题遮罩：主题名变化时用新底色盖住整树，再 180ms 淡出。
- 关闭动效时跳过遮罩，直接切换。

## A-01 焦点管理

- `AppShell` 记录每页最近一次焦点控件；push/pop 后优先恢复。
- 新页面若已自行聚焦输入框则不抢焦点；否则聚焦页面根。
- 每个页面实例化后回归断言 `activeFocus` 落在页面项树内。

## A-02 读屏标注

- `AppBusy` 增加 `Accessible.ProgressBar` + name，并支持加载开始/结束播报。
- PageAbout / PageNas / PageSr 的进度条增加 role/name 与当前进度。

## A-03 / A-05 门禁

- 回归固定跑默认、`--no-anim`、`JM_REDUCED_MOTION=1`、`JM_LOW_PERF=1` 四种模式。
- 新增 `tests/desktop/test_desktop_motion_a11y.py`，覆盖加载淡出、弹层过渡、Toast ListModel、
  hover/press、状态淡入、低性能档、路由守卫、焦点管理与回归用例存在性。

## 验证结果

```
powershell -ExecutionPolicy Bypass -File tools\regress_matrix.ps1
OK: 9 次回归（6 视口 + --no-anim + 减少动效 + 低性能档）全部 exit 0
```

- 默认 1280x800：`PASS 245 / FAIL 0 / SKIP 4`
- `--no-anim`：`PASS 240 / FAIL 0 / SKIP 4`
- `JM_REDUCED_MOTION=1`：`PASS 240 / FAIL 0 / SKIP 4`
- `JM_LOW_PERF=1`：`PASS 245 / FAIL 0 / SKIP 4`
- 可访问性静态门禁：i18n 11 项、页面 4 项、动效/焦点 41 项全部 PASS。
- Android x86_64 共享库重新编译通过。

## 未包含

P2 项（进度补间、骨架覆盖扩展、切换类选中态、展开/收起、滚动条全覆盖、并发收藏、
列表 reset、resize 兜底、页面销毁停表、DPR 时长、开关色位同步、动画期间禁交互等）
仍按原报告保留。
