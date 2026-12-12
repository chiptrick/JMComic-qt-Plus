# 动效 P0 实施记录

- 日期：2026-12-12
- 对应审查：`docs/anim_scene_coverage_audit_2026-12-12.md`
- 范围：P0 三项（I-01 / V-01 / V-02），其中 I-01 即报告「第一批」第 01 项。

## 1. I-01 Pager 翻页过渡被自身绑定吞掉

### 根因

- `PageReader.jumpTo()` 先写 `page.current`，触发 Pager `currentIndex` 绑定同步，Pager 在
  `onCurrentIndexChanged` 里直接 `_offset = target` 硬跳；
- 随后 `goTo(同索引)` 因 `index === currentIndex` 不再赋值，`anim.from === anim.to`，
  跑 240ms 空动画；
- `goTo()` 内部写 `pager.currentIndex = index` 会解除外部绑定，行为随「是否手势翻页」分叉。

### 修复

- `Pager.goTo()`：同索引且已落位时直接返回；真正换页才写 `currentIndex` 并启动动画。
- `Pager.onCurrentIndexChanged`：外部写 `currentIndex`（首页分区栏）改为从当前 `offset`
  动画到目标，不再硬跳；同时向外发 `indexChanged`。
- `PageReader` 不再把 `currentIndex` 绑定到 `page.current`，改为单向事实源：
  `page.current` 变化 → `Pager.goTo()`；`Pager.indexChanged` → 回写 `page.current`。
- `jumpTo()` 改为先 `goTo()` 再同步精确页号，避免“先触发绑定硬跳、再跑空动画”。
- 模式切换（滚动 ↔ 翻页、单页 ↔ 双页）显式 `goTo(..., false)` 落位，不做动画。
- Pager 暴露 `animating` / `offset` 供回归取样；关闭动效时 `goTo` 直接落终值。

## 2. V-02 全局动效开关与时长为常量

### 修复

- `Theme` 新增 `motionEnabled`（WRITE + NOTIFY `changed`）与 `systemReducedMotion`。
- `durationFast/Base/Slow` 从 `CONSTANT` 改为 `NOTIFY changed`，并在动效关闭时返回 `0`。
- 用户开关写入 `ui.ini` 的 `ui/motionEnabled`。
- 新增命令行 `--no-anim`：只覆盖本次进程，不写盘，必须在 `Theme::Init()` 前设置。
- 设置页「外观」新增「界面动效」开关；系统减少动效时开关只读并显示原因。
- 所有已知动画接入统一开关：
  - StackView 6 条路由 Transition：`enabled: Theme.motionEnabled`；
  - Pager、Skeleton、AppSwitch、滚动条、阅读器工具条；
  - BusyIndicator 统一替换为 `AppBusy`，关闭动效时显示静态圆环；
  - PageAbout 不确定态进度条关闭动效时改为静态 25%。

## 3. V-01 系统「减少动效」

### 修复

- `Theme` 启动时读取系统设置，并每 2s 轮询一次，运行中切换也会生效：
  - Android：`Settings.Global.ANIMATOR_DURATION_SCALE <= 0`；
  - Windows：`SPI_GETCLIENTAREAANIMATION == FALSE`；
  - macOS：`com.apple.universalaccess/reduceMotion`；
  - 任意平台：`JM_REDUCED_MOTION=1` 强制模拟（门禁用）。
- 最终生效值 = 用户开关 ∧ 非系统减少动效 ∧ 非 `--no-anim`。
- 关闭后位移、自旋、shimmer、循环动画全部停用；骨架保留静态底色、加载态保留静态圆环、
  不确定进度条保留静态进度，状态仍可辨识。

## 4. 回归

### 新增断言

- `Theme.motionEnabled` 与 `--no-anim` / `JM_REDUCED_MOTION` 一致；
- 动效开启 120/180/240，关闭时 0/0/0；
- 设置开关运行时可关闭/恢复，并写入 `ui/motionEnabled`；
- Pager 点击翻页：60ms 时 `animating=true` 且 `offset` 处于起止之间；
- Pager `jumpTo()`（键盘/滑块路径）同样有位移；
- 重复跳到当前页不启动空动画；
- 外部写 `currentIndex`（首页分区栏路径）同样有位移；
- 动效关闭时上述路径全部直接落位，逻辑结果一致。

### 结果

```
powershell -ExecutionPolicy Bypass -File tools\regress_matrix.ps1
OK: 8 次回归（6 视口 + --no-anim + 减少动效）全部 exit 0
```

- 默认 1280x800：`PASS 213 / FAIL 0 / SKIP 4`
- `--no-anim`：`PASS 208 / FAIL 0 / SKIP 4`
- `JM_REDUCED_MOTION=1`：`PASS 208 / FAIL 0 / SKIP 4`
- 可访问性静态门禁：`test_desktop_accessibility_i18n.py` / `_pages.py` 均 PASS。

## 5. 未包含

本记录只覆盖 P0。报告中的 P1 / P2（弹层进出场、Toast 队列、按下反馈、四态淡入、
请求超时、焦点管理、主题切换过渡等）不在本次范围内。
