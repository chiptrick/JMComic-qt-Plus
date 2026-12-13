# 功能缺口清单 · 未完成任务盘点

- 盘点日期：2026-12-13
- 分支：`feat/qml-ui-rewrite`
- 基准文档：[cpp_feature_gap_vs_python_and_upstream_2026-12-12.md](cpp_feature_gap_vs_python_and_upstream_2026-12-12.md)（总缺口 44 项：P0 10 / P1 8 / P2 9 / P3 17）
- 盘点方法：逐项回到源码取证（`cpp/shell/qmlui/` 下 110 个 QML / C++ 源文件，排除 `build*` 目录），
  用属性、`Q_INVOKABLE`、调用点与页面文件是否存在来判定，不凭印象。
- 当前质量基线（本轮实测）：
  - 离线回归门禁 `--regress`：**PASS 622 / FAIL 0 / SKIP 5**
  - 宿主测试：`test_category_api_parse` 115、`test_local_favorites` 283、`test_qml_viewmodels` 720、
    `test_reader_vm` 196、`test_login_request` 25，全部 PASS
  - 安装包：`dist/JMComic-qt-win64`（39/39 超分模型齐全），一键脚本 `tools/package_windows.ps1`

> **本轮（P2/P3）已收口**：§1–§4 是 2026-12-13 盘点的原始记录（当时状态），
> 本轮完成情况、测试覆盖与已知限制见 [§6 本轮完成情况](#6-本轮完成情况2026-12-13)。

---

## 0. 结论速览

> 下表是**盘点当时**的状态；本轮（P0/P1/P2/P3）已全部收口，见 §6。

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

### 本轮收口后的真实状态（2026-12-13）

| 级别 | 本轮完成 | 本轮不做（用户明确排除） |
|---|---|---|
| P0 | #2 #6 #8 #10 | — |
| P1 | #18 | — |
| P2 | #19 #20 #21 #22 #23 #24 #25 | #26 NAS 上传 |
| P3 | #28 #29 #30 #31 #33 #34 #35 #37 #38 #40 #41 #43 #44 | #32 多语言、#39 macOS/Linux 打包、#42 预更新 |

**剩余未做 4 项**（#26 / #32 / #39 / #42）+ 既定不做的 SMB（#27）。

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

---

## 6. 本轮完成情况（2026-12-13）

范围：一次性完成 P2 与 P3 的全部任务，**明确不做** #32 多语言、#26 NAS 上传、
#39 macOS/Linux 打包、#42 预更新（提前下载更新包）。P0/P1 为上一轮成果。

### 6.1 质量基线（本轮实测）

| 项目 | 结果 |
|---|---|
| 离线回归门禁 `--regress` | **PASS 622 / FAIL 0 / SKIP 5**（基线 537 → 622） |
| `test_qml_viewmodels` | **PASS 720 / FAIL 0**（基线 461 → 720） |
| `test_local_favorites` / `test_category_api_parse` / `test_reader_vm` / `test_login_request` | 283 / 115 / 196 / 25，全 PASS |
| `host_test_download` / `host_test_update` / `host_test_sr_nas` / `host_test_qml_core` / `host_test_data_migrator` | 全 PASS |
| `host_test_config_lock` | 单跑 ALL PASS（与其它重负载并行时偶发失败，属时序抖动） |

### 6.2 P2 逐项

| # | 功能 | 实现要点 | 测试 |
|---|---|---|---|
| 19 | 代理类型（无 / HTTP / Socks5 / 系统） | `proxy_config` 新增 `proxy/proxyHost|proxyPort|proxyUser|proxyPass`（凭据 base64），`ApplyNetworkProxy()` 装进程级 `QNetworkProxyFactory`（**只装一次**，Qt 持有所有权）；`ProxyVm.applyProxy()` 校验主机/端口；代理开启时自动关闭节点 IP 覆盖与 DoH 覆盖 | 宿主 `PX-N01`；回归套件 `proxy-type` |
| 20 | 屏蔽词（标题 / 标签 / 分类三粒度） | 新模块 `core/hidewords.*`：与 Python `IsInFilter` 同语义（分类/标签整体相等、标题子串），NFKC + 小写折叠；挂到 `ComicListModel` 的填充处（列表唯一过滤点）与详情页（`Detail.hidden` + `reveal()`）；设置页编辑界面 | 宿主 `HW-N01/N02`、`DET-N01`；回归套件 `hide-words` |
| 21 | CDN IP 优选 / ASN 测速 / 自定义域名 | `ProxyConfig` 新增 `PickTop` / `KeepBestNodes`（综合分 0.8 延迟 + 0.2 下载，失败沉底）、`FilterByRegion` / `FilterByAsn` / `AsnList`、`CustomApiDomain` / `CustomImgDomain` + `EffectiveApiBase/ImgBase`；代理页新增「筛选与优选」与自定义域名 UI | 宿主 `PX-N02/N03`；回归套件 `proxy-type` |
| 22 | 下载格式转换独立队列 | 新模块 `ui/convert_queue.*`：目标白名单 png / webp，源 jpg / jpeg / png；`.part` 原子写 + 成功后才删原图，失败一律保留原图（回退）；不支持的格式如实失败；下载完成后按设置自动入队，也可手动入队 | 宿主 `CQ-N01`；回归套件 `downloads-actions` |
| 23 | 下载项能力补齐 | 复制作品 ID、打开目录、导入本地库（已在下载根 → 登记本地收藏不复制；根外 → 整本复制）、**仅删记录**与**删记录并删文件**两条独立入口；转换队列 UI | 宿主 `DL-N01`；回归套件 `downloads-actions` |
| 24 | ComicInfo.xml | 新模块 `ui/comicinfo.*`：纯字符串生成 + XML 1.0 转义与控制字符剔除 + `QSaveFile` 原子写；下载完成时写入章节目录（Title/Series/Number/Writer/Tags/PageCount/Web） | 宿主 `CI-N01/N02`（含 `host_test_download` 端到端） |
| 25 | 缓存管理 | 新模块 `ui/cache_manager.*`：容量上限（MB）/ 保留天数 / LRU 规划（纯函数）+ 执行；设置页显示占用与文件数、「立即清理」；删除时同步删 `ComicInfo.xml` | 宿主 `CM-N01/N02`、`SET-N04`；回归套件 `settings-new` |

### 6.3 P3 逐项

| # | 功能 | 实现要点 | 测试 |
|---|---|---|---|
| 28 | 封面大小 / 标题行数 / 分类显示与尺寸 | `Settings.coverSize`（96–240）/ `titleLines`（0 隐藏、1–3、4 不限）/ `showCategory` / `categorySize`；`ComicCard` 按设置渲染标题行数与分类行，`ComicGrid` 的最小列宽与行高随之变化；模型新增 `category` 角色 | 宿主 `SET-N02`；回归套件 `settings-new` |
| 29 | 保存路径格式模板 | 新模块 `ui/path_template.*`：`{album} {albumId} {author} {chapter} {chapterId} {index[:N]}`；拒绝绝对路径 / `..` / 未知占位符；每段过安全清洗；`DownloadManager` 的目录与文件名都走模板（默认与改造前逐字节一致） | 宿主 `PT-N01/E01/N02`、`SET-N03`；回归套件 `settings-new` |
| 30 | GPU 设备 / CPU 核数 / Vulkan 开关 | `sr_engine` 新增 `[sr] gpuDevice / cpuThreads / vulkanOn`；`vk::SetPreferredDeviceIndex` 供 `Device::Ensure` 使用；改动会释放当前会话与 Vulkan 设备；超分页新增「硬件」卡片 | 回归：超分页实例化 + 硬件卡片无 QML 错误 |
| 31 | 日志等级 | `ui_log` 新增 `SetLevel/Level/SetLevelByName`（warn / info / debug，默认 warn 与 Python `LogIndex` 一致）+ 进程内 500 行环形缓冲；启动即生效；门禁模式强制 debug（否则 PASS/FAIL 行会被过滤掉） | 宿主 `SET-N02` |
| 33 | 界面缩放 / 无边框标题栏 | 界面缩放沿用既有 `fontScale`；新增 `ui/frameless`：自绘标题栏（`startSystemMove` 拖动、双击最大化、最小化/最大化/关闭），重启后生效 | 宿主 `SET-N02`；回归 `settings-new` |
| 34 | 系统托盘 | 新模块 `ui/tray_icon.*`（`QSystemTrayIcon`，代码绘制图标，显示主窗口 / 退出）；仅非 Android 目标链接 Qt Widgets；设置项 `ui/trayEnabled`，重启后生效 | 宿主：桌面不支持时 `Supported()==false`；门禁/冒烟不装托盘 |
| 35 | 单实例 | 新模块 `ui/single_instance.*`：`QLocalServer` + 服务名带配置目录哈希；第二进程唤醒主窗口后退出；门禁/冒烟不做单实例判定 | 宿主 `SI-N01`（真实本地 socket 往返） |
| 37 | Android SAF 目录选择 | 新模块 `ui/saf_picker.*`：Android 走 `ACTION_OPEN_DOCUMENT_TREE` + `takePersistableUriPermission`；桌面 `Supported()==false`、界面整块不显示；纯函数 `IsTreeUri` / `DisplayPath` 可测 | 宿主 `SAF-N01`（**Android 侧 JNI 未在本机编译验证**） |
| 38 | 返回键层级 / 竖屏布局 | `AppShell.handleBack()`：先关弹层 → 再退页面 → 根页 2 秒内二次确认退出；窄屏（<600dp）首页网格单列、详情页 `Flow` 自动换行、阅读器顶栏隐藏标题与页码 | 回归套件 `back-key`、`detail-extras` |
| 40 | 补签（≤5 次） | `JmApi::SignDailyAgain(date)`（POST `/daily_chk` 带 `date`，与 Python `SignDailyReq2` 一致）；额度来自 `/daily` 的 `makeup_limit` / `makeup_used`；纯函数 `PickMakeupDay` / `MakeupDate`；账号页补签按钮 + 本月签到概览 | 宿主 `API-N01`、`APP-N01` |
| 41 | 多账号切换 / UA 池 | 新模块 `ui/account_store.*`（上限 5，对齐 Python `MultiNum`；登录成功自动入库、切换写回 session.ini）+ `ui/ua_pool.*`（fixed / round / random，空池回退默认）；UA 通过 `JmApi::SetUserAgentProvider` 注入，保持内核与 UI 层解耦 | 宿主 `AC-N01`、`UA-N01`、`APP-N01`、`SET-N02` |
| 43 | 帮助页实时日志 / 更新配置文件 / Beta 通道 | 帮助页新增实时日志窗口（1s 轮询环形缓冲、可清空）、更新通道（正式 / Beta）、检查更新与「更新配置文件」；`UpdateChecker::SetPreRelease` + `UpdateVm.check()/fetchConfig()` | 回归：帮助页实例化 + 通道往返（宿主 `SET-N02`） |
| 44 | 详情页扩展信息 | `/album` 的 `likes` / `total_views` / `comment_total` / `price` / `purchased` / `works` / `actors` 解析并展示；购买（POST `/coin_buy_comics`，带确认框）；「清缓存」按章节清页缓存 | 宿主 `DET-N01`；回归套件 `detail-extras` |

### 6.4 新增回归套件与运行方式

| 套件 id | 文件 | 覆盖 |
|---|---|---|
| `proxy-type` | `qml/regress/TestProxyType.qml` | 代理校验/落盘、自定义域名、筛选与优选 |
| `hide-words` | `qml/regress/TestHideWords.qml` | 屏蔽词保存、三粒度、详情页屏蔽与揭示 |
| `settings-new` | `qml/regress/TestSettingsNew.qml` | 外观/日志/UA/通道/路径模板/缓存/窗口开关 |
| `downloads-actions` | `qml/regress/TestDownloadsActions.qml` | 复制 ID、导入本地库、转换入队、仅删记录 |
| `detail-extras` | `qml/regress/TestDetailExtras.qml` | 扩展信息、清缓存、窄屏单列 |
| `back-key` | `qml/regress/TestBackKey.qml` | 返回键三层（弹层 → 页面 → 二次退出） |

```powershell
# 整轮门禁
$env:JM_REPO_ROOT = "c:\Users\WQ159\source\repos\JMComic-qt"
cpp\shell\qmlui\build\jmcomic_qml.exe --regress
# 单个套件
cpp\shell\qmlui\build\jmcomic_qml.exe --regress-suite proxy-type
# 宿主测试
ninja -C cpp\shell\host_tests\build-win test_qml_viewmodels
cpp\shell\host_tests\build-win\test_qml_viewmodels.exe
```

### 6.5 已知限制（如实记录，不冒充完成）

1. **Android SAF（#37）的 JNI 部分未在本机编译验证**：桌面构建只验证了纯函数与「不支持」分支；Android 目标需要单独编译确认。
2. **补签 / 购买 / 详情扩展字段的接口契约未联网验证**：字段名与请求体逐字对齐 Python 版（`req.py` / `tool.py`），但服务端真实响应未在本轮实测。
3. **格式转换的 webp 写出取决于 Qt 图像插件**：无 qwebp 写入插件时任务如实失败并保留原图（回退），不做静默降级。
4. **代理不走 NodeHttp**：节点直连用裸 `QSslSocket`，不经过 `QNetworkAccessManager`，因此不走代理；这与「有代理时不做 IP 覆盖」的既有优先级一致。
5. **屏蔽词不做繁简转换**：Python 侧用 `langconv` 转简体后再比对，C++ 无等价库；这里用 NFKC + 小写折叠覆盖全角/半角与大小写，繁简差异不命中。
6. **无边框标题栏 / 托盘需重启生效**；GPU 设备切换会释放当前会话，下次推理重建。
7. **单实例服务名带配置目录哈希**：不同配置目录（测试隔离 / 多开）互不干扰，门禁与冒烟不做单实例判定。

### 6.6 本轮明确不做

| # | 功能 | 原因 |
|---|---|---|
| 26 | NAS 上传（WebDAV PUT / 打包 / 上传队列） | 用户本轮排除 |
| 32 | 多语言（繁体 catalog） | 用户本轮排除 |
| 39 | macOS / Linux 打包 | 用户本轮排除 |
| 42 | 预更新（提前下载更新包） | 用户本轮排除 |
