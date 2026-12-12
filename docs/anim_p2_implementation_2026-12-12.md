# 动效 P2 实施记录

- 日期：2026-12-12
- 对应审查：`docs/anim_scene_coverage_audit_2026-12-12.md`
- 范围：报告全部 P2 条目（S-04/05/06、I-06/07/08、E-04/05/06/07、V-05/06、A-04）。

## S-04 进度补间

- 下载队列、批量超分进度条加 120ms 宽度补间。
- NAS 传输、超分测速、更新下载进度条加 value 补间。
- 关闭动效时 Behavior 禁用，退化为直接赋值。

## S-05 骨架屏

- `Skeleton`：时长改用 `Theme.durationSlow` 派生；停止时淡出；页面不可见即停；
  resize 时重启微光。
- 新增 `SkeletonList`，覆盖搜索、详情、阅读器、分类、评论、书架等主要列表加载态。
- 骨架列表允许被窄屏容器裁剪，越界门禁对其豁免。

## S-06 禁用/只读

- 开关 `Behavior on x` 增加 `control.enabled` 守卫。
- 按钮、图标按钮、开关焦点环改为 opacity + 120ms 过渡。
- 只读滑块禁用交互；禁用色沿用各组件已有的 ColorAnimation。

## I-06 选中态

- `AppText` / `AppIcon` 颜色增加 120ms ColorAnimation。
- 分区栏指示器颜色过渡；侧栏高亮颜色过渡；分区栏自动滚动改为 180ms 动画。
- Chips 选中色/描边沿用已有 Behavior。

## I-07 展开/收起

- 详情批量条、下载删除按钮改为 opacity 过渡。
- 侧栏宽度、底栏高度加 180ms 过渡。
- 分区栏自动滚动改为 `NumberAnimation`，不再瞬移。

## I-08 滚动条

- 新增 `AppScrollBar`：只在 `moving || flicking` 时显示，120ms 淡入淡出。
- 覆盖阅读器滚动模式、评论、书架本地/历史、NAS 节点/目录、超分模型/测速/模型包、
  详情章节、下载队列、批量超分列表。
- 卡片网格继续使用 `ComicGrid` 内置滚动条。

## E-04 并发收藏

- `FavoriteAddReady` 回传 `albumId`。
- `ComicActions` 从整体 `pending_.clear()` 改为 `pending_.remove(albumId)`。

## E-05 列表 reset

- `ComicListModel::setComics` 同数量时走 `dataChanged`，空列表走 `beginRemoveRows`。
- `HomeVm::refresh` 不再先清空 sections/models；`Rebuild` 在区块数不变时复用模型。

## E-06 resize 落位

- Pager `_resync(force)`：拖动/换页中尺寸变化时立即结束手势并落位。
- StackView 宽度/高度变化时强制当前项回到 0 位置。
- 回归新增运行时 400x800 窄屏与恢复尺寸用例。

## E-07 隐藏页停止

- PageSr 500ms 轮询增加 `page.visible` 条件。
- 全页 AppBusy 绑定 `page.visible`；Skeleton 绑定 `root.visible`。

## V-05 时长倍率

- Theme 新增 `motionScale`，启动时读取 `JM_MOTION_SCALE`（0.5–2.0）。
- 时长令牌统一乘以倍率；低性能档仍额外减半。

## V-06 开关同步

- 轨道颜色与滑块位移都使用 `Theme.durationFast`，并受 enabled 守卫。

## A-04 动画期间交互

- 阅读器工具条淡出期间 `enabled: page.chrome`，不可点击。
- 焦点环改为 opacity 过渡，不再瞬现。

## 验证结果

```
powershell -ExecutionPolicy Bypass -File tools\regress_matrix.ps1
OK: 9 次回归（6 视口 + --no-anim + 减少动效 + 低性能档）全部 exit 0
```

- 默认 1280x800：`PASS 248 / FAIL 0 / SKIP 4`
- `--no-anim`：`PASS 243 / FAIL 0 / SKIP 4`
- `JM_REDUCED_MOTION=1`：`PASS 243 / FAIL 0 / SKIP 4`
- `JM_LOW_PERF=1`：`PASS 248 / FAIL 0 / SKIP 4`
- 静态门禁：i18n 11 项、页面 4 项、动效/焦点/滚动条 70 项全部 PASS。
- Android x86_64 共享库与 APK 重新编译/打包通过（未上真机）。
