# 功能缺口清单 · 未完成任务盘点

- 盘点日期：2026-12-13
- 分支：`feat/qml-ui-rewrite`
- 基准文档：[cpp_feature_gap_vs_python_and_upstream_2026-12-12.md](cpp_feature_gap_vs_python_and_upstream_2026-12-12.md)（总缺口 44 项：P0 10 / P1 8 / P2 9 / P3 17）
- 盘点方法：逐项回到源码取证（`cpp/shell/qmlui/` 下 110 个 QML / C++ 源文件，排除 `build*` 目录），
  用属性、`Q_INVOKABLE`、调用点与页面文件是否存在来判定，不凭印象。
- 当前质量基线（本轮实测）：
  - 离线回归门禁 `--regress`：**PASS 500 / FAIL 0 / SKIP 5**
  - 宿主测试：`test_category_api_parse` 115、`test_local_favorites` 283、`test_qml_viewmodels` 318、
    `test_reader_vm` 196、`test_login_request` 25，全部 PASS
  - 安装包：`dist/JMComic-qt-win64`（39/39 超分模型齐全），一键脚本 `tools/package_windows.ps1`

---

## 0. 结论速览

| 状态 | 数量 | 说明 |
|---|---|---|
| ✅ 已完成 | 14 | 见 §5 附录 A |
| ⚠️ 部分完成 | 9 | 主链路可用，仍缺关键子能力，见各条目「还差什么」 |
| ❌ 未开始 | 20 | 见 §1–§4 |
| ⛔ 既定不做 | 1 | SMB / SMBv3 |

**未完成合计 29 项**（9 项部分完成 + 20 项未开始）。按优先级分布：

| 级别 | 总数 | 已完成 | 部分完成 | 未开始 |
|---|---|---|---|---|
| P0 | 10 | 6 | 3 | 1 |
| P1 | 8 | 7 | 0 | 1 |
| P2 | 9 | 0 | 2 | 6（另 1 项不做） |
| P3 | 17 | 1 | 4 | 12 |

> P1 阅读器缺口（自动滚动/翻页、滚轮/双指/双击缩放、亮度/夜间、全屏、复制保存、跨章、GIF）
> 已在上一轮全部补齐，并各有独立回归套件；本轮只剩「首次进入帮助浮层」一项。

---

## 1. P0 · 未完成（4 项）

### 1.1 ⚠️ #2 搜索高级筛选 —— 部分完成

- 现状：`PageSearch.qml` 只有 3 个排序按钮（`mr` / `mv` / `tf`），`vm_search.h` 只暴露 `order` 一个筛选属性。
- 还差什么：
  - 5 种搜索类型（`site` / `work` / `author` / `tag` / `character`）；
  - 年 / 月筛选；
  - 第 4 种排序（`mv_m` / `mv_w` / `mv_t` / `mp` 等上游支持的其余项）。
- 证据：`core/vm_search.h:17-26`（无 type / year / month）；`qml/pages/PageSearch.qml:42-52`（3 个排序）。
- 建议：给 `SearchVm::search()` 增加 `type/year/month` 参数并透传到 `/search`，页面加一行折叠筛选区。
  参考 Python `search_view.py:65-75,103-137`。

### 1.2 ⚠️ #6 评论分页 / 全站评论 / 子评论独立页 —— 部分完成

- 现状：分页与「加载更多」已完成（`PageComments.qml:81`、`Comments.loadMore()`），楼中楼回复内联在列表里（`sendReply`）。
- 还差什么：
  - **全站评论**页（`/forum`，`forum` 关键字仅 4 处命中，未成页）；
  - **子评论独立页**（点「查看 N 条回复」进入独立列表，而不是只折叠展开）。
- 证据：`core/vm_comments.h` 只有 `load(albumId)` / `loadMore()` / `sendReply()`；无 `allComment*` / `subComment*` 属性。
- 建议：新增 `PageSubComments.qml` 与 `PageAllComments.qml`，复用 `CommentItem`；VM 侧加 `loadForum()` 与 `loadSub(commentId)`。

### 1.3 ⚠️ #8 本地漫画库（导入 / 分类夹 / 批量移动删除）—— 部分完成

- 现状：单目录读取、多章节列表与「全部阅读」已完成（`localChapters` / `jumpToLocalChapter`，见 P1 跨章阅读）；
  本地收藏夹的「文件夹」能力也已具备（`createLocalFolder` / `moveLocalFavorite`）。
- 还差什么：
  - **导入目录 / 导入 zip / 拖放导入**（`importDir`、`dragEnter`、`zip` 关键字全为 0）；
  - **批量移动 / 批量删除**（现在只有单条移动）。
- 证据：`qml/pages/PageLibrary.qml`、`core/vm_library.h`（无 import / batch 接口）。
- 建议：先做「导入目录」（`QFileDialog` + 复制/登记到库根），再做 zip 解包与拖放；
  批量为列表加多选模式，复用 `moveLocalFavorite` 的落盘逻辑。

### 1.4 ❌ #10 批量下载：JM 号导入 / 导出 —— 未开始

- 现状：无任何入口（`importBatch` / `batchImport` / `jmIdList` 均 0 命中）。
- 还差什么：JM 号文本导入（换行/逗号分隔，上限 1000）、4 种导出格式、导入后批量入队。
- 建议：新增 `PageBatchAdd.qml` + `vm_batchadd`；解析与去重逻辑可放宿主测试（纯函数，易测）。
  参考 Python `download_some_edit_view.py:31-46`、`download_some_output_view.py:39-42`。

---

## 2. P1 · 未完成（1 项）

### 2.1 ❌ #18 首次进入阅读器的帮助浮层 —— 未开始

- 现状：无（`firstRun` / `helpOverlay` / `readHelp` 全为 0 命中）；`PageHelp.qml` 只是静态文案页。
- 还差什么：首次进入 `PageReader` 时浮层提示「左右滑翻页 / 双击缩放 / F11 全屏 / F5 自动滚动」，
  并提供「不再提示」写入 `ui.ini`。
- 建议：`ui.ini` 加 `reader/helpShown`（已有偏好读写通道），浮层复用 `ConfirmDialog` 风格组件。

---

## 3. P2 · 未完成（8 项，另 1 项不做）

### 3.1 ❌ #19 HTTP / Socks5 / 系统代理类型设置 —— 未开始

- 现状：`ProxyVm` 只有 6 条分流线路、节点测速、自定义 IP、DoH/ECH/HTTP3；**没有代理类型入口**
  （`HttpProxy` / `ProxyType` / `useSystemProxy` 均 0 命中；`Socks5Proxy` 唯一 1 处是门禁用的死代理）。
- 建议：`ui.ini` 加 `proxy/type|host|port|user|pass`，在 `ProxyConfig` 落成 `QNetworkProxy`；
  页面加「代理类型」下拉（无 / HTTP / Socks5 / 系统）。

### 3.2 ❌ #20 屏蔽词 —— 未开始

- 现状：`hideWordList` 在 QML/C++ 层已 0 命中（字段与读写也一并被清理）。
- 还差什么：三种粒度（分类 / 标签 / 标题）+ 编辑界面 + **实际过滤点**（列表与详情）。
- 建议：先做「标题/标签包含即隐藏」的纯函数过滤器，挂到 `ComicListModel` 的填充处，
  再补编辑界面；筛选函数适合做宿主测试（含空词、全角/半角、大小写边界）。

### 3.3 ⚠️ #21 CDN IP 优选 / ASN 测速 / 自定义域名 —— 部分完成

- 现状：节点测速、线路测速、自定义 IP 已完成（`vm_proxy.h`：`testLines` / `testNodes` / `applyCustomIps`）。
- 还差什么：IP 优选策略（按延迟/成功率自动排序保留）、地区 ASN 测速、**自定义域名 UI**。

### 3.4 ❌ #22 下载格式转换（独立转换队列）—— 未开始

- 现状：`ConvertFmt` / `convertFmt` / `ConvertTo` 全为 0 命中，仍是「下载即落盘」单队列。
- 还差什么：下载队列 + 转换队列双队列、格式白名单（bmp/png/jpg/webp/…）、转换失败回退。
- 建议：先只做 jpg→png/webp 两条（Qt 自带编解码即可，不引入新依赖），JXL/AVIF 维持不做。

### 3.5 ⚠️ #23 下载项右键菜单能力 —— 部分完成

- 现状：暂停 / 继续 / 重试 / 删除 / 打开目录（`openDir` 3 处命中）可用。
- 还差什么：复制漫画 ID、导入到本地库、NAS 上传、**删除记录并删除文件**（现在只删记录）。

### 3.6 ❌ #24 ComicInfo.xml 生成 —— 未开始

- 现状：`ComicInfo` 全仓 0 命中。
- 建议：下载完成回调里写一个最小 `ComicInfo.xml`（Title / Series / Writer / Tags / PageCount），
  纯字符串生成，宿主测试可直接断言 XML 结构与转义。

### 3.7 ❌ #25 缓存管理（容量上限 + 清理策略）—— 未开始

- 现状：`cacheLimit` / `cacheSize` / `clearCache` 全为 0；设置页只能改缓存目录。
- 建议：`ui.ini` 加 `cache/maxMb|maxDays`，启动与退出时按 LRU 清理；设置页显示当前占用与「立即清理」。

### 3.8 ❌ #26 NAS 上传（WebDAV PUT / 打包 / 上传队列）—— 未开始

- 现状：只有浏览与下载（`vm_nas.cpp` 有 8 处 WebDAV 读操作）；`upload` / `uploadTask` 全为 0。
- 还差什么：WebDAV PUT 上传、zip/cbz 打包、3 种目录策略、上传队列与进度。
- 说明：SMB / SMBv3 维持既定决策不做（见 §4.9）。

---

## 4. P3 · 未完成（16 项）

### 4.1 ⚠️ #30 GPU 设备 / CPU 核数 / Vulkan 开关 —— 部分完成

- 现状：推理后端与 Tile 已有；`gpuDevice` / `cpuThreads` / `vulkanEnabled` 均为 0。
- 还差什么：GPU 设备选择、CPU 线程数、Vulkan 加速总开关（现在只能靠环境/默认值）。

### 4.2 ⚠️ #32 多语言 —— 部分完成

- 现状：**已真正接线**——`main.cpp:96-118` 用 `QTranslator` 加载 `:/i18n/jmcomic_%1.qm`，
  `CMakeLists.txt:103-110` 用 `qt_add_translations` 把 `translations/jmcomic_en_US.ts` 编进二进制。
- 还差什么：**繁体（hk）catalog 缺失**（只有 `en_US`），以及设置页语言项是否显示「已翻译」状态的提示。
- 建议：补 `translations/jmcomic_zh_HK.ts` 并在 CMake 的 `TS_FILES` 追加一行即可。

### 4.3 ⚠️ #33 界面缩放 / 无边框标题栏 —— 部分完成

- 现状：字体缩放 0.85–1.5 可用；`windowScale` 0 命中，标题栏模式无开关。

### 4.4 ⚠️ #38 Android 返回键层级 / 竖屏布局 —— 部分完成

- 现状：底栏与返回键、双指缩放已有；**竖屏特化布局**没有（`portrait` 0 命中，`orientation` 仅用于列表方向）。
- 还差什么：窄屏（<600dp）下首页/详情单列、阅读器工具栏换行。

### 4.5 ❌ #28 封面大小 / 标题行数 / 分类显示与尺寸 —— 未开始

- `coverSize` / `titleLines` 均 0 命中，卡片尺寸仍写死。

### 4.6 ❌ #29 保存路径格式（作品名 / 作者名 / 作者目录 / 文件名模板）—— 未开始

- `savePathFormat` 0 命中，下载路径规则写死。

### 4.7 ❌ #31 日志等级（warn / info / debug）—— 未开始

- `logLevel` 0 命中；日志始终全量输出。

### 4.8 ❌ #34 系统托盘 —— 未开始

- `QSystemTrayIcon` / `TrayIcon` 0 命中。

### 4.9 ❌ #35 单实例（QLocalServer 唤醒主窗）—— 未开始

- `QLocalServer` 0 命中；重复启动会开第二个窗口。

### 4.10 ❌ #37 Android SAF 目录选择 —— 未开始

- `SAF` 相关命中均为 `SafeFileName` / `SafeToken`（同名误命中），无系统文件选择器与持久授权；
  仍是手填路径 + 建议列表。

### 4.11 ❌ #39 macOS / Linux 打包 —— 未开始

- 只有 Windows（`dist/`）与 Android（`build-android-x86_64/`）。

### 4.12 ❌ #40 补签（补打卡，≤5 次）—— 未开始

- `补签` / `signAgain` / `daily_chk` 全为 0；只有当日签到。

### 4.13 ❌ #41 多账号切换 / UA 池 —— 未开始

- `uaPool` / `UserAgentPool` 0 命中；单账号、固定 UA。

### 4.14 ❌ #42 预更新（提前下载更新包）—— 未开始

- `prefetchUpdate` / `preDownloadUpdate` 0 命中；只有检查更新 + 按需下载。

### 4.15 ❌ #43 帮助页：实时日志窗口 / 更新配置文件 / Beta 通道 —— 未开始

- `PageHelp.qml` 仍是静态文案（只承诺了 F5/F11 等快捷键说明），无日志窗口与配置文件操作。

### 4.16 ❌ #44 详情页扩展信息 —— 未开始

- 详情页只有标题/作者/标签/简介/章节/下载收藏（`PageDetail.qml`），
  缺点赞数、浏览数、评论数、购买 Jcoin、清缓存、NAS 上传入口。

---

## 5. 附录

### 附录 A · 已完成（14 项）

| # | 功能 | 完成标志 |
|---|---|---|
| 1 | 分类浏览 | `core/vm_category.*` + `PageCategory.qml`（真实分类树/排序/分页） |
| 3 | 注册 / 找回 / 重发验证 / 验证码 UI | `core/vm_accountops.*` + `PageAccount.qml` |
| 4 | 云端观看记录 | `Library.watchList` / `loadWatchList` / `loadMoreWatchList` |
| 5 | 我的评论 | `core/vm_mycomments.*` + `PageMyComments.qml` |
| 7 | 设置页缓存 / 下载目录可改 | `PageSettings.qml:20-48`（`FolderDialog` + `editCacheDir` / `editDownloadDir`） |
| 9 | 本地收藏夹（含文件夹） | `core/localfavoritestore.*`、`createLocalFolder` / `moveLocalFavorite` |
| 11 | 自动滚动 / 自动翻页 | `PageReader.qml:86-160`（真实 Timer 消费 `turnMs`/`scrollStep`/`scrollMs`） |
| 12 | 滚轮翻页 / 双指缩放 / 双击缩放 | `PageReader.qml`（WheelHandler / PinchHandler / `toggleDoubleTapZoom`） |
| 13 | 亮度 / 夜间滤镜 | `PageReader.qml:296-305,620-639` |
| 14 | 全屏阅读（F11） | `PageReader.qml:658-659,790`（`Window.window.visibility`） |
| 15 | 复制图片 / 另存当前页 | `Reader.copyImage` / `Reader.saveImage` + `PageReader.qml:664-669` |
| 16 | 跨章节连续阅读 | `autoNextChapter()` / `openChapterAt` |
| 17 | GIF / 动图播放 | `ReaderImage.qml` 用 `AnimatedImage` |
| 36 | 跟随系统深浅色 | `Theme.mode = system` |

对应回归套件：`qml/regress/TestReaderAutoScroll | TestReaderZoom | TestReaderFullscreen | TestReaderGif |
TestDetailChapters | TestPopupWheel | TestLoginRequest`。

### 附录 B · 既定不做（1 项）

| # | 功能 | 理由 |
|---|---|---|
| 27 | SMB / SMBv3 | 成本高、需求弱，见 [cpp_ui_audit_2026-12-09.md](cpp_ui_audit_2026-12-09.md) §6.4 |

### 附录 C · 建议补齐顺序

1. **P0 收口**：搜索高级筛选（#2）→ 评论全站/子评论页（#6）→ 本地库导入与批量（#8）→ 批量 JM 号（#10）
2. **P1 收尾**：首次阅读帮助浮层（#18），顺便修掉「帮助页文案承诺全屏」的历史不一致（已随全屏实现消除）
3. **P2 低成本高收益**：屏蔽词（#20）→ 代理类型（#19）→ 缓存管理（#25）→ ComicInfo（#24）
4. **P3 按需**：繁体 catalog（#32，一行 CMake）→ 托盘/单实例（#34/#35）→ 其余按实际用户反馈取舍
5. 平台类（#39 macOS/Linux、#37 SAF）与重型项（#22 格式转换、#26 NAS 上传）单独排期

### 附录 D · 本次盘点未改动任何产品代码

本文件只做状态盘点；表中「证据」列的行号以当前工作区代码为准，若后续改动需同步更新。
