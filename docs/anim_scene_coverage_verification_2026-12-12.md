# 动画全场景覆盖复审记录

- 日期：2026-12-12
- 复审对象：`docs/anim_scene_coverage_audit_2026-12-12.md` 全部 32 项
- 桌面：Windows x64 Release，6 视口离线回归 + 3 种动效降级模式
- 移动：Android x86_64 共享库与 APK 构建；APK 静态门禁；当前无 adb 设备连接

## 1. 结论

- 报告内 **P0（3）/ P1（16）/ P2（13）共 32 项代码项全部落地**。
- 桌面端：9 次离线回归矩阵全部 exit 0，三项静态门禁全部 PASS。
- 移动端：QML 与桌面共用同一套页面层；360/400/899 紧凑断点回归 PASS；
  Android x86_64 共享库与签名 APK 构建成功，APK 静态门禁 19/19 PASS。
- 仍需人工验收：真机触摸手势、Android 系统「减少动效」、TalkBack/NVDA 播报、
  低端机 p95 性能、逐帧录屏、APK 真机安装运行。

## 2. 逐项状态

| 项 | 状态 | 主要证据 |
|---|---|---|
| I-01 Pager 翻页过渡 | ✅ | Pager `goTo/onCurrentIndexChanged` + 回归 offset/animating 采样 |
| V-01 系统减少动效 | ✅ 代码 / 📱待真机 | Android JNI + Windows SPI + macOS CF + `JM_REDUCED_MOTION` |
| V-02 全局动效开关 | ✅ | `Theme.motionEnabled`、`--no-anim`、设置开关、ui.ini |
| S-01 四态淡入淡出 | ✅ | 主要页面状态容器 opacity + Behavior；回归等待落位 |
| S-02 加载态淡出 | ✅ | AppBusy opacity 过渡，回归验证停止后不瞬灭 |
| S-03 更新不确定进度 | ✅ | PageAbout 自绘循环条 + 静态回退 |
| I-02 悬停/按下反馈 | ✅ | 按钮/卡片/Chip/列表行 hover + pressed |
| I-03 弹层过渡 | ✅ | AppPopupEnter/Exit 覆盖全部 Popup/Menu/Dialog |
| I-04 Toast 队列 | ✅ | ListModel 增量增删 + 进出场；回归验证计时不重置 |
| I-05 路由守卫 | ✅ | `Nav.busy` + `pendingSwitch`；20 次连点回归 |
| E-01 超时/busy 复位 | ✅ | JmApi 15s、Home 看门狗、AppVm 401/logout 复位 |
| E-02 迟到响应 | ✅ | Detail albumId、Category day；离线注入回归 |
| E-03 取消测速 | ✅ | ProxyVm testing 标志 + 回归 |
| V-03 低性能降级 | ✅ 代码 | `JM_LOW_PERF` / 软件渲染档；shimmer/spin 关闭，时长减半 |
| V-04 主题切换过渡 | ✅ | Main 主题遮罩 180ms；回归验证 opacity |
| A-01 焦点管理 | ✅ | 焦点记忆/恢复 + 每页 activeFocus 断言 |
| A-02 读屏标注 | ✅ 代码 / 📱待读屏 | AppBusy/ProgressBar role/name + announce |
| A-03 无动效路径 | ✅ | 默认 / no-anim / reduced / low-perf 四模式回归 |
| A-05 动效/焦点门禁 | ✅ | Regression + `test_desktop_motion_a11y.py` 70 项 |
| S-04 进度补间 | ✅ | 4 类进度条 Behavior |
| S-05 骨架屏 | ✅ | Theme 时长、隐藏即停、resize 重启；SkeletonList 覆盖 7 页 |
| S-06 禁用/只读 | ✅ | 开关 Behavior 守卫、焦点环淡入、只读滑块 |
| I-06 选中态 | ✅ | AppText/AppIcon/AppSidebar/SectionStrip 过渡 |
| I-07 展开/收起 | ✅ | 批量条、删除按钮、侧栏/底栏、分区滚动 |
| I-08 滚动条 | ✅ | AppScrollBar 覆盖 8 个页面/12 个列表 |
| E-04 并发收藏 | ✅ | `FavoriteAddReady(albumId)` + 按 id 释放 |
| E-05 列表 reset | ✅ | dataChanged/beginRemoveRows + Home 刷新复用模型 |
| E-06 resize 兜底 | ✅ | Pager 强制落位、StackView 兜底、运行时 resize 回归 |
| E-07 隐藏页停止 | ✅ | PageSr Timer、AppBusy、Skeleton 绑定 visible |
| V-05 时长倍率/resize | ✅ | `JM_MOTION_SCALE` + 运行时 resize 回归 |
| V-06 开关色位同步 | ✅ | 颜色与位移统一 durationFast |
| A-04 动画期间交互 | ✅ | 工具条淡出禁用 + 焦点环 opacity |

## 3. 桌面端验证

```
powershell -ExecutionPolicy Bypass -File tools\regress_matrix.ps1
OK: 9 次回归（6 视口 + --no-anim + 减少动效 + 低性能档）全部 exit 0
```

- 360x640 / 400x800 / 899x700 / 900x700 / 1280x800 / 1920x1080 全部 PASS。
- 默认：PASS 622 / FAIL 0 / SKIP 5
- `--no-anim`：PASS 617 / FAIL 0 / SKIP 5
- `JM_REDUCED_MOTION=1`：PASS 617 / FAIL 0 / SKIP 5
- `JM_LOW_PERF=1`：PASS 622 / FAIL 0 / SKIP 5
- 静态门禁：i18n 11/11、页面 4/4、动效/焦点/滚动条 73/73。

## 4. 移动端验证

- Android x86_64 共享库：编译通过。
- APK：`jmcomic_qml.apk` 构建成功；debug keystore 签名副本
  `jmcomic_qml-signed.apk`。
- APK 静态门禁：19/19 PASS，包含包名、ABI、权限、16 KB 页对齐、v3 签名校验。
- 紧凑布局：360x640、400x800、899x700 与 900x700 断点回归全部 PASS。
- 未连接 adb 设备，因此未执行真机安装、触摸手势、系统减少动效与 TalkBack。

## 5. 仍需人工验收

1. 桌面/真机逐帧录屏：翻页、主题切换、弹层、Toast。
2. Android 真机：系统动画缩放 0、TalkBack 播报、触摸滑动/点击反馈。
3. 低端机/软件渲染 p95 性能对比。
4. 纯键盘完整 Tab 遍历与返回焦点恢复。
5. 签名 APK 真机安装与启动。


## 6. WSA 实测补充（2026-12-13）

环境：WSA x86_64，`adb connect 127.0.0.1:58526`，400x800 窗口。

| 场景 | 结果 |
|---|---|
| 签名 APK 安装 | Success |
| Android 默认回归 | PASS 588 / FAIL 0 / SKIP 7 |
| 系统减少动效（`animator_duration_scale=0`） | PASS 583 / FAIL 0 / SKIP 7 |
| 低性能档 `--low-perf` | PASS 588 / FAIL 0 / SKIP 7 |
| APK 静态门禁 | 19/19 PASS |
| 正常启动/渲染 | 通过 |
| 触摸点击导航（首页→书架→我的→批量超分） | 通过 |
| TalkBack 包/无障碍树 | TalkBack 已安装；Qt 搜索按钮等有 content-desc 节点 |

WSA 实测发现并修复：
- 400dp 详情页操作按钮行溢出 → `Flow` 换行。
- PageSearch 分区 Flow 内锚点警告 → 移除锚点。
- Android APK 无 qwebp/qpng 插件 → 回归测试图内嵌资源，JmWebp 解码后写 JPEG。
- Android 不支持无边框/托盘 → 设置读写与窗口 flags 在 Android 忽略。
- reader-fullscreen 桌面窗口套件在 Android 跳过。
- 长回归在 Android 上超过 180s → 看门狗提高到 600s。
- Android 编译阻塞：`vm_library` entryList/const、`saf_picker` Qt 6.12 API、托盘符号链接。
