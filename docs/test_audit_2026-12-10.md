# JMComic-qt 测试资产审查与测试设计

- 日期：2026-12-10
- 分支：`feat/qml-ui-rewrite`（QML 页面层；旧 Qt Widgets 页面层已在 `fe75526` 删除）
- 审查范围：`cpp/shell/qmlui`（`--regress`）、`cpp/shell/host_tests`、`cpp/tools`、`tools/e2e`、`python/script/test_*.py`
- 审查方式：**只读读码 + 静态取证**。

> **执行状态声明（重要）**
> 本文档中的所有结论均来自读码取证。**未构建、未运行任何测试或脚本**，因此：
> - 文档中出现的任何 PASS/FAIL 数字都是**引用自提交信息或既有报告**，不是本次实测结果；
> - 第四节列出的"真实缺陷"是**读码确证的逻辑缺陷**，未通过运行复现；
> - 第六节给出的新测试脚本**未编译、未运行**，需要一次真实构建才能确认可用。

---

## 0. 摘要

1. **当前唯一守护产品的门禁是 `jmcomic_qml.exe --regress`**（进程内、离线、QML 驱动）。它的设计是对的（SKIP 单列不冒充通过、FAIL 非 0 退出、90s 看门狗、配置目录隔离），但**未接入任何 CI**——`.github/workflows/CI.yml` 与 `android.yml` 只跑 Python 侧。
2. 该门禁存在**两处假测试**：危险确认框的焦点断言断言的是一个静态属性（恒真），且确认框是驱动自建实例而非页面真实接线。
3. 读码确证 **8 个当前代码中的真实缺陷**（迟到响应覆盖、搜索历史顺序反转、退出登录不清进程内凭证、非法主题值永久落盘、缓存目录不校验可写性、卡片溢出永不被检查、数据目录未隔离、UI 性能门禁在数据缺失时静默通过）。
4. `tools/e2e` 整套 PowerShell E2E **驱动的是已删除源码的僵尸二进制**，今天仍能跑出结果，同时会**改写用户真实配置**（字体大小、代理节点、真实目录移动），且其中两处代码已被重编码损坏成死代码。
5. `cpp/shell/host_tests` 5 个二进制中**只有 1 个**被 `run_host_tests.sh` 执行；`host_test_jm_api` 的高质量离线契约断言从未被任何入口调用。
6. 旧 widget 层的回归套件随页面层一起失效，其覆盖的**非法 `--page`、窄屏/移动布局、截图非空白、会话残留清理**能力目前无人接手。

---

## 1. 审计范围与方法

| 类别 | 已审计 | 未审计（原因） |
|---|---|---|
| QML 回归门禁 | `qml/Regression.qml`(623 行)、`core/regression.{h,cpp}`、`main.cpp`、`AppShell.qml`、`Main.qml`、`Nav.qml`、`ConfirmDialog.qml`、`ComicGrid.qml` | 其余 16 个页面 QML 的逐行审查（超出范围） |
| 内核 | `vm_*.cpp/h`（全部）、`page_loader.cpp`、`historystore.cpp`、`comicmodel.cpp`、`theme.cpp`、`search_history.cpp`、`session.cpp`、`ui_prefs.cpp`、`app_paths.cpp`、`data_migrator.cpp`（经子代理）、`download_manager` / `update_checker` / `sr_plugin` / `jm_api` / `net_client` / `proxy_config` / `nas_store`（经子代理通读） | `quic/`、`tls/`、`vk/` 后端实现细节 |
| C++ 宿主测试 | `host_tests/` 全部 5 个测试文件 + `CMakeLists.txt` + `run_host_tests.sh` | — |
| Python 工具 | `cpp/tools/` 全部 22 个脚本（经子代理逐个审计） | — |
| E2E | `tools/e2e/` 全部 9 个文件（经子代理逐个审计 + 自行核对 flag 与编码） | — |
| Python 产品测试 | `python/script/test_*.py` 3 个 | `python/android/tools/*` 约 40 个 host_test（~10k 行，属遗留 Python 产品；需先确认 Python 版是否仍在发布） |

判定口径：
- **真实有效**：有业务断言，缺陷存在时会失败，运行条件真实或合理隔离。
- **弱**：有断言但只覆盖浅层 / 实现细节 / happy path，缺陷敏感性不足。
- **假测试**：断言恒真、只验证 mock 被调用、只断言不抛异常、测的是自建实例而非真实接线。
- **无效**：测试目标无业务价值、重复 trivial、测框架/第三方库、目标代码或资产已删除。
- **不稳定**：依赖时间/顺序/共享数据/网络/随机数/外部服务，未隔离未清理。
- **过时**：对应代码/接口/配置已变更，仍按旧契约测试。

---

## 2. 现有测试清单与逐项判定

### 2.1 `cpp/shell/qmlui` — `--regress` 离线回归门禁

入口：`main.cpp:97`（`--regress`）→ `main.cpp:129-130`（隔离配置）→ `main.cpp:156-159`（阻断网络 + 注册 `Regress` 单例）→ `main.cpp:191-214`（加载 `Regression.qml` 驱动）。
驱动：`qml/Regression.qml`；计数/打印/退出码/看门狗：`core/regression.cpp`。

| 用例组 | 位置 | 判定 | 证据与理由 |
|---|---|---|---|
| 离线前置：域名指向死端口、配置目录隔离 | `Regression.qml:218-227` | **弱** | 只断言"配置项被设置成死端口"，不断言"没有真实请求发生"；`configIsIsolated()`（`regression.cpp:114-119`）只校验 `ConfigDir()`，**数据目录未隔离**（见 §4-D8） |
| 页面注册表 16 页齐全 | `:230-247` | 真实有效 | 缺页会失败；但只校验"存在"，不校验未知 id 的行为（旧套件有，已随删除丢失） |
| 每页：成为当前页 / 实例化无 QML 错误 | `:149-157` | 真实有效 | 能抓实例化失败、绑定错误、组件缺失 |
| 每页：左/右/下无溢出 | `:158-173` + `regression.cpp:232-301` | **部分有效** | 覆盖了 `c93f652` 修的那类（页面级 Column padding）；但 `boundsViolations` 跳过 `QQuickListView/QQuickGridView` 整棵子树（`regression.cpp:245-247`），而卡片正是 `ComicGrid.qml:26-44` 的 `GridView` 委托 → **卡片类溢出永不被检查**（§4-D6）；且只在离线空态跑 |
| 导航语义 8 条 | `:252-331` | 真实有效 | push/pop/go/reset 的栈深与当前页都断言，含"根页 pop 是空操作" |
| 主题 9 组合 × 3 + 令牌对比 | `:334-357` | **弱** | `Theme.bg.toString() !== ""` 属"只断言非空"；只测 3 个合法强调色，**非法值不测**（§4-D4）；不验证页面真的按新令牌重绘 |
| 设置往返（主题/字号/阅读偏好/下载/缓存目录） | `:360-474` | 真实有效 | 内存值 + `ui.ini` 落盘双通道断言；夹紧边界也测（字号上限 1.5、zoom 500、turnMs 500）。**缺口**：字号下限 0.85、缓存目录不可写（§4-D5） |
| 下载队列离线操作 | `:476-533` | **弱** | "继续"断言 `state ∈ {0,1,2}`（`:504`）过宽；不测非法/重复转移；用内核 API 直接入队而非页面入口 |
| 危险确认框 | `:536-587` | **假测试（部分）** | ① `cancelBtn.focus === true`（`:551`）断言的是 `ConfirmDialog.qml:73` 的静态 `focus: true`，删掉 `onOpened` 的 `forceActiveFocus()`（`:78-82`）照样通过；`activeFocus` 只打印不断言（`:554-555`）。② 确认框是驱动自建实例（`:44`），页面若不再使用确认框门禁仍全绿。③ "点确认才触发"直接调 `confirmBtn.clicked()` 信号（`:575`），且从不校验确认后自动关闭 |
| SKIP 汇总 4 条 | `:590-598` | **真实有效（做法正确）** | 显式打印"SKIP 是「未验证」，不是通过"（`regression.cpp:208-209`），值得保留 |
| 恢复设置 | `:601-621` | 真实有效 | 断言恢复原值 |
| 收尾：无残留 QML 错误 | `regression.cpp:197-200` | 真实有效 | 页面"没崩"不等于"起来了" |

**门禁可信度结论**：能信任它抓 QML 崩溃、导航栈错误、设置不落盘、页面级容器溢出；**不能**信任它抓确认框行为、卡片布局、非法输入、登录态、并发与迟到响应、下载状态机非法转移。

**门禁自身的运行条件问题**：
- `pageStep` 每页只等 160ms（`Regression.qml:144`）。慢机器上页面未完成布局就越界检查 → **漏报**（不会误报）。
- 启动时 `DownloadManager::Root()` 会在**真实**数据目录 `mkpath`（`download_manager.cpp` `Root()` → `DefaultRoot()` = `AppPaths::DataDir()/download`），且 `LoadPersisted()` 会把**用户真实下载队列**读进 `Downloads.tasks`，使 `baselineTasks` 依赖机器状态。
- `HistoryStore` 读**真实** `history.json`（`AppPaths::DataDir()` 不受 `JM_UI_CONFIG` 约束，`app_paths.cpp:129-153`）→ 书架页内容随用户数据变化，布局断言不可复现。

### 2.2 `cpp/shell/host_tests/` — C++ 宿主测试

| 文件 | 判定 | 证据 |
|---|---|---|
| `run_host_tests.sh` | **无效（接线缺失）** | `cmake --build` 编译全部目标，但**只运行 `host_test_net_client`**（`:41-45`）；其余 4 个二进制永不执行 |
| `host_test_net_client.cpp`(273) | **真实有效** | 本地 `QTcpServer` 确定性复现 200 / 404 / 超时 / maxBytes 截断 / POST 回显 / 拒连重试 / 非法 scheme / 单通道，断言含 `attempts`、`bodyLen`、`errorCode`。无外网、无共享状态。弱点：`userErrSeen` 依赖同步信号（`:236-237`）；未覆盖 TLS/重定向/chunked |
| `host_test_data_migrator.cpp`(185) | **真实有效（质量最高）** | 真实文件 + 字节级断言：全新安装、v1→v2 迁移与备份、幂等、损坏隔离 + `.bak` 恢复、导出/导入、`RollingBackup` 不滚坏文件。缺口：只读目录 / 磁盘满 / UTF-16 BOM / 迁移中途被杀 |
| `host_test_jm_crypto.cpp`(208) | **真实有效，含 1 处自证** | 向量由 openssl 独立生成；含错 ts / 错长度 / 空输入负例；1367 行图逐像素还原 + 错分块数必须失败。**但 `:89-91` 的 `Token(ts,secret) == Md5Hex(ts+secret)` 是拿实现自证**（只验证拼接方式，secret 常量写错也能过）；`:158` "空图原样返回"恒真 |
| `host_test_jm_webp.cpp`(61) | 真实有效 | 逐像素比对 + 垃圾输入负例。缺口：截断/畸形 webp、超大尺寸（解码炸弹）未测 |
| `host_test_jm_api.cpp`(211) | **混合** | `--parse-login` / `--parse-album`（`:29-159`）是**高质量离线契约测试**（含字符串型数字、缺字段回填、images 编号有洞），但**从未被任何入口调用**；默认模式打真网且只断言 `items` 非空（`:197`），不可进 CI |

### 2.3 `cpp/tools/` — Python 校验脚本

| 文件 | 判定 | 理由 |
|---|---|---|
| `c1_ui_desktop_suite.py`(1144) | **过时 + 内含 4 处假测试** | 驱动已删的 `jmcomic_ui.exe` 与 30+ 个已不存在的 flag；`:660` `:785` `:887` `:951` 是 `NetCheck(True, ...)` **恒真断言**；`:733` 期望值抄自实现 |
| `c1_ui_settings_layout.py`(430) | **过时** | 依赖 widget 类名（`SettingRow`/`TouchSlider`）与 `--path-report`/`--layout-dump`；等价性质已被越界断言覆盖 |
| `c1_ui_android_smoke.py`(441) | **过时 + 弱 + 无清理** | 坐标为已删布局而量；`:296-386` 多处 `md5 != md5`（1 像素变化即通过）；`:386` 基线截图已过期；`:422` 应用崩溃同样满足"返回键退出"；`:196-199` `Diff()` 定义后从未调用；`accelerometer_rotation=0` 从不还原 |
| `c1_ui_android_h3.py`(363) | **过时** | 8 个 flag 全部未知，`parser.process` 会让应用直接退出 |
| `host_test_soft_buttons.py`(119) | **无效（必崩）** | 读取 6 个已删除源文件 |
| `check_theme_sync.py`(66) | **无效（目标已死）** | 守护的 `cpp/assets/theme/*.qss` 已无任何 C++ 代码引用（QML 用 `qmlui/core/theme.cpp` 的令牌）；且只遍历 Python 侧文件名（单边检查，C++ 侧多出的文件永不被判 missing） |
| `_test_sorted_zip.py`(53) | **无效** | 硬编码绝对路径、无断言、无清理 |
| `check_ui_apk_16kb.py`(151) | **真实有效，需加强** | 真解析 zip local header（`:57-75`）+ `llvm-readelf` PT_LOAD（`:114-123`）。**可假通过**：① `total==0`（APK 无 `lib/*.so`）时返回 0；② 只查 `p_align`，不查 `(p_offset - p_vaddr) % 16384 == 0` |
| `c1_w7_manual_check.py`(692) | 保留（测 `c1shell`，未被删） | F6 `:499-501` 判据被后一条覆盖（重复且语义矛盾）；`:494` 只验日志行 |
| `c1_w7_regression.sh` | 保留但**假绿** | `:196-200` 五项全是 `grep -q <日志行>`；`:324` 退出码只由崩溃行数决定，**整表 MISS 也能 exit 0** |
| `account_mock_server.py`(95) | **可复用资产** | 契约与 `jm_account.cpp` 对得上（`toastr` 正则、`verification`、`/signup` `/lost` `/confirm` `/captcha`、Cookie 预取），可用 `JM_WEB_BASE` 指向。但 QML 层**没有任何地方调用** `JmAccount` 的注册/找回/验证码接口 |
| `update_mock_server.py`(49) | **可复用资产** | 路径与配置键与 `update_checker.cpp` 对得上，`JM_UPDATE_BASE` 可指向，**端到端可跑**；缺口：只回 200/404 |
| `quiet_runner.py`(572) | 支撑库，探测参数已失效 | `--shot` 不带 `--smoke` 会被忽略（`main.cpp:186-188`）→ 探测必超时 |
| `apk_repack.py`(210) | **构建工具，非测试** | 结尾 `verify()` 只查 zip 维度，比 16KB 门禁弱且重复，同样有 `aligned==0` 空通过 |
| `onnx_*.py`(4 个) / `vk_matrix*.sh`(3 个) | 辅助脚本 / **已死** | `vk_matrix*.sh` 依赖随 `main_desktop.cpp` 一起删除的 flag |

### 2.4 `tools/e2e/` — PowerShell 桌面 E2E

**判定：整体过时，且会污染用户真实配置。**

| 项 | 结论 | 证据 |
|---|---|---|
| 驱动目标 | `cpp\shell\ui\build\jmcomic_ui.exe`（`E2eCommon.ps1:7`） | 该 exe 仍在磁盘（2026-12-09 14:09，gitignored），但 `fe75526`（12-09 14:44）删除了 `cpp/shell/ui` 的 `CMakeLists.txt` 与全部页面源文件 → **不可重建**，是删除前的僵尸产物 |
| 依赖的 flag | `--reader-dir / --reader-stress / --shot-delay / --quiet / --sr-bench / --node-bench-selftest / --blank-report / --history-clear` 在当前源码中**解析代码 0 处** | 旧入口 `main_desktop.cpp` 注册了 165 个选项，随删除一并消失。`--path-report` / `--data-report` 的 1~2 处命中只是 `app_paths.cpp:202-229` 的打印函数与注释，**没有 `addOption` 调用者** |
| 今天能否跑 | **能跑**，但测的是已删除代码 | exe 在盘、Qt 运行时目录存在、testdata 齐全（`pages_standard` 实测 26 张）。若换成 `jmcomic_qml.exe`，未注册选项会让 `parser.process`（`main.cpp:125`）直接退出 → 100% FAIL（**不会静默假通过**，退出码检查是实打实的） |
| 编码 | 7 个 `.ps1` 全是 **UTF-8 with BOM**，PS 5.1 语法检查 `parseErrors=0` | 乱码本身不阻塞解析，**但重编码吞掉了换行，把代码并进了注释行**，造成两处死代码（见下） |
| 死代码 1 | `E2eCommon.ps1:44`：`if (IsWindowVisible(h) && found == IntPtr.Zero) found = h;` 整条落在 `//` 注释里 | `FindWindowForProcess` 的"可见窗口"兜底消失，只能靠标题含 `JMComic` 命中窗口 |
| 死代码 2 | `E2eCommon.ps1:491`：`$warmSec = $UiWarmupMs / 1000.0` 落在 `#` 注释里 → **永不赋值** | `:499-500` 的 `[double]$_.T -ge $warmSec` 变成 `T >= $null`（恒真）→ **所有 wallSec ≥ 8s 的长用例（A7/B13/B3…）UI 预热过滤被完全关闭**，冷启动样本被算进 uiP95/uiMax |
| `_p1b_*` | **不是重复，是唯一未损坏的副本** | `_p1b_E2eCommon.ps1:44-46 / 489-490` 分行正确；`_p1b_Run-Plan.ps1` 的 B4/B5/B6 断言**更严**（`steps=N.*stalls200=0`，现版放宽为 `steps=N`） |
| UI 性能断言 | **可静默通过** | `:570-573`：窗口找不到或采样不足时 `uiP95=-1`，`-gt Max` 恒不触发；`MinUiSamples` 又被 `$hwnd -ne Zero` 守卫 → **窗口找不到 = 所有性能门禁失效**。反倒是 stress 断言（`:578-580`）在数据缺失时主动判 FAIL |
| 配置隔离 | **完全没有** | 全仓确认 harness 从不设置 `JM_UI_CONFIG`。后果：`A11`（`Run-Plan.ps1:161`，30 次 `--font-size 10..15`）→ `AppFont::SetPointSize` 会 `Persist()` 写盘 → **跑完用户真实字体被改成 15pt**；`A10` 把无效节点 `10.255.255.1` 写进真实代理配置；`B10c`（`:215-223`）移动真实的 `sr_backend\ovep` 目录。`Get-E2eConfigSnapshot`（`:594-613`）只**记录** before/after 哈希，**不断言、不回滚** |
| 进程回收 | 有缺口 | `Stop-E2eStale`（`:102-109`）按进程名 `jmcomic_ui` 在**用例开头**杀；主循环抛异常时**不杀**（残留孤儿）；且永远杀不到 `jmcomic_qml` |
| 输出清理 | **完全没有** | 产物只增不减，堆积在 `.workbuddy\e2e\run` |
| 最弱用例 | `B12 ×20`（`Run-Plan.ps1:235`）**只断言退出码 0**，无截图/日志/性能判据 | `A11 ×30` 只验截图存在，聚合行不参与退出码 |
| `RequireLogRegex` | 只在 **stderr** 里找（`:567`） | — |
| 值得移植的能力 | 崩溃检测三件套（事件日志 1000/1001、崩溃退出码位模式、stderr fatal 正则）、UI ping p95/max/stall、RSS 峰值与斜率（`:483` 的 `wallSec>=25` 保护是好设计）、截图非空白校验（`Test-PngNonBlank`） | 与页面层无关，可移植；`--reader-* / --sr-* / --plugin-* / --vk-* / --dl-*` 用例绑定已删代码，应丢弃 |

### 2.5 `python/script/test_*.py` 与 `python/android/tools/*`

| 文件 | 判定 | 证据 |
|---|---|---|
| `test_model_store.py`(157) | **已损坏** | 第 8 节使用未定义的 `doc3` / `mp3`（`:125`、`:133`）→ 必抛 `NameError`；且崩溃前不执行 `shutil.rmtree`（`:147`）→ 临时目录泄漏。前 7 节内容本身是真实有效的（状态机、路径穿越拒绝、断点续传、多源 fallback） |
| `test_sr_model_table_a3a.py`(78) | **弱** | `:67` `rowCount() > 0` 是"不崩 + 非空" |
| `test_a3a_download_e2e.py`(133) | **弱 / 部分无效** | `:87` 用裸 `assert`（`python -O` 下会消失，失败时不清理）；④ 用手工伪造的内部状态测 badge（`tbl4._downloading[key4] = (...)`），不是真实进度路径；大量访问私有字段 |
| **三者共同问题** | 测的是 **Python/PySide6 实现**，不是当前发布的 C++/QML 产品 | — |
| `python/android/tools/*`（约 40 个，~10k 行） | **本次未逐个审计** | 只有 5 个接进 `android.yml`；属遗留 Python 产品，需先确认是否仍在发布 |

### 2.6 CI 现状

| 工作流 | 覆盖 |
|---|---|
| `.github/workflows/CI.yml` | 只构建 **Python** 桌面端，且各 job 有 `if: github.repository == 'tonquer/JMComic-qt'` 守卫（本仓库跑不到） |
| `.github/workflows/android.yml` | 跑 **Python** 侧 5 道门 + 字节码编译 + shell 语法检查 |
| **C++ / QML** | **零覆盖**：不构建、不跑 `--regress`、不跑 `host_tests`、不跑 `cpp/tools` 任何脚本 |

---

## 3. 假测试 / 无效测试清单（按严重度排序）

| 级别 | 项 | 类型 | 处理建议 |
|---|---|---|---|
| P0 | `Regression.qml:551-560` 确认框焦点断言 | **假测试**（断言恒真属性） | 重写为 `activeFocus` + 键盘 Enter 行为 |
| P0 | `Regression.qml:44` 自建确认框 | **假测试**（未测真实接线） | 增加"枚举页面真实对话框"断言 |
| P0 | `c1_ui_desktop_suite.py:660/785/887/951` `NetCheck(True,…)` | **假测试** | 随文件删除 |
| P0 | `tools/e2e/*` 驱动已删代码的僵尸 exe | **过时且会误导** | 先按 `_p1b_*` 修复，再决定退役 |
| P0 | `tools/e2e` 无配置隔离（改真实字体/节点/目录） | **污染生产数据** | 引入 `JM_UI_CONFIG` 或改用 `--regress` |
| P1 | `run_host_tests.sh` 只跑 1/5 个二进制 | **接线缺失** | 改为全部执行 + `jm_api` 离线模式 |
| P1 | `test_model_store.py` NameError | **损坏** | 修复或删除 |
| P1 | `check_theme_sync.py` 守护死资产 | **无效** | 删除 |
| P1 | `host_test_soft_buttons.py` / `_test_sorted_zip.py` | **无效** | 删除 |
| P1 | `c1_w7_regression.sh:324` 退出码忽略 MISS | **假绿** | MISS 计入退出码 |
| P1 | `E2eCommon.ps1:44 / :491` 注释吞代码 | **死代码** | 以 `_p1b_*` 为基线恢复 |
| P1 | `E2eCommon.ps1:570-573` UI 性能断言数据缺失即通过 | **假通过** | 反向移植 stress 断言的"缺失即 FAIL" |
| P2 | `check_ui_apk_16kb.py` `total==0` 返回 0 | **可假通过** | 补判 FAIL + offset/vaddr 同余 |
| P2 | `host_test_jm_crypto.cpp:89-91` 自证断言 | 弱 | 换成 openssl 独立向量 |
| P2 | `Regression.qml:504` `state ∈ {0,1,2}` | 弱 | 收紧为"离开 Paused 且 active 标志正确" |
| P2 | `test_a3a_download_e2e.py:87` 裸 assert | 弱 / 不稳定 | 改用 `Check()` |
| P2 | `c1_ui_android_smoke.py:296-386` `md5 != md5` | 弱 | 随文件删除 |

---

## 4. 读码确证的真实缺陷（未运行复现）

| # | 缺陷 | 位置 | 后果 |
|---|---|---|---|
| D1 | `SearchVm::generation_` 声明并自增，却**从不用于丢弃迟到响应** | `vm_search.h:68`（声明）、`vm_search.cpp:81`（自增）、`vm_search.cpp:30-53`（`SearchReady` 只判 `page`，不判 generation） | 连点搜索时，先发请求的响应会覆盖后发请求的结果；`loading_` 也会被旧响应清掉 |
| D2 | `removeHistory` 用 `Clear()` + 逐条 `Add()` 重建，而 `Add` 是"插到队首" | `vm_search.cpp:104-112` + `search_history.cpp:76-84` | **删除任意一条历史会把 MRU 顺序整体反转**（例如 `[a,x,b]` 删除 `x` 后变成 `[b,a]`） |
| D3 | `AppVm::logout()` 只清 `SessionStore`，**没有任何 API 侧清理入口** | `vm_app.cpp:117-124`；全仓 grep `ClearSession`/`Logout`/`DropSession` 零命中；`JmApi::avs_` 仅在 401 时清（`jm_api.cpp:884/947/1024/1136/1180/1295`） | 退出登录后进程内请求仍带 `Cookie: AVS=`，`JmApi::LoggedIn()` 仍为 true |
| D4 | `Theme::setMode` / `setAccentName` 不校验入参（只有 `Init` 校验） | `theme.cpp:97-114`（setter）vs `theme.cpp:49-53`（Init） | 非法强调色永久写入 `ui.ini`，`themeName()` 变成 `dark_bogus` 之类的非法值，且下次启动 `Init` 也不校验 accent |
| D5 | `setCacheDir` 不校验可写性，`setDownloadDir` 校验 | `vm_settings.cpp:75-83` vs `vm_settings.cpp:92-103` | 不可写的缓存目录"设置成功"，页缓存与超分后续才失败 |
| D6 | `boundsViolations` 跳过 `QQuickListView/QQuickGridView` 整棵子树，而卡片正是 `GridView` 委托 | `regression.cpp:245-247` + `ComicGrid.qml:26-44` | 卡片类溢出永不被门禁检查（`c93f652` 修的是页面级容器，不是这一类） |
| D7 | 门禁不使用 `--size`，只在默认 1280×800 跑 | `Regression.qml` 全文无 `--size`；`AppShell.qml:16` `compact: width < 900` | 窄屏/移动布局（Android 的主要形态）零门禁 |
| D8 | `AppPaths::DataDir()` 不受 `JM_UI_CONFIG` 约束 | `app_paths.cpp:129-153` vs `ConfigDir()` 的 `EnvOverride()`（`:38-41,60-63`） | `--regress` 启动时会在真实数据目录 `mkpath` 下载根、读真实 `history.json` 与真实下载队列；`configIsIsolated()` 给出"已隔离"的假安全感 |
| D9 | `AppShell.componentFor()` 对未知 id 回落 home，但 `pageId` 仍写入请求值 | `AppShell.qml:58-60,104,119` | 非法 `--page` 得到"home 内容 + 假 pageId"，`Nav.currentPage` 变成不存在的 id |
| D10 | 下载：`Resume`/`Retry` 对活动任务无 `activeKey_` 保护 | `download_manager.cpp:721-740`（内核审计） | 对正在 Fetching/Running 的任务调用会把状态改成 `Queued`，而 `Pump()` 因 `activeKey_` 非空不重启 → 状态与实际脱节 |
| D11 | 下载：`QueuePages()` 不清 `queue_`/`running_` | `download_manager.cpp:449` | Fetching → Pause → Resume 会产生两条 `/chapter`，`ChapterReady` 守卫只比对 `activeKey_`/`chapterId_`，两次都通过 → 同页重复下载、`settled_>=total` 提前 `FinishTask` |
| D12 | 下载 meta 非原子写且 `f.write` 返回值不检查 | `download_manager.cpp:255-279` | 写坏/半截 meta → `LoadPersisted` 里 `chapterId` 为空 → `continue` → **任务从列表静默消失** |
| D13 | 页图 `img.save` 非原子，且"存在且 >1024B"即视为已完成 | `download_manager.cpp:633` + `:110/:461` | 强杀留下的半截图被永久当作已完成页 |
| D14 | 更新包：sha256 **仅在服务端下发时**比较（默认空 → 不校验）；`status==0` 直接放行；无大小上限 | `update_checker.cpp:583,600-607` | 截断包被当作完整安装包落盘 |
| D15 | `sr_plugin`：清单 `file` 与 `Uninstall` 的 `fileOrName` 未净化；`alsoBundled` 会删安装目录里的同名文件 | `sr_plugin.cpp:388-390,546-561`；`sr_engine.cpp:274-297` | 路径穿越写/删；卸载范围超出受管目录 |
| D16 | `nas_store.ParsePropfind` 只校验 path 前缀，**不校验 host** | `nas_store.cpp:527-543` | 跨主机 href 会带着 `Authorization: Basic` 被请求 → **凭据外泄**（本次审查发现的最严重缺陷） |
| D17 | `UiPrefs::GetBool` 对非法值返回 `false` 而非默认值 | `ui_prefs.cpp:27-31` | 手工改坏 ini 后开关静默变成关闭 |
| D18 | `HistoryStore::load()` 把损坏 JSON 当空数组 | `historystore.cpp:39-50` | 损坏即静默清空，且下一次 `add()` 会覆盖原文件 → 历史数据不可恢复丢失 |
| D19 | `update_checker` 的 `GetText` attempt lambda 捕获自身 `shared_ptr` | `update_checker.cpp:228` | 引用环，每次调用永久泄漏 |
| D20 | `sr_plugin` 后端落位的 `rename`/`copy` 返回值全部未检查 | `sr_plugin.cpp:1444-1457` | 失败仍报 `installed` |

---

## 5. 风险—边界—测试映射表

| # | 风险 | 边界类别 | 现有覆盖 | 建议测试 |
|---|---|---|---|---|
| R1 | D1 迟到响应覆盖 | 并发/顺序 | 无 | T-SEARCH-STALE |
| R2 | D2 历史顺序反转 | 数据/状态 | 无 | T-HIST-ORDER |
| R3 | D3 退出登录不清凭证 | 权限 | 无（登录整体 SKIP） | T-LOGOUT-CRED |
| R4 | D4 非法主题值落盘 | 配置/输入 | 只测 3 个合法值 | T-THEME-INVALID |
| R5 | D5 缓存目录不校验可写 | 配置/资源 | 只测可写目录往返 | T-DIR-UNWRITABLE |
| R6 | D6 卡片溢出盲区 | 数据/布局 | 页面级容器已覆盖 | T-BOUNDS-DATA |
| R7 | D7 窄屏零门禁 | 资源/布局 | 无 | T-VIEWPORT-MATRIX |
| R8 | 确认框焦点断言恒真 | 状态/交互 | 形式上通过 | T-CONFIRM-FOCUS |
| R9 | 确认框非真实接线 | 状态/交互 | 仅组件级 | T-CONFIRM-WIRING |
| R10 | D9 非法 pageId | 输入/状态 | 无（旧套件有，已丢） | T-NAV-INVALID |
| R11 | D10 下载非法转移 | 状态机 | 只测正路 | T-DL-ILLEGAL |
| R12 | D11 重复 `/chapter` | 状态机/并发 | 无 | T-DL-REQUEUE |
| R13 | D12 meta 损坏任务消失 | 数据/持久化 | 无 | T-DL-META-CORRUPT |
| R14 | D13 半截页图被当完成 | 数据/持久化 | 无 | T-DL-PARTIAL-PAGE |
| R15 | D14 更新包不校验/截断 | 依赖/数据 | 无（SKIP） | T-UPD-SHA / T-UPD-TRUNC |
| R16 | D15 sr_plugin 路径穿越 | 权限/输入 | 无 | T-SRPLUGIN-PATH |
| R17 | D16 nas_store 凭据外泄 | 权限/依赖 | 无 | T-NAS-HREF-HOST |
| R18 | D8 数据目录未隔离 | 配置/隔离 | `configIsIsolated()` 只校验 ConfigDir | T-ISOLATION-DATA |
| R19 | D17/D18 非法配置与损坏历史 | 输入/配置 | 无 | T-PREFS-MALFORMED |
| R20 | `ParseItemListPayload` / `ParseCommentListPayload` / `ParseFavoriteFoldersPayload` 明确标注"回归/单测"却**零测试** | 依赖/输入 | 只覆盖 login/album/chapter | T-PARSE-ADVERSARIAL |

**测试分层原则**：
- **单元（纯逻辑）**：`SearchHistory` / `HistoryStore` / `UiPrefs` / `JmApi` 静态解析器 —— 不 mock 任何东西，用真实文件与真实 JSON。
- **集成（进程内离线）**：ViewModel 状态机 —— 用**真实契约的假响应**驱动（由真实解析器从 fixture JSON 产出），**不 mock 被测的 ViewModel 逻辑**。
- **端到端（离线）**：`Reader.openLocal(<真实图片目录>)` + 页面越界 + 多视口。
- **契约**：`update_mock_server.py` / `account_mock_server.py`（已验证与当前 C++ 客户端契约一致）。
- **故障注入**：超时 / 401 / 截断 / sha 不符 / 磁盘不可写。

---

## 6. 新增测试设计

### 6.1 文件结构

```
cpp/shell/host_tests/
  host_test_qml_core.cpp        # 新增：纯逻辑（SearchHistory / HistoryStore / UiPrefs）
  CMakeLists.txt                # 改：加目标
  run_host_tests.sh             # 改：跑全部二进制，jm_api 用离线模式
cpp/shell/qmlui/
  testdata/*.json               # 新增：契约 fixture（解密后的明文 data 段）
  core/regression.{h,cpp}       # 改：加测试支撑 Q_INVOKABLE（不改产品逻辑）
  qml/Regression.qml            # 改：新增第 9~14 节
tools/
  regress_matrix.ps1            # 新增：多视口跑 --regress
```

### 6.2 依赖与运行命令

依赖：Qt 6.12（Core/Gui/Network/Quick），MinGW + Ninja（`C:/Qt/Tools/...`）。**无新增第三方依赖**。
fixture 用仓库内已有图片：`docs/testdata/http/*.png`、`tools/e2e/testdata/pages_standard`。

```bash
# 1) 纯逻辑单测（新增 + 既有 5 个）
bash cpp/shell/host_tests/run_host_tests.sh

# 2) 离线门禁（单视口）
cpp/shell/qmlui/build/jmcomic_qml.exe --regress

# 3) 多视口矩阵
powershell -ExecutionPolicy Bypass -File tools/regress_matrix.ps1
```

预期结果：三条命令均以退出码 0 结束；任何一条非 0 都表示真实回归。
（**以上命令均未执行**。）

### 6.3 第一批脚本（完整代码，不改产品代码）

#### 6.3.1 `cpp/shell/host_tests/host_test_qml_core.cpp`（新增）

```cpp
// 纯逻辑宿主测试：SearchHistory / HistoryStore / UiPrefs。
// 全部用 JM_UI_CONFIG 隔离到 exe 旁的临时目录，不触网、不写用户真实配置。
// 跑法：build-win\host_test_qml_core.exe      退出码 0 = 全 PASS
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QTemporaryDir>

#include <cstdio>

#include "../qmlui/core/historystore.h"
#include "../ui/app_paths.h"
#include "../ui/search_history.h"
#include "../ui/ui_prefs.h"

static int g_fail = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
            ++g_fail;                                                            \
        }                                                                        \
    } while (0)

static void WriteText(const QString &path, const QString &text)
{
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(text.toUtf8());
}

static QString ReadAll(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir tmp(QDir(QCoreApplication::applicationDirPath())
                          .filePath(QStringLiteral("tmp-core-XXXXXX")));
    if (!tmp.isValid()) { std::fprintf(stderr, "FAIL cannot create temp dir\n"); return 2; }
    qputenv("JM_UI_CONFIG", QDir(tmp.path()).filePath(QStringLiteral("cfg")).toUtf8());
    qunsetenv("JM_SESSION_FILE");
    qunsetenv("JM_CACHE_DIR");
    QDir().mkpath(AppPaths::ConfigDir());
    const QString ini = AppPaths::ConfigFile(QStringLiteral("ui.ini"));
    CHECK(!ini.isEmpty());

    // ---------------- SearchHistory：MRU / 去重 / 容量 / 落盘 ----------------
    std::printf("== SearchHistory ==\n");
    SearchHistory::Clear();
    CHECK(SearchHistory::Items().isEmpty());

    CHECK(SearchHistory::Add(QStringLiteral("  ")) == false);        // 纯空白必须被忽略
    CHECK(SearchHistory::Add(QString()) == false);
    CHECK(SearchHistory::Items().isEmpty());

    SearchHistory::Add(QStringLiteral("  a  "));                     // trim
    SearchHistory::Add(QStringLiteral("b"));
    SearchHistory::Add(QStringLiteral("c"));
    CHECK(SearchHistory::Items() == QStringList({"a", "b", "c"}));   // 最新在前

    SearchHistory::Add(QStringLiteral("A"));                         // 忽略大小写去重 + 置顶
    CHECK(SearchHistory::Items() == QStringList({"A", "b", "c"}));   // 旧位置的 a 必须消失
    CHECK(SearchHistory::Items().size() == 3);

    CHECK(SearchHistory::Add(QStringLiteral("A")) == false);         // 已在队首：不重复写盘
    for (int i = 0; i < 20; ++i)
        SearchHistory::Add(QStringLiteral("k%1").arg(i));
    CHECK(SearchHistory::Items().size() == SearchHistory::MaxItems());   // 容量封顶
    CHECK(SearchHistory::Items().first() == QStringLiteral("k19"));      // 最新在队首
    CHECK(!SearchHistory::Items().contains(QStringLiteral("A")));       // 最旧的被挤掉

    // 落盘后重新读回（模拟重启）：顺序必须一致
    CHECK(SearchHistory::Items() == QStringList({"k19","k18","k17","k16","k15",
                                                 "k14","k13","k12","k11","k10"}));

    // 手工编辑过的脏数据：空项、重复项、超长列表都要被净化
    {
        QSettings s(ini, QSettings::IniFormat);
        s.setValue(QStringLiteral("search/recent"),
                   QStringList({"", "  ", "x", "X", "y"}));
        s.sync();
        CHECK(SearchHistory::Items() == QStringList({"x", "y"}));
    }
    SearchHistory::Clear();
    CHECK(SearchHistory::Items().isEmpty());
    CHECK(!ReadAll(ini).contains(QStringLiteral("recent=")));        // 清空必须真的落盘

    // ---------------- HistoryStore：去重 / 置顶 / 容量 / 损坏 ----------------
    std::printf("== HistoryStore ==\n");
    HistoryStore::I().clear();
    CHECK(HistoryStore::I().items().isEmpty());

    ReadRecord r;
    r.chapterId = QStringLiteral("c1"); r.albumId = QStringLiteral("a1");
    r.chapterName = QStringLiteral("第一章"); r.at = 100;
    HistoryStore::I().add(r);
    r.chapterId = QStringLiteral("c2"); r.at = 200;
    HistoryStore::I().add(r);
    CHECK(HistoryStore::I().items().size() == 2);
    CHECK(HistoryStore::I().items().first().chapterId == QStringLiteral("c2"));

    r.chapterId = QStringLiteral("c1"); r.at = 300;                  // 同章节重读：只留最新一条并置顶
    HistoryStore::I().add(r);
    CHECK(HistoryStore::I().items().size() == 2);
    CHECK(HistoryStore::I().items().first().chapterId == QStringLiteral("c1"));
    CHECK(HistoryStore::I().items().first().at == 300);

    r.chapterId.clear();                                             // 空章节 id 必须被拒
    HistoryStore::I().add(r);
    CHECK(HistoryStore::I().items().size() == 2);

    for (int i = 0; i < 260; ++i) {                                  // 容量 200
        ReadRecord x; x.chapterId = QStringLiteral("bulk%1").arg(i); x.at = i;
        HistoryStore::I().add(x);
    }
    CHECK(HistoryStore::I().items().size() == 200);
    CHECK(HistoryStore::I().items().first().chapterId == QStringLiteral("bulk259"));

    // 损坏的 history.json：当前实现会静默清空 —— 这里钉住现状（见自检表 F-3）
    const QString hist = QDir(AppPaths::DataDir()).filePath(QStringLiteral("history.json"));
    WriteText(hist, QStringLiteral("{ this is not json"));
    HistoryStore::I().load();
    CHECK(HistoryStore::I().items().isEmpty());

    // ---------------- UiPrefs：非法值回退 ----------------
    std::printf("== UiPrefs ==\n");
    {
        QSettings s(ini, QSettings::IniFormat);
        s.setValue(QStringLiteral("ui/autoStart"), QStringLiteral("not-a-bool"));
        s.setValue(QStringLiteral("ui/netTimeout"), QStringLiteral("abc"));
        s.sync();
    }
    CHECK(UiPrefs::GetInt(QStringLiteral("netTimeout"), 7) == 7);      // 非法 int 必须回退默认值
    // 非法 bool：当前实现返回 false 而非默认值 true —— 钉住现状（见自检表 F-4）
    CHECK(UiPrefs::GetBool(QStringLiteral("autoStart"), true) == false);
    CHECK(UiPrefs::GetBool(QStringLiteral("missingKey"), true) == true);   // 缺键才回退默认值

    std::printf(g_fail == 0 ? "\nhost_test_qml_core: ALL PASS\n"
                            : "\nhost_test_qml_core: %d FAILURE(S)\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
```

#### 6.3.2 `host_tests/CMakeLists.txt` 追加

```cmake
add_executable(host_test_qml_core
    host_test_qml_core.cpp
    ../qmlui/core/historystore.cpp
    ../qmlui/core/historystore.h
    ../ui/search_history.cpp
    ../ui/search_history.h
    ../ui/ui_prefs.cpp
    ../ui/ui_prefs.h
    ../ui/app_paths.cpp
    ../ui/app_paths.h
    ../ui/data_migrator.cpp
    ../ui/data_migrator.h
)
target_include_directories(host_test_qml_core PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../ui)
target_link_libraries(host_test_qml_core PRIVATE Qt6::Core)
```

#### 6.3.3 `run_host_tests.sh` 收尾段替换

```bash
run_one() { echo "== $1 =="; "$BUILD_DIR/$1" || FAILED=1; }
FAILED=0
run_one host_test_net_client
run_one host_test_jm_crypto
run_one host_test_jm_webp
run_one host_test_data_migrator
run_one host_test_qml_core
"$BUILD_DIR/host_test_jm_api" --parse-login || FAILED=1
"$BUILD_DIR/host_test_jm_api" --parse-album || FAILED=1
exit $FAILED
```

#### 6.3.4 `tools/regress_matrix.ps1`（新增）

```powershell
# 多视口离线门禁：--regress 在每个尺寸下都必须 exit 0。
# 覆盖 AppShell.qml:16 的 compact(width < 900) 分支——当前门禁只在 1280x800 跑过。
param([string]$Exe = "cpp\shell\qmlui\build\jmcomic_qml.exe")
$ErrorActionPreference = "Stop"
if (-not (Test-Path $Exe)) { throw "missing exe: $Exe" }

$sizes = @("360x640","400x800","899x700","900x700","1280x800","1920x1080")
$bad = @()
foreach ($s in $sizes) {
    Write-Host "== --regress --size $s =="
    $p = Start-Process -FilePath $Exe -ArgumentList @("--regress","--size",$s) `
                       -NoNewWindow -PassThru -Wait
    if ($p.ExitCode -ne 0) { $bad += "$s (exit=$($p.ExitCode))" }
}
if ($bad.Count -gt 0) {
    Write-Host "FAIL: $($bad -join ', ')" -ForegroundColor Red
    exit 1
}
Write-Host "OK: 6 个视口全部 exit 0" -ForegroundColor Green
exit 0
```

### 6.4 第二批设计（**待批准**，需改测试支撑代码）

在 `regression.{h,cpp}` 增加测试支撑 `Q_INVOKABLE`（**不改产品逻辑**）：

| 支撑接口 | 用途 | 对应风险 |
|---|---|---|
| `fakeSession(avs, uid, name)` / `apiAvs()` / `apiLoggedIn()` | 注入假会话并读取 API 侧凭证 | R3 |
| `emitSearchReady(json, page)` 等一组 | 用**真实解析器**（`JmApi::ParseItemListPayload` / `ParseCommentListPayload` / `ParseFavoriteFoldersPayload` / `ParseAlbumPayload` / `ParseChapterPayload`）从 fixture 明文产出契约数据后发信号 | R1 R20 |
| `listDialogs(item)` | 遍历页面项树，枚举真实 `ConfirmDialog` 实例及其 `danger` / 焦点 | R8 R9 |
| `probeInvalidPage(id)` | 断言未知 pageId 的实际行为 | R10 |
| `dataDirIsIsolated()` | 断言数据目录也落在隔离根 | R18 |

`Regression.qml` 新增第 9~14 节：
- **9. 搜索**：迟到响应（T-SEARCH-STALE）、`removeHistory` 顺序（T-HIST-ORDER）、历史容量与去重、空关键词。
- **10. 会话**：退出登录后 `apiAvs()` 必须为空、session.ini 的 `session/avs` 必须消失（T-LOGOUT-CRED）。
- **11. 配置边界**：非法主题值（T-THEME-INVALID）、字号下限 0.85、不可写缓存/下载目录（T-DIR-UNWRITABLE）。
- **12. 确认框**：枚举页面真实对话框 + `activeFocus` + Enter 触发取消（T-CONFIRM-FOCUS / T-CONFIRM-WIRING）。
- **13. 布局（有数据）**：`Reader.openLocal(<真实图片目录>)` 铺页后重跑越界检查；注入 fixture 列表后检查列表页（T-BOUNDS-DATA）。
- **14. 下载状态机**：对活动任务 `Resume`、重复入队、暂停已暂停、移除运行中任务（T-DL-ILLEGAL / T-DL-REQUEUE）。

**第三批（需独立宿主目标或 mock server）**：更新包 sha/截断（R15）、`sr_plugin` 路径穿越（R16）、`nas_store` 跨主机 href（R17）。

---

## 7. 每个脚本的覆盖边界 / 运行条件 / 预期 / 清理

| 脚本 | 覆盖边界 | 真实运行条件 | 预期结果 | 清理 |
|---|---|---|---|---|
| `host_test_qml_core` | **输入**：空、纯空白、大小写重复、前后空格、超容量；**数据**：脏 ini（空项、重复项）、非 JSON 历史文件；**持久化**：重启读回、清空落盘；**配置**：非法 int/bool、缺键 | 只需 Qt6Core；`JM_UI_CONFIG` 指向 exe 旁临时目录；不触网 | 全 PASS，退出 0 | `QTemporaryDir` 自动删除；不触碰真实 `ui.ini` / `history.json` |
| `run_host_tests.sh`（改后） | 既有 5 个二进制 + 新增 1 个；`jm_api` 只跑离线解析 | 需要宿主 Qt6 + Ninja/MinGW | 全 PASS，退出 0 | 无共享状态 |
| `regress_matrix.ps1` | **布局**：360×640 / 400×800 / 899×700（compact）/ 900×700（临界）/ 1280×800 / 1920×1080；覆盖 `AppShell.qml:16` 的 `compact` 分支 | 需要已构建的 `jmcomic_qml.exe`；`--regress` 自带配置隔离与网络阻断 | 6 个尺寸全部 exit 0 | 门禁自清理；`Start-Process -Wait` 保证不残留进程 |

---

## 8. 自检表

| 断言 | 能捕获什么缺陷 | 误报 / 漏报 | 稳定性 |
|---|---|---|---|
| `Add("A")` 后 `Items()=={"A","b","c"}` | 大小写去重失效、MRU 不置顶、旧位置残留 | 无 | 确定性（纯文件） |
| 容量 10 与"最旧被挤掉" | 容量失效、挤掉最新项 | 无 | 确定性 |
| 脏 ini 净化 | 空项/重复项未过滤导致 UI 出现空白历史条 | 无 | 确定性 |
| `GetInt("abc")==7` | 非法 int 未回退默认值 | 无 | 确定性 |
| `GetBool("not-a-bool")==false` | **钉住当前行为**（D17）。若判定为缺陷，改为期望 `true` 即可让测试失败 | 无 | 确定性 |
| 损坏 `history.json` → `items().isEmpty()` | **钉住当前行为**（D18）。若判定为缺陷，改为"必须保留原文件并报损坏" | 无 | 确定性 |
| `--regress --size 360x640` exit 0 | 窄屏/移动布局溢出、`compact` 分支崩溃 | **可能漏报**：越界检查跳过 GridView/ListView 子树，卡片仍不查（D6） | 依赖页面在 160ms 内完成布局；慢机器可能漏检（不会误报） |

**未验证**：`host_test_qml_core.cpp` **未编译、未运行**；`regress_matrix.ps1` **未运行**。两者都需要一次真实构建才能确认。

---

## 9. 未覆盖项及原因

| # | 未覆盖项 | 原因 |
|---|---|---|
| 1 | 卡片（有数据）溢出（D6/R6） | 需给 `ComicListModel` 增加可从 QML 调用的注入入口（动产品代码），或由 `Regression` 用真实解析器 + fixture 触发 `JmApi` 信号（动测试支撑代码）——需拍板 |
| 2 | 登录 / 权限 / 401 / 会话失效（R3） | 需注入假会话与假响应，属第二批 |
| 3 | 下载状态机非法转移、meta 损坏、半截页图（R11–R14） | `DownloadManager` 构造依赖 `JmApi`，独立宿主目标需链一整套内核；建议放进第二批的 `--regress` 扩展 |
| 4 | 更新包 sha/截断、sr_plugin 路径穿越、nas_store 跨主机 href（R15–R17） | 高危但需独立宿主目标或 mock server；`update_mock_server.py` 可直接复用 |
| 5 | `python/android/tools/*`（约 40 个） | 属遗留 Python 产品，需先确认 Python 版是否仍在发布 |
| 6 | 性能红线（冷启动 ≤3s、UI ping p95、峰值 RSS、空闲 CPU） | 旧 E2E 的能力随 widget 层一起失效，新层无任何性能门禁；`tools/e2e` 中的崩溃检测/ping/RSS 能力可移植 |
| 7 | QUIC / HTTP3 / ECH / DoH / 节点测速 | 依赖外网与真机；当前只有已死的 `c1_ui_android_h3.py` 与 `vk_matrix*.sh` |
| 8 | 16KB 页对齐门禁未进回归 | 只在 `build_android.ps1` 打包链上，不在 `--regress` 里 |
| 9 | 账号网页端点（注册/找回/验证码） | QML 层根本没有接线（`appcontext.cpp:32` 只构造 `JmAccount`，无任何调用） |

---

## 10. 现有测试处理结果

| 对象 | 处理 | 依据 / 替代覆盖 |
|---|---|---|
| `Regression.qml` 页面实例化 / 导航 / 设置往返 / SKIP 声明 / 恢复设置 | **保留** | 真实有效 |
| `Regression.qml` 确认框焦点断言 | **重写** | 改 `activeFocus` + Enter 行为 + 枚举页面真实对话框 |
| `Regression.qml` 下载"继续"断言 | **加强** | 收紧状态集合，补非法/重复转移 |
| `Regression.qml` 越界断言 | **加强** | 补有数据场景与多视口；GridView 盲区需单独方案 |
| `host_test_net_client` / `data_migrator` / `jm_webp` | **保留** | 真实有效 |
| `host_test_jm_crypto` | **保留 + 改 1 处** | `:89-91` 自证断言换成独立向量 |
| `host_test_jm_api` | **保留离线模式 + 接线** | `--parse-login` / `--parse-album` 纳入 runner；默认真网模式标记为"仅手动" |
| `run_host_tests.sh` | **重写** | 跑全部二进制 |
| `c1_ui_desktop_suite.py` | **删除** | 目标代码已删；内含 4 处恒真断言 |
| `c1_ui_settings_layout.py` | **删除** | 等价性质已由越界断言覆盖 |
| `c1_ui_android_smoke.py` | **删除或重写** | 坐标针对已删布局；多处 md5 弱断言；无清理 |
| `c1_ui_android_h3.py` | **删除** | 8 个 flag 全部失效 |
| `host_test_soft_buttons.py` / `_test_sorted_zip.py` | **删除** | 目标文件不存在 / 一次性实验脚本 |
| `check_theme_sync.py` | **删除** | 守护的 C++ 侧 qss 副本已无人引用；且单边检查 |
| `check_ui_apk_16kb.py` | **保留 + 加强** | 补 `total==0` 判 FAIL、offset/vaddr 同余 |
| `c1_w7_manual_check.py` | **保留 + 修 F6** | 目标 `c1shell` 仍在；F6 判据被后一条覆盖 |
| `c1_w7_regression.sh` | **保留 + 修退出码** | MISS 不计退出码 → 假绿 |
| `account_mock_server.py` / `update_mock_server.py` | **保留并复用** | 契约仍正确，作为第三批的 stub |
| `quiet_runner.py` | **改探测参数或随套件退役** | `--shot` 不带 `--smoke` 会被忽略 |
| `apk_repack.py` | 保持为构建工具 | 非测试；`verify()` 与 16KB 门禁重复且更弱 |
| `tools/e2e/E2eCommon.ps1` + `Run-Plan.ps1` | **先修复，再决定退役** | ① exe 指向 `jmcomic_qml.exe`；② 以 `_p1b_*` 为基线恢复 `:44` / `:491` 两处死代码；③ 引入 `JM_UI_CONFIG` 隔离（或改用 `--regress`）；④ UI/RSS 断言补"数据缺失即 FAIL" |
| `tools/e2e/_p1b_E2eCommon.ps1` + `_p1b_Run-Plan.ps1` | **保留为修复基线** | 唯一未被乱码破坏的副本，且 B4/B5/B6 断言更严 |
| `python/script/test_model_store.py` | **修复或删除** | NameError 必崩 |
| `python/script/test_sr_model_table_a3a.py` / `test_a3a_download_e2e.py` | **保留但标注为遗留 Python 产品** | 需先确认 Python 版是否仍在发布 |

**新增测试如何避免重复**：第一批只覆盖现有门禁**完全没有**的纯逻辑层（SearchHistory / HistoryStore / UiPrefs）与**完全没有**的视口维度；不重复页面实例化、导航栈、主题合法值、设置落盘、下载正路。

---

## 11. 假设与待确认项

| # | 项 | 现状 | 影响 |
|---|---|---|---|
| 1 | Python 版是否仍在发布 | 未确认（`CI.yml` 有上游仓库守卫；`cpp/` 是活跃产品） | 决定 `python/script/test_*` 与 `python/android/tools/*` 的去留 |
| 2 | `tools/e2e` 是否还有人在用 | 未确认（`run-opencode.ps1` 依赖它；`.workbuddy/e2e/run` 有历史产物） | 决定修复还是退役 |
| 3 | 是否允许修改测试支撑代码（`regression.{h,cpp}` + `Regression.qml` + `testdata/`） | 待批准 | 决定第二批（缺陷密度最高的一批）能否落地 |
| 4 | 是否开始写第一批文件 | 待批准 | — |
| 5 | 删除清单是否执行 | 待批准 | 7 个 `cpp/tools` 脚本 + `tools/e2e` 相关 |
| 6 | D17 / D18 是否判定为缺陷 | 本文档按"钉住现状"处理 | 若判定为缺陷，改期望值即可让测试失败 |

---

## 12. 附录：关键证据索引

| 主题 | 位置 |
|---|---|
| 门禁 CLI 选项（仅 5 个） | `cpp/shell/qmlui/main.cpp:86-103,125` |
| `--size` 在 `--smoke` 分支之前生效 | `main.cpp:179-185` |
| `--shot` 只在 `--smoke` 下读取 | `main.cpp:186-188` |
| 回归配置隔离（只覆盖 ConfigDir） | `main.cpp:129-130`、`core/regression.cpp:32-38,54-64,114-119` |
| 网络阻断 | `core/regression.cpp:90-101` |
| 越界检查与跳过规则 | `core/regression.cpp:232-301`（跳过 ListView/GridView：`:245-247`） |
| 确认框静态 `focus: true` 与 `onOpened` | `qml/components/ConfirmDialog.qml:70-82` |
| 页面真实确认框（13 处） | `PageAbout:250`、`PageAccount:141`、`PageBatchSr:399`、`PageDownloads:185`、`PageLibrary:467/477`、`PageNas:319/328`、`PageSearch:176`、`PageSettings:238/246/255`、`PageSr:499` |
| 卡片在 GridView 委托内 | `qml/components/ComicGrid.qml:26-44` |
| compact 断点 | `qml/AppShell.qml:16` |
| 未知 pageId 回落但保留请求值 | `qml/AppShell.qml:58-60,104,119` |
| 搜索迟到响应未按 generation 丢弃 | `core/vm_search.h:68`、`core/vm_search.cpp:30-53,81` |
| `removeHistory` 顺序反转 | `core/vm_search.cpp:104-112` + `ui/search_history.cpp:76-84` |
| 退出登录不清 API 凭证 | `core/vm_app.cpp:117-124`（全仓无 API 侧清理入口） |
| 主题 setter 不校验 | `core/theme.cpp:97-114`（对比 `Init` `:49-53`） |
| 缓存目录不校验可写 | `core/vm_settings.cpp:75-83`（对比下载目录 `:92-103`） |
| 数据目录不受 `JM_UI_CONFIG` 约束 | `ui/app_paths.cpp:129-153`（对比 `ConfigDir()` `:38-41,60-63`） |
| `UiPrefs::GetBool` 非法值返回 false | `ui/ui_prefs.cpp:27-31` |
| `HistoryStore` 损坏即清空 | `qmlui/core/historystore.cpp:39-50` |
| `host_tests` 只跑一个二进制 | `cpp/shell/host_tests/run_host_tests.sh:41-45` |
| `jm_api` 离线解析断言未被调用 | `cpp/shell/host_tests/host_test_jm_api.cpp:29-159,167-170` |
| 自证断言 | `cpp/shell/host_tests/host_test_jm_crypto.cpp:89-91` |
| `test_model_store.py` NameError | `python/script/test_model_store.py:125,133` |
| `tools/e2e` 目标 exe | `tools/e2e/E2eCommon.ps1:7` |
| `tools/e2e` 死代码 | `tools/e2e/E2eCommon.ps1:44`、`:491`（干净版：`_p1b_E2eCommon.ps1:44-46`、`:489-490`） |
| `tools/e2e` 性能断言静默通过 | `tools/e2e/E2eCommon.ps1:570-573`（对照 stress `:578-580`） |
| `tools/e2e` 无配置隔离 | 全仓无 `JM_UI_CONFIG`；`Run-Plan.ps1:161`（A11 字体）、`:215-223`（B10c 移目录） |
| 16KB 门禁可假通过 | `cpp/tools/check_ui_apk_16kb.py:129-146` |
| CI 不覆盖 C++/QML | `.github/workflows/CI.yml`、`android.yml` |
