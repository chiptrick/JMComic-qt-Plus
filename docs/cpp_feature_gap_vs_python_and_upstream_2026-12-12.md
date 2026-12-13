# C++ 重制版功能缺失分析（vs 本地 Python 版 / 上游）

- 日期：2026-12-12
- 分支：`feat/qml-ui-rewrite`
- 对比基线：
  - **本地 Python 版**：本仓库 `python/src/`（64 个视图模块，含 Android 特化）
  - **上游 tonquer/JMComic-qt**：`v1.3.8`（2026-11-27），桌面三平台
  - **上游 hect0x7/JMComic-Crawler-Python**：`v2.7.15`（2026-12-11），纯库 + CLI
- 当前 C++ 版：`cpp/shell/qmlui/`（17 个 QML 页面 + 26 个 ViewModel）

相关文档：[cpp_ui_qml_migration.md](cpp_ui_qml_migration.md)、[cpp_ui_audit_2026-12-09.md](cpp_ui_audit_2026-12-09.md)、[reader_parity_python_vs_cpp.md](reader_parity_python_vs_cpp.md)、[cpp_ui_parity.md](cpp_ui_parity.md)。

---

## 0. 三个必须先澄清的前提

1. **上游 `tonquer/JMComic-qt` 是 Python + PySide6，不是 C++。**
   v1.3.8（2026-11-27），LGPL-3.0，4306 star，UI 由 `.ui` 经 `build_qrc.py` 编译。
   所以"C++ 重制版"在架构上是**重写**而非移植，与上游无代码级对应关系。

2. **上游没有 Android 端。**
   README 明写"PC 客户端（Windows / Linux / macOS）"，代码树无 android 目录，release 无 apk。
   Android 是**本地 Python 版自研的增量**（`platform_mobile.py`、`saf_bridge.py`、`mobile_ui*.py`、
   `sr_qnn` 后端），C++ 版继承了这部分需求。

3. **上游 `hect0x7/JMComic-Crawler-Python` 是纯库**（`pip install jmcomic`），
   提供 `jmcomic`（下载）与 `jmv`（看详情）两个 CLI，不含 GUI，是 tonquer 的依赖库。
   本文只在"接口能力"层面参考它。

> 因此本文以**本地 Python 版**为主要对照基线（它是上游桌面能力 + Android 特化的合集），
> 上游 v1.3.8 用于标注"是否也是上游能力"。

---

## 1. P0 · 功能缺口（用户能明确感到"少了一块"）

| # | 缺失功能 | 上游 | 本地 Python | 当前 C++ | 证据 |
|---|---|---|---|---|---|
| 1 | **分类浏览**（标题标签云 + 子分类 + 7 种排序 + 分页） | ✅ | ✅ | ❌ 6 个题材写死，点击只转发搜索 | `PageCategory.qml:13,40`；Python `category_view.py:30,72-88,123-199` |
| 2 | **搜索高级筛选**（5 种类型 site/work/author/tag/character + 年月 + 4 排序） | ✅ | ✅ | ⚠️ 只有 3 种排序，无类型与年月 | `PageSearch.qml:43-53`；Python `search_view.py:65-75,103-137` |
| 3 | **注册 / 找回密码 / 重发验证 / 验证码** | ✅ | ✅ | ❌ 内核有、**无 UI 入口** | `jm_account.h:54-58`；Python `register_new_widget.py:119-162`、`user_manager_new_widget.py:32-52` |
| 4 | **云端观看记录**（远程历史） | ✅ | ✅ | ❌ `loadWatchList()` 无 QML 调用者 | `vm_library.cpp:238`；Python `remote_history_view.py:35-62` |
| 5 | **我的评论** | ✅ | ✅ | ❌ `FetchMyComments` 全仓零调用 | `jm_api.h:201`；Python `my_comment_view.py:32-39` |
| 6 | **评论分页 + 全站评论 + 子评论独立页** | ✅ | ✅ | ⚠️ 只加载第 1 页，无全站评论/子评论页 | `PageComments.qml:19`；Python `comment_widget.py:65-134`、`all_comment_view.py`、`sub_comment_view.py` |
| 7 | **设置页缓存/下载目录只能复位、不能改** | ✅ | ✅ | ❌ `setCacheDir`/`setDownloadDir` 无调用点 | `vm_settings.cpp:98,121`；`PageSettings.qml:219-235` |
| 8 | **本地漫画库**（导入目录/zip/拖放、分类夹、批量移动删除） | ✅ | ✅ | ⚠️ 只能进单个目录读，无导入/分类夹/批量 | `PageLibrary.qml:379`；Python `local_read_view.py:33-44,367-511`、`local_fold_view.py:101-259` |
| 9 | **本地收藏 + 本地收藏夹**（含从云端导入） | ✅ | ✅ | ⚠️ 只有扫描下载目录，无收藏夹与导入 | `PageLibrary.qml:23`；Python `local_favorite_view.py:95-162,216-232` |
| 10 | **批量下载：JM 号导入/导出**（上限 1000、4 种导出格式） | ✅ | ✅ | ❌ 无 | Python `download_some_edit_view.py:31-46`、`download_some_output_view.py:39-42` |

### 补充说明

- 第 1 项：C++ 的 `genres` 是 6 个硬编码中文字符串；Python 有真实分类树、子分类、
  7 种排序（`mr/mv/mv_m/mv_w/mv_t/mp/tf`）。
- 第 3 项：`JmAccount` 已实现注册、找回、重发验证、验证码四条流程并有 host 测试，**只差界面**。
- 第 6 项：Python 有三个独立评论页（全部评论、子评论、我的评论）；C++ 只有一个评论页且不分页。
  另外 Python 侧点赞/删除**方法存在但 UI 未接线**（`comment_item_widget.py:68,112`），
  所以"评论点赞"两边都没有真实入口，**不算 C++ 的缺口**。
- 第 7 项是典型"半成品"：目录能读、能复位、改不了，用户会以为功能坏了。

---

## 2. P1 · 阅读器能力缺口

| # | 缺失 | 上游 v1.3.8 | C++ 现状 | 证据 |
|---|---|---|---|---|
| 11 | **自动滚动 / 自动翻页**（速度、间隔、初始速度可调） | ✅ | ❌ `turnMs`/`scrollStep`/`scrollMs` **只存取、无消费者** | `vm_reader.cpp:254-282`；Python `read_view.py:175-176`、`setting.py:215-218` |
| 12 | **滚轮翻页 / 双指缩放 / 双击缩放** | ✅ | ❌ 全 qmlui `WheelHandler`/`PinchHandler` 计数 0 | `PageReader.qml` 仅 `TapHandler`；Python `mobile_ui_reader.py:112-639` |
| 13 | **亮度调节 / 夜间滤镜** | ✅ | ❌ 无该属性（旧 Widgets 层 `reader.h:130-131` 有） | — |
| 14 | **全屏阅读** | ✅ F11 | ❌ 无；但 `PageHelp.qml:12-36` 文案写了"全屏"，**文案与行为不符** | Python `read_tool.py:475-495` |
| 15 | **复制图片 / 另存当前页 / 存到已选目录** | ✅ | ❌ 无 | Python `read_view.py:165-173,956-1042` |
| 16 | **跨章节连续阅读（上/下一章）** | ✅ | ❌ 阅读器内无章节切换 | Python `read_view.py:159-163` |
| 17 | **GIF / 动图播放** | ✅（v1.3.8 修流畅度） | ❌ 未处理 | — |
| 18 | **首次进入阅读器的帮助浮层** | ✅ | ❌ 无 | Python `read_frame.py:64-113` |

### 没有缺失的部分（避免误判）

- **9 种阅读模式全部实现且生效**，数值与 Python `ReadMode` 一致：
  `PageReader.qml:290-298` 常量表，`:22-25` 语义映射，`vm_reader.cpp:208-216` 落盘。
  滚动模式 `ListView`（`:74`）、翻页模式 `Pager`（`:103`）、双页并排 `:119-139`。
- 翻页手势已按旧层取证参数实现：28% 位移 / 0.35 px·ms / 12px 轴锁 / ×0.32 橡皮筋
  （`Pager.qml:36-37,228-250`）。
- 单张超分 / 自动超分 / 取消三项齐全（`PageReader.qml:316-334`，F2 `:474`）。
- 缩放 20–500% + 键盘 `+/-/0`（`vm_reader.cpp:218-226`）——**上限高于 Python 的 200%**。

---

## 3. P2 · 网络与下载缺口

| # | 缺失 | 上游 | C++ 现状 | 证据 |
|---|---|---|---|---|
| 19 | **HTTP / Socks5 / 系统代理** | ✅ | ❌ 只有分流节点 + DoH/ECH/HTTP3，**无代理类型设置** | Python `setting.py:124-126`、`setting_view.py:56` |
| 20 | **屏蔽词**（分类 / 标签 / 标题三种粒度 + 编辑界面） | ✅ | ❌ 只有 `hideWordList` 字段与会话读写，**无界面、无过滤逻辑** | `models.h:117`、`session.cpp:71,132,161`；Python `forbid_words_view.py:95-97` |
| 21 | **CDN IP 优选 / 地区 ASN 测速 / 自定义域名** | ✅ | ⚠️ 有自定义 IP，无 IP 优选、ASN 测速、域名自定义 UI | Python `login_proxy_new_widget.py:944-1099` |
| 22 | **下载格式转换**（bmp/png/jpg/webp/apng/jxl/avif/gif，独立转换队列） | ✅ | ❌ 无；Python 是"下载 / 转换双队列" | `ConvertFmt`/`jxl` 全仓 0 命中；Python `download_status.py:22-169` |
| 23 | **下载右键菜单能力**（打开目录/复制 ID/导入本地/NAS 上传/删记录含文件） | ✅ | ⚠️ 只有暂停/继续/重试/删除 | `PageDownloads.qml:163-170`；Python `download_view.py:434-523` |
| 24 | **ComicInfo.xml 生成** | ✅ | ❌ 无 | `ComicInfo` 全仓 0 命中 |
| 25 | **缓存管理**（内存 512MB / 磁盘 10GB·30 天） | ✅ v1.3.8 | ❌ 无容量上限与清理策略 UI | — |
| 26 | **NAS 上传**（WebDAV PUT / SMB / SMBv3 / 本地，含 zip·cbz 打包、3 种目录策略、上传队列） | ✅ | ❌ 只做了浏览与下载 | Python `nas_add_view.py:54-168`、`nas_view.py:212-323`、`task_upload.py:118-162` |
| 27 | **SMB / SMBv3** | ✅ | ❌ 按既定决策不做 | 见 [cpp_ui_audit_2026-12-09.md](cpp_ui_audit_2026-12-09.md) §6.4 |

### 补充说明

- 第 20 项是"有字段没功能"的典型：`hideWordList` 存了、读写了，但**没有过滤点消费它**，
  也没有任何界面能编辑。
- 第 22 项不只是"没有格式转换"，Python 的下载器是**双队列**（下载队列 + 转换队列），
  架构层面不同，补起来不是加个下拉框。
- 第 19 项：C++ 的分流体系比上游更细（6 线路 + 节点测速 + DoH/ECH/HTTP3），
  但缺少最基础的 HTTP/Socks5/系统代理入口。

---

## 4. P3 · 设置、平台与体验缺口

### 4.1 设置项

| # | 缺失 | 上游 | C++ 现状 | 证据 |
|---|---|---|---|---|
| 28 | **封面大小 / 标题行数 / 分类是否显示 / 分类尺寸** | ✅ | ❌ 无 | Python `setting.py:109-112` |
| 29 | **保存路径格式**（作品名 / 作者名 / 作者目录 / 文件名模板） | ✅ | ❌ 无 | Python `setting.py:158-166` |
| 30 | **GPU 设备选择 / CPU 核数 / Vulkan 加速开关** | ✅ | ⚠️ 有推理后端与 Tile，无 GPU 设备选择、CPU 核数、Vulkan 开关 | Python `setting.py:185-189,222`、`setting_view.py:700-742` |
| 31 | **日志等级**（warn / info / debug） | ✅ | ❌ 无 | Python `setting.py:108` |
| 32 | **多语言 zh / hk / en** | ✅ | ⚠️ `language` 可写可读，但**无翻译资源**，只存偏好值 | `vm_settings.cpp:24-46`；无 `.ts`/`.qm` |
| 33 | **界面缩放 / 无边框标题栏** | ✅ | ⚠️ 有字体缩放（0.85–1.5），无窗口级缩放与标题栏模式 | Python `setting.py:113,115` |

### 4.2 平台能力

| # | 缺失 | 上游 | 本地 Python | C++ 现状 | 证据 |
|---|---|---|---|---|---|
| 34 | **系统托盘**（显示/最小化/退出/双击还原） | ✅ Win | ✅ Win | ❌ 无 | Python `my_system_tray_icon.py:8-50` |
| 35 | **单实例**（QLocalServer，二次启动唤醒主窗） | ✅ Win | ✅ Win | ❌ 无 | Python `start.py:128-141` |
| 36 | **跟随系统深浅色**（Windows 注册表 / macOS 外观） | ✅ | ✅ | ✅ **已实现**（`Theme.mode = system`） | — |
| 37 | **Android SAF 目录选择**（系统文件选择器 + 持久授权） | — | ✅ | ❌ 手填路径 + 建议列表 | `PageBatchSr.qml:18,137-157`；Python `saf_bridge.py:392-461` |
| 38 | **Android 返回键层级 / 抽屉导航 / 双指缩放 / 竖屏布局** | — | ✅ | ⚠️ 有底栏与返回键，无双指缩放、无竖屏特化 | Python `mobile_ui.py`、`mobile_ui_reader.py:112-639` |
| 39 | **macOS / Linux 打包**（dmg / deb / AppImage） | ✅ | ✅ | ❌ 只有 Windows 与 Android | — |
| 40 | **补签（补打卡，≤5 次）** | ✅ v1.3.7 | ✅ | ❌ 只有当日签到 | `vm_app.cpp:140`；Python `navigation_widget.py:123-158` |
| 41 | **多账号切换 / UA 池**（Python 有 953 行 UA 常量） | ✅ | ✅ | ❌ 单账号、无 UA 池 | Python `ua.py:1` |
| 42 | **预更新（提前下载更新包）** | ✅ | ✅ | ❌ 只做检查 + 按需下载 | `vm_update.cpp` |
| 43 | **帮助页：实时日志窗口（含代码执行）/ 更新配置文件 / Beta 通道** | ✅ | ✅ | ⚠️ 帮助页是纯静态文案 | `PageHelp.qml:12-36`；Python `help_log_widget.py:20-99`、`help_view.py:83-107,121-156` |
| 44 | **详情页扩展信息**（点赞数 / 浏览数 / 评论数 / 购买 Jcoin / 清缓存 / NAS 上传） | ✅ | ✅ | ❌ 详情页只有标题/作者/标签/简介/章节 | `PageDetail.qml`；Python `book_info_view.py:212-297,470-530,662-688` |

### 补充说明

- 第 34/35 项修正了初稿判断：Python 版**确实有**系统托盘与单实例（仅 Windows），
  而 C++ 版两者都没有。**开机自启与系统通知两边都没有**（全仓 grep 无命中），不算缺口。
- 第 36 项 C++ 已实现系统跟随，是领先项之一。
- 第 32 项属于**假功能**：界面能切语言，但没有任何文案会变。与已修掉的
  "6 个只写不读的设置键"同类，建议要么补翻译资源，要么先隐藏开关。

---

## 5. C++ 版领先的能力（不要回退）

| 能力 | C++ | 上游 / Python |
|---|---|---|
| **Android 端** | ✅ 已打包并在 MuMu 验证 | 上游无；Python 版有 |
| **阅读模式** | 9 种（含滚轮正序变体） | 9 种（`read_enum.py:12-22`）——持平 |
| **阅读缩放上限** | 20–500% | 50–200% |
| **离线回归门禁** | `--regress` PASS 159 / FAIL 0 / SKIP 4 + 左右下越界自动断言 | 无等价物 |
| **主题系统** | 深浅色 + 系统跟随 + 3 强调色，全走 `Theme` 令牌 | Auto/白/黑 + 橙/粉，样式分散 |
| **超分后端** | CPU / QNN(NPU) / Vulkan / OpenVINO NPU·XPU | Vulkan + CPU（桌面）/ QNN（Android） |
| **HTTP/3 + ECH + DoH** | 三件套已实现并通过 APK 符号门禁 | v1.3.8 才有 DoH |
| **误操作防护** | 危险操作统一确认、Toast 可关闭可撤销、防连点 | 部分确认 |
| **QML 单一设计系统** | 令牌化，禁止颜色字面量，越界由门禁拦截 | QSS + 内联样式混用 |
| **跨平台单一前端** | 桌面与 Android 同一套 QML | Python 版用 `platform_mobile` 分叉 |

---

## 6. 统计与建议优先级

**总缺口 44 项**（P0 10 / P1 8 / P2 9 / P3 17）。

| 级别 | 数量 | 说明 |
|---|---|---|
| P0 | 10 | 真正影响日常使用，用户能明确感到缺失 |
| P1 | 8 | 阅读器体验，最高频场景 |
| P2 | 9 | 网络与下载，屏蔽词是"有字段没功能" |
| P3 | 17 | 设置项 6 + 平台能力 11 |

### 建议的补齐顺序

1. **P0 前四项**（用户最直接能感到）：分类浏览 → 搜索高级筛选 → 注册/找回密码 →
   云端观看记录 + 我的评论
2. **P1 的自动滚动/翻页 + 滚轮/双指缩放 + 全屏**：阅读器最高频；
   且 `turnMs`/`scrollStep`/`scrollMs` 已持久化，补消费者即可
3. **修两个"假功能"**：语言开关（无翻译资源）、帮助页文案（承诺全屏但没实现）
4. **P2 的屏蔽词 + 系统代理**：上游有、C++ 缺，实现成本不高
5. **P0 剩余**：本地漫画库导入/分类夹、批量 JM 号导入导出
6. P3 按实际需要取舍（macOS/Linux 打包、托盘、单实例只在需要时做）

### 不建议做

- **SMB / SMBv3**：既定决策不做，成本高、需求弱。
- **多语言**：除非确实需要 hk/en 用户，否则先隐藏开关，避免假功能。
- **JXL / AVIF 转换**：依赖额外编解码库，收益低。
- **开机自启 / 系统通知**：两边都没有，不是缺口。

---

## 7. 取证方法与可信度

- **本地 Python 版**：直接读 `python/src/`（64 个视图模块）+ `config/setting.py`（512 行，100+ 配置键），
  逐模块标注功能与行号。
- **当前 C++ 版**：逐页读 `qml/pages/*.qml` 与 `core/vm_*.cpp`，用 grep 交叉验证调用点
  （"有属性无调用者"类结论均经确认）。
- **上游两仓库**：本环境 `github.com` 主域被拦截，改用 `api.github.com` / `raw.githubusercontent.com` /
  jsDelivr 取得官方一手数据。
- **未逐条查证**：上游 v1.3.3–v1.3.6 的发布日期（GitHub API 匿名限流），不影响功能清单结论。
- **已知误判已修正**：初稿把"托盘/单实例"列为两边都无，实际 Python 版有（仅 Windows）；
  "开机自启/系统通知"两边都没有，不计入缺口。
