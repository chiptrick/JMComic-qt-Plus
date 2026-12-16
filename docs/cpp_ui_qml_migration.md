# QML 页面层迁移说明

> **历史快照（2026-12-15 标注）**：本文数字为当时一次性手写记录，已过时；当前测试状态以 runner 输出生成的最新报告为准（见 [test_status_2026-12-15.md](test_status_2026-12-15.md) / `tools/gen_test_report.py`）。

- 日期：2026-12-09
- 分支：`feat/qml-ui-rewrite`
- 目标：页面层从 Qt Widgets 全量重写为 QML，只复用后端与底层架构；桌面与 Android 共用同一套前端。

现状取证与问题清单见 [cpp_ui_audit_2026-12-09.md](cpp_ui_audit_2026-12-09.md)，本文件只讲新页面层怎么组织、怎么构建、怎么回归，以及还差什么。

## 1. 目录结构

```
cpp/shell/qmlui/
├── CMakeLists.txt        # 目标 jmcomic_qml：内核源码 + core/ + QML 模块 JmUi
├── main.cpp              # 入口（桌面与 Android 共用）
├── build_win.bat         # 桌面构建
├── build_android.ps1     # Android 构建（ninja → androiddeployqt → gradle → 门禁）
├── core/                 # C++ 适配层
│   ├── theme.{h,cpp}     # 设计令牌单例（唯一视觉来源）
│   ├── appcontext.{h,cpp}# 持有内核对象、装配顺序、分流应用
│   ├── comicmodel.{h,cpp}# 卡片列表模型（封面 source 直接给出）
│   ├── historystore.*    # 阅读记录（真实落盘）
│   └── vm_*.{h,cpp}      # 各页面 ViewModel（QML 单例）
└── qml/
    ├── Main.qml          # 窗口 + 回归入口（--page / --smoke / --shot）
    ├── AppShell.qml      # 导航、页面栈、顶栏、侧栏/底栏
    ├── Nav.qml           # 跳转意图单例
    ├── Toasts.qml        # 消息队列单例
    ├── components/       # 设计系统组件
    └── pages/            # 16 个页面
```

内核仍在 `cpp/shell/` 与 `cpp/shell/ui/`（`app_paths` / `cache_path` / `data_migrator` / `ui_prefs` /
`search_history` / `cover_art` / `cover_cache` / `cover_provider` / `page_loader` / `download_manager` /
`proxy_config` / `node_tester` / `node_bench_pool` / `region_code` / `session` / `ui_log` / `log_export` /
`nas_store` / `sr_bench` / `app_font`），新目标与旧目标共用同一批文件。

## 2. 构建

桌面（MinGW + Qt 6.12 + Ninja）：

```
cmd /c cpp\shell\qmlui\build_win.bat
```

Android（与旧层同一条链路，产物 `cpp/dist/JMComic-Qt-<版本>-<abi>[-nomodels].apk`）：

```
powershell -ExecutionPolicy Bypass -File cpp\shell\qmlui\build_android.ps1 -Abi x86_64 -NoModels
```

脚本内含门禁：16 KB 页对齐、ECH / QUIC-TLS / H3 后端符号、ONNX Runtime 与模型数量。
实测（x86_64 / -NoModels）：16 KB `82/82`、ECH / QUIC-TLS / H3 全部 ok、ORT 在包内，产物约 125 MB。
注意脚本必须保持纯 ASCII：PS 5.1 按 ANSI 解析，中文注释会让脚本语法出错。
**不要用管道运行该脚本**（gradle 守护进程会持有 stdout 句柄，导致假挂起）。

## 3. 架构要点

- **单一视觉来源**：`Theme` 是 C++ 单例，颜色 / 间距 / 圆角 / 字号 / 动效时长都从它取；
  组件里不允许出现颜色字面量。支持 `system / dark / light` 三种模式（旧层没有系统跟随）。
- **跳转语义不变**：push/pop 位移、同级切换淡入且不压栈；桌面侧栏、移动底栏、Esc、
  Android 返回键走同一条路径（`Nav` 单例 → `AppShell` 的 `StackView`）。
- **分页容器自实现**：`Pager.qml` 按已取证参数工作（提交阈值 28% 页宽或速度 ≥ 0.35 px/ms、
  240ms OutCubic、一次手势一页、首尾不级联）。Qt 6.12 的 `ListView.snapMode` 已不可用。
- **封面**：模型直接给出完整 `image://covers/...` source，QML 不再拼 URL（旧层的 percent-encode 坑）。
- **阻塞接口不上主线程**：`SrPlugin::Install/Uninstall` 走 `QtConcurrent`，进度与结果 queued 回主线程。
- **危险操作**：退出登录、删除下载文件、清空历史、卸载模型包、目录重置等全部先弹确认框，
  危险确认框默认聚焦「取消」。

## 4. 相对旧层修掉的取证缺陷

| 缺陷 | 现在的做法 |
|---|---|
| 卡片长按「加入收藏/下载」是假动作 | 走真实 `FavoriteAdd`，带防连点与结果提示 |
| 6 个设置键只写不读 | 这些控件不再出现 |
| 代理下拉无信号、描述写死「当前：直连」 | 选择立即生效并回写，行内显示当前线路 |
| 「清空历史」不删数据 | 历史落盘 `history.json`，清空真的删 |
| About 页零入口、Help 指向死路 | 关于页有入口，帮助页不再指向不存在的路径 |
| 危险操作 2/9 有确认 | 删除/清空/卸载/重置类全部确认 |
| Toast 无关闭与撤销 | 队列化，带关闭按钮与可选动作按钮 |
| 除阅读器外零快捷键 | Esc 返回、Ctrl+F / `/` 搜索、阅读器方向键/空格/+/-/0 |
| 17 个侧栏项、5 个近义入口 | 5 个顶层页签 + 全局搜索；书架合并为收藏/本地/历史 |
| 设置页 27 行单字段 | 卡片分组 + 可直接键入的数值控件 |
| 缺少系统深浅跟随 | `Theme.mode = system` |
| 自定义 IP 零校验 | 落盘前做 IP 字面量校验，不合法给出原因 |
| 下载无多选、删除无确认 | 详情页可多选章节；下载页可多选批量删除并确认 |

## 5. 回归

```
# 逐页导航一遍（任何页面的 QML 错误都会出现在 stderr）
build\jmcomic_qml.exe --smoke

# 每页截图（必须是 Windows 路径）
build\jmcomic_qml.exe --smoke --shot C:\path\to\shots

# 直接打开某一页
build\jmcomic_qml.exe --page settings
```

截图落在 `cpp/shell/qmlui/shots/`（已 gitignore）。

## 6. 本轮补齐的功能

| 功能 | 状态 |
|---|---|
| 阅读器超分（本张 / 自动 / 取消） | 已接；推理在工作线程，结果按「章节+页序+模型+倍数+源文件指纹」缓存，不可用时菜单项禁用并给原因 |
| 模型测速 | 超分页新增测速区（范围 / 分组 / 开始 / 停止 / 进度 / 最快优先），落盘沿用 `SrBench` |
| 批量超分工具页 | 新页面，入口在「我的」；写盘用 `QSaveFile` 原子提交 |
| 离线回归门禁 | `--regress`：逐页实例化、导航语义、27 条主题断言、设置往返、下载队列离线操作、确认框焦点，并断言未发真实请求。当前 **PASS 108 / FAIL 0 / SKIP 4** |
| Pager 手势对齐 | 12px 轴锁 + `|dx| > 1.2|dy|`、×0.32 橡皮筋、触摸左缘 24dp 让位、一次手势一页；改用 `PointHandler` 被动观察 |
| 评论回复 | `POST /comment` 的 `comment_id` 分支，子评论渲染在父评论下 |
| 多收藏夹 | 收藏夹列表 / 新建 / 删除 / 移动；删除走确认框 |
| 更新包下载 | 下载到本地（临时文件 + sha256 + 原子改名），可取消 / 重试 |
| WebDAV 浏览与下载 | PROPFIND 列表 + 流式下载，进度 / 取消 / 重试 / 覆盖确认 |

> **勘误（2026-12-15）**：上表「离线回归门禁」行的 `PASS 108 / FAIL 0 / SKIP 4` 是 2026-12-09 的手写快照。`--regress` 现由末行汇总行 `PASS n / FAIL m / SKIP k` 判定（`tools/regress_matrix.ps1` 与 `tools/gen_test_report.py` 均解析汇总行）；复核基线日志 `build_logs/regress_latest.log`（2026-12-14）为 `PASS 625 / FAIL 0 / SKIP 5`，2026-12-15 整改后已实测 `PASS 712 / FAIL 0 / SKIP 5`（SKIP 属于未验证，不计通过）。当前数字以生成报告为准，不在此处手写更新。

## 7. 已知缺口

- **服务端没有接口，因此没做**（界面上也不留入口）：评论点赞、删除自己的评论、收藏夹重命名；
  更新包**自动安装**（服务端不下发安装包地址，也没有安装器 / Android 缺安装权限，只做到下载 + 打开目录）。
- WebDAV 只做了浏览与下载，**上传（PUT）未做**；SMB 按既定决策不做；本地目录浏览未做。
- 设备侧只验证了安装、启动、首页与「我的」页；其余页面未逐页截图。
  `--es jm.args` 传参后应用仍停在首页（JNI 读取未生效，尚未定位），会阻塞设备侧的 `--page` / `--smoke` / `--regress`。
- Pager 的手势手感仍需真机复核（12px 轴锁、`DragHandler` 中途抢 grab、24dp 是否真的让出系统返回）。
- 旧层的离线回归里与截图像素 / 留白 / 开关同排 / 移动端抽屉相关的断言没有迁移（记为 SKIP）。
