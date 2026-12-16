# JMComic-qt 测试架构审查报告（2026-12-15）

- 审查分支：`feat/qml-ui-rewrite`
- 审查基线：`40d1adc`
- 审查方式：只读代码审查 + 本机可执行的离线测试/静态门禁/隔离脚本复核
- 被测活跃实现：`cpp/shell`（C++/Qt6 内核）+ `cpp/shell/qmlui`（QML 页面与 viewmodel）
- `python/src` 为旧版 PySide6 实现，仍可打包，本文单列评估
- 本次审查未修改任何被跟踪的源码或测试文件

---

## 1. 审查范围与测试资产盘点

| 资产组 | 规模 | 现有运行入口 | 问题摘要 |
|---|---|---|---|
| C++ 宿主测试 `cpp/shell/host_tests/*.cpp` | 19 个二进制，约 10.5k 行 | `cpp/shell/host_tests/run_host_tests.sh`、`tools/run-sr-vulkan-test.ps1`、`tests/api_parity/run_api_parity.py` | runner 存在字面 `\n` 缺陷，多项二进制不执行；多个目标没有统一 runner |
| QML 离线回归 `--regress` | `Regression.qml` 1664 行 + 17 个 `Test*.qml` 约 3.7k 行 + `regression.cpp` 726 行 | `tools/regress_matrix.ps1`、人工 | 默认 `--regress` 只调 15/17 个套件，漏掉 `reader-sr` 与 `api-parity-ui` |
| `tests/desktop/` | 18 个脚本约 3.3k 行 | `tests/desktop/run_all.ps1` | `run_all` 只调 6/17 个脚本；security scan 当前失败导致整条入口必红 |
| `tests/android/` + `tests/api_parity/` | 8 + 1 个脚本约 3.4k 行 | `tests/android/run_all.py`（只调 4 个）、`run_api_parity.py` | 无 CI（本阶段既定）；多项脚本无调用方；api_parity 有静态项失效与缺 QML 假绿 |
| Python/Android 宿主测试 | CI 5 道门约 2.7k 行 + 另 26 个 `host_test_*.py` 约 8k 行 | `.github/workflows/android.yml` 只运行其中 5 道门 | 26 个中多数无 runner；缺 PySide6 直接 `exit(0)`；本地已复现 pycryptodome 4.x 失败 |
| E2E / 工具脚本 | `tools/e2e/` 约 2.4k 行、`cpp/tools/` 约 2.2k 行 | 无自动入口 | `tools/e2e` 针对已删除的 Widgets 版目标；`_p1b_*` 旧快照可绕过退役守卫 |
| CI | `.github/workflows/CI.yml`、`android.yml`、`release.yml` | 仅 `android.yml` 在 `main` 分支运行，且只覆盖旧 Python 工具 | 活跃 C++/QML/桌面/Android `tests/` 零 CI（**2026-12-15 复核更新：项目未彻底完工前不开启 CI，属既定阶段安排，见 §4.4 记录项**） |

---

## 2. 总体结论

**测试有效性分层严重，不能用通过数量或覆盖率替代有效性。**

### 2.1 领域内真正有效的测试

- C++ 宿主测试中多数确实链接真实实现并有强断言：
  `host_test_jm_crypto`、`host_test_data_migrator`、`host_test_config_lock`、`host_test_account`、`host_test_update`、`host_test_net_client`（本地 `QTcpServer` 故障注入）、`test_category_api_parse`、`test_local_favorites`、`test_qml_viewmodels`/`test_reader_vm` 主体用例。
  复核中 `host_test_api_parity` 离线实测 `PASS 64 / FAIL 0`。
- QML `--regress` 中大量页面级与状态机行为断言有效。显式运行被默认门禁遗漏的两套件均稳定通过：
  - `--regress-suite api-parity-ui`：`PASS 15 / FAIL 0 / SKIP 0`
  - `--regress-suite reader-sr`：`PASS 28 / FAIL 0 / SKIP 0`
- `tests/desktop/test_desktop_upgrade.ps1` 的迁移/备份/回滚黑盒测试证据质量较高。
- `tests/desktop/test_desktop_concurrent_instances.ps1` 实测通过且使用隔离配置，是有效的“共享配置并发稳定性”测试（不是单实例测试）。
- Python 侧 `host_test_image_pipeline.py`（像素级参考算法比对 + 故障注入）、`host_test_file_dialog.py`、`smoke_test_android.py` 主体为真行为断言。
- Python 纯逻辑测试仍有实际价值：`host_test_read_mode.py`、`host_test_vfs.py`、`host_test_text_select.py`、`host_test_saf_bridge.py` 本机全部通过。

### 2.2 主要风险

1. **执行链结构性失效（P0）**
   - `run_host_tests.sh:64/67` 的字面 `\n` 导致 5 个宿主二进制不执行；`host_test_jm_api` 落入真网搜索分支，以线上搜索结果输出 `ALL PASS`，形成假绿（详见第 4 节）。
   - 多数 C++ 宿主测试、QML 回归、桌面套件、Android `tests/` 无 CI 自动执行（**2026-12-15 复核更新：这是"完工前不开启 CI"的既定安排，不作为当前缺陷；但因此本阶段所有门禁脚本必须人工全量执行**）。
   - `tests/desktop/run_all.ps1` 当前因 security scan 8 处命中返回 1，但报告仍写 suite PASS。
   - `tests/api_parity/run_api_parity.py` 当前静态门禁 `22/23`，且 QML exe 缺失时 `return 0`。
2. **假测试与假通过通道普遍**
   - 源码字符串 grep 冒充行为验证（api_parity 23 项静态检查、`test_desktop_network_advanced.py` 16 项、`test_anim_scene_coverage.py` 84 项 + `test_desktop_motion_a11y.py` 73 项等）。
   - 缺依赖/缺模型/缺 exe 后 SKIP 仍 `exit 0`（已复现 `test_batch_sr`、`test_reader_vm`、Python 缺 PySide6 场景）。
   - “注入即断言”/setter 自证、恒真断言、`PASS > 0 && FAIL == 0` 弱摘要断言。
3. **核心业务异常路径覆盖缺口**
   - 真实 401 会话过期/恢复、非幂等写回滚、空章节换域名、下载失败/CDN 回退/续传坏文件、更新包校验失败、配置损坏回滚、搜索/详情迟到响应竞态、账号切换等，多数只有源码 grep 或死端口断言，缺少本地双响应行为测试。
4. **报告/文档与实际漂移**
   - `docs/cpp_ui_qml_migration.md` 仍写 PASS 108；最新日志为 `PASS 625 / FAIL 0 / SKIP 5`。
   - `docs/api_parity_test_report_2026-12-14.md` 写静态 23/23；当前实测 22/23。
   - `docs/desktop_test_report_2026-12-11.md` 写 suite PASS；当前 security scan 失败。
   - `docs/test_coverage_gap_2026-12-11.md` 声称 `--parse-*` 已接入 `run_host_tests.sh`；实测未执行。

---

## 3. 场景来源与场景—测试覆盖矩阵

### 3.1 场景来源

| 来源类型 | 内容 | 出处 |
|---|---|---|
| 需求/功能缺口 | 分类、搜索筛选、评论分页、本地库导入、批量 JM 号、阅读器自动滚动/缩放/全屏/GIF/跨章、NAS、STR 等 44 项缺口 | `docs/feature_gap_remaining_tasks_2026-12-13.md`、`docs/cpp_feature_gap_vs_python_and_upstream_2026-12-12.md`、`docs/cpp_unwired_features_2026-11-13.md` |
| API 对齐需求 | P0-1 非幂等 retries=0、P0-2 jm3_version 只升不降、P0-3 图片头、P0-4 空章节换域名、P1-5~8、P2-9 liked/series_id/回滚/allow_redirect | `docs/api_gap_vs_upstream_2026-12-13.md`、`cpp/shell/jm_api.cpp` |
| 代码分支（异常/边界） | 域名轮换仅线路失败（`jm_api.cpp:329-335,559-567`）；401→SessionExpired（`:1332-1342`）；BOM 剥离（`:446-454`）；toggle 回滚（`:1484-1540`）；空章节重试（`:951-986`）；`NetClient` busy/重试/超时均分（`net_client.cpp:47-52,150,174-176`）；H3 探测回退 QNAM（`:321-341`）；下载续传 >1KB 判命中（`download_manager.cpp:576-582`）；页失败换 CDN 3 次（`:680-691`）；单章 >4GB 停止（`:713-718`）；`session.cpp:49-57,195-232` `.bak` 回退/401 保留 AVS；`data_migrator.cpp:77-106,160-164`；`config_lock.cpp:31-48`；`sr_engine.cpp:2414-2489` QNN→Vulkan→CPU；`vm_search.cpp:38-40`、`vm_library.cpp:150`、`vm_category.cpp:43,227`、`vm_detail.cpp:96-100` 迟到响应丢弃 | 各源文件 |
| 历史缺陷 | 分块数误用带扩展名致图片错位；页缓存旧结果复用；DeviceLost/Vulkan 回退；QNN 缺库/假报 NPU；导入失败抹掉 `session.ini`；升级后登录丢失 | `CHANGELOG`、`docs/data_persistence_upgrade_fix_2026-11-09.md`、`cpp/shell/ui/data_migrator.cpp:264-268` |
| 配置项/外部依赖 | `ui.ini` 各 section 键、`session.ini` 及 `.bak`、环境变量 `JM_UI_CONFIG/JM_DATA_DIR/JM_SR_*/JM_UPDATE_*/JM_WEB_BASE`、CLI `--regress/--regress-suite/--gridcheck/--smoke/--no-anim`、Android intent `jm.args` | `ui_prefs.cpp`、`session.cpp`、`qmlui/main.cpp:134-195`、`proxy_config.cpp` |
| 平台差异 | 冷启/强杀恢复、旋转、低存储、只读目录、并发启动、多显示器、睡眠唤醒、Doze | `docs/mobile_desktop_test_gap_2026-12-11.md`、`docs/test_coverage_gap_2026-12-11.md` |
| 用户/安全需求 | 会话凭证保护、日志脱敏、路径穿越/坏 zip 回滚、更新包 sha 校验、模型包路径安全、APK 发布签名 | `data_migrator.cpp`、`vm_library.cpp`、`update_checker.cpp`、`sr_plugin.cpp`、`tests/desktop/test_desktop_security_scan.py` |

### 3.2 场景—测试覆盖矩阵

状态口径：**真覆盖**（真实路径 + 有效断言）/ **部分** / **仅静态** / **假通过**（SKIP、恒真或注入即断言）/ **失效** / **缺失**。

| # | 场景/风险 | 风险 | 现有测试 | 覆盖状态 | 缺口 |
|---|---|---|---|---|---|
| 1 | 登录/会话：真实 401→SessionExpired、重启探测恢复、保留 AVS、退出清凭证、账号切换 | 高 | `TestApiParityUi.qml`（合成信号）、`host_test_jm_crypto`、`test_login_request` | 假通过/弱 | 无 401→Unwrap→`session.ini` 落盘；`AppContext::RestoreSession` 1200ms 探测失败；`vm_app.cpp:314-357` 账号切换零测试 |
| 2 | 非幂等写：retries=0、toggle 回滚、两步收藏 move、重复签到 | 高 | `host_test_api_parity`（64 断言通过）、`run_api_parity.py` 静态串 | 部分/仅静态 | 回滚行为无本地双响应测试；`run_api_parity.py` 仅查源码标识符与中文文案 |
| 3 | API 解析契约：login/album/chapter/favorites/items/comments/BOM/空章节/换域名 | 高 | `host_test_jm_api --parse-*`（5 组分别实测通过） | **失效**（runner） | `run_host_tests.sh:67` 触发真网搜索并假绿；空 images 换域名无行为测试；`Unwrap` 401/坏密文 envelope 未测 |
| 4 | 网络传输：重试/超时均分/DoH/代理/H3↔QNAM/TLS/重定向 | 高 | `host_test_net_client`（9 case 直连 HTTP + 32 并发）、`host_test_crypto_android` | 部分 | NodeHttp/QUIC 回退、HTTPS 成功、重定向、chunked、TLS 失败未覆盖；桌面 network_advanced 全静态 |
| 5 | 下载：续传/404 换 CDN/4GB 上限/取消/Fetching 中暂停/meta 损坏/重启恢复/同名章节 | 高 | `host_test_download`（48 断言；`/chapter` 经 emit 注入 `:426-435`） | 部分 | 未经过 `JmApi::FetchChapter`；页 404/坏图/取消/上限/meta 写失败/`.jm-download.json` 损坏未测；续传仅判 >1KB |
| 6 | 配置迁移/损坏隔离/备份/导入导出/写锁 | 高 | `host_test_data_migrator`（5 场景 32 断言）、`host_test_config_lock`（54 断言）、`test_desktop_upgrade.ps1`（32 项） | 真覆盖 | `config_lock` 无 runner；中断/UTF-16 BOM/坏 `.bak`/ImportData 截断未测；桌面 upgrade 不查 stderr/退出码 |
| 7 | 账号网页表单：注册/找回/确认/验证码/toastr/换域名 | 中 | `host_test_account`（40 断言，本地服务） | 真覆盖但未运行 | 未接入 runner；缺 500/换域名/无 toastr/引号转义/传输失败 |
| 8 | 更新包：version.txt/changelog/config、sha、截断、取消、超时 | 中 | `host_test_update`（5 端点 28 断言）、`update_mock_server.py` | 真覆盖但未运行 | runner 不执行；`ParseConfig/IsNewer/VersionWeight/Check` 零覆盖；空/非法 sha、404、HTML 200、超限未测；mock 无引用 |
| 9 | 阅读器：本地/在线章节、0 图/坏图/超大/跨章/预取、缩放/双页/GIF/全屏/自动滚动 | 中高 | QML `reader-*` 6 个套件 + `host_test_reader_vm` | 部分 | 在线章节成功/失败/0 图/跨章未测；PageLoader generation/缓存 schema 失效无测试；`TestReaderSr` 默认不跑但显式通过 28 断言；`RDR-E16` 恒真；`test_reader_vm` 缺 ORT 的 SR 段 SKIP 仍 exit 0 |
| 10 | 超分引擎/模型包/后端回退/插件 manifest/批量超分取消 | 中高 | `host_test_sr_nas`、`test_sr_vulkan`、`test_batch_sr`、QML `reader-sr` | 条件/部分 | `test_batch_sr`/`test_reader_vm` 缺 ORT 跳过后 exit 0 已复现；`test_sr_vulkan` 缺模型返回 0 为条件路径（本机因 VK-02~04 失败 exit 1）；QNN→Vulkan→CPU 回退、manifest 路径穿越、`persist=false` 未断言 |
| 11 | 搜索/分类/详情：迟到响应 token、失败态、空结果、筛选校验、购买防重入 | 中 | `test_qml_viewmodels`、`Regression.qml` 搜索段 | 部分 | error 分支、`simulateAlbumFailedForTest` 未用；扩展解析 setter 自证；并发竞态未卡 |
| 12 | 书架/收藏/本地库/导入 zip：增删改移、坏 zip 回滚、重名、路径穿越 | 中 | `test_local_favorites`、部分 `vm_library` 测试 | 部分 | 云端写操作缺失；FAV-E13 前提不成立；`vm_library.cpp` 删除路径被 security scan 标记待审 |
| 13 | 设置/偏好/主题/多语言/可访问性 | 中 | `TestSettingsNew.qml`、`accessibility_*`（静态） | 仅静态/弱 | 运行时语言切换、ts 覆盖率、QML 警告仅 NOTE 不失败 |
| 14 | Android 启动/强杀/HOME/旋转/低内存/权限/网络压测/APK 静态 | 中 | `tests/android/test_device_*`、`test_apk_static.py` | 弱/部分 | 设备断言以存活为主；旋转/低存储弱断言；权限脚本需真机复核；arm64 与 debug 证书无门禁；默认选到 `-wsa` 包；设备脚本非回归模式污染真实数据 |
| 15 | 桌面启动/升级/窗口/多屏/磁盘满/并发配置 | 中 | `startup_idle`、`lifecycle`、`upgrade`、`concurrent_instances`、`disk_quota`、`multimonitor` | 部分 | `concurrent_instances` 实测通过但只覆盖共享配置并发；单实例行为无专门测试；`security_scan` 当前红；`disk_quota/multimonitor` 基本 SKIP；11 个桌面脚本不入 runner |
| 16 | 安全基线：日志脱敏、删除路径、APK 签名/权限/明文流量 | 中 | `test_desktop_security_scan.py`、`test_apk_static.py` | 当前 FAIL / 弱 | 整文件白名单；默认 APK 使用 `CN=Android Debug` 证书仍 19/19 通过；不查 `exported`、`allowBackup`；证书 DN 正则与 apksigner 输出不匹配 |
| 17 | 历史缺陷回归：分块错位、缓存复用、DeviceLost、假 NPU、导入抹 session | 中 | 分散在 `host_test_jm_crypto`、`data_migrator`、`test_sr_vulkan` 等 | 部分 | 无“缺陷→用例”追溯清单；DeviceLost 与导入失败保护无专门断言 |
| 18 | 离线/隔离保证 | 高 | `Regression` 隔离配置 + `blockNetwork` | 部分 | `blockNetwork` 只关 H3，`ProxyConfig::Load()` 更早调用且默认 DoH/ECH 开启并触发 `Resolve/FetchEchConfig`；设备/桌面脚本多为真实配置目录 |

### 3.3 穷尽性假设

无法证明穷尽所有场景。矩阵来自文档、公开入口、grep 到的关键分支与历史缺陷，未做逐函数分支审计，也未进行真机/模拟器实跑。矩阵中的“部分”不代表未列出的分支已有测试。

---

## 4. 问题清单

按严重级别排序，同级别按修复成本从低到高。行号基于当前工作树。

### 4.1 P0（阻断门禁可信度，已实证优先）

| 文件:行号 | 类型 | 级别 | 证据 | 原因 | 修复建议 |
|---|---|---|---|---|---|
| `cpp/shell/host_tests/run_host_tests.sh:64` | 执行链缺陷 | P0 | 实测 bash 解析为 5 个参数，首项 `host_test_qml_corenrun_one`；`run_one` 将首项作二进制名 → MISSING；`host_test_qml_core/update/account/sr_nas/download` 均不执行 | 字面 `\n` 被 bash 解析为字符 `n` 并重新分词 | 拆成多行并逐项加 `timeout` |
| `cpp/shell/host_tests/run_host_tests.sh:67` | 执行链缺陷 + 假绿 | P0 | 实际 `host_test_jm_api` 的 `argv[1]` 为 `--parse-albumnrun_one`；不匹配 `host_test_jm_api.cpp:386-397` 任何分支，落入 `:397-431` 真网搜索；实测请求 `https://www.cdnhjk.net/setting` 与 `/search`，返回 80 条线上结果并输出 `ALL PASS`、exit 0 | 离线解析测试被静默替换为真网搜索，在联网环境下假绿 | 加 `--parse-all` 单入口；真网模式必须 `--live` 显式开启；runner 断言离线输出标记 |
| `tests/desktop/test_desktop_security_scan.py:413-463` + `tests/desktop/run_all.ps1:6-7` | 门禁失真 | P0 | 两次实测 exit=1，8 处命中：`host_tests/test_local_favorites.cpp:372/544/559`、`qmlui/core/vm_library.cpp:663/669/676/684`、`qmlui/core/vm_reader.cpp:543`；`docs/desktop_test_report_2026-12-11.md` 仍称 PASS | 12-14 新代码未过规则；扫描包含测试代码；报告过期 | 排除 `host_tests/`；审计 `completeBaseName` 删除路径；重跑并更新报告 |
| `tests/api_parity/run_api_parity.py:70` | 失效静态门禁 | P0 | 实测 `static_checks()` 返回 1，`FAILED ['P0-2 QML 启动调用 FetchSetting()']`；该调用已移至 `qmlui/core/vm_app.cpp:29`，`main.cpp` 无此字符串 | 静态字符串随重构必然失效，当前入口恒失败 | 删除，改行为断言（启动顺序/`startupWarmup`） |
| `tests/api_parity/run_api_parity.py:178-185,197,210` | 假绿 | P0 | 将 `QML_BUILD` 指向不存在路径后 `run_qml_suite()` 输出“跳过 QML 套件”并返回 **0** | 删除 QML 构建产物即可让 15 条 UI 断言消失并被计为通过 | 缺失返回 2；汇总区分 SKIP 与 PASS |
| `tests/api_parity/run_api_parity.py:97-99,135-136` | 假测试 | P0 | P0-4 只查 `FetchChapterAttempt(chapterId, emptyRetries - 1);` 与日志串 `chapter empty images`；toggle 回滚只查 `PostFavoriteToggle` 与中文串 `已自动回滚` | 只证明字符串存在，不验证重试/回滚行为；报告 §8 亦自认未测 | 本地 `QTcpServer` 构造空 images→换域名重试与 toggle 反向响应的行为断言 |
| `tests/android/test_device_regress.py:581-583` | 假测试（弱断言） | P0 | 汇总仅断言 `fail_count == 0` 且 `pass_count > 0`；SKIP 仅打印 | 套件可被裁剪或大量转 SKIP 仍绿 | 断言 `PASS >= 基线`、`SKIP <= K`、核心套件清单存在 |
| `tools/e2e/E2eCommon.ps1:7,19-20` + `Run-Plan.ps1` | 过时整套 | P0 | exe 指向已删 `cpp/shell/ui/build/jmcomic_ui.exe`；`qmlui/main.cpp:164-173` 只有 10 个 flag；脚本依赖旧 165 个 flag | 对活跃 QML 产品 0 覆盖；僵尸 exe 仍在盘上可能跑绿 | 归档/删除；将有效能力迁移到 `tests/desktop` |
| `tools/e2e/_p1b_Run-Plan.ps1:15`、`_p1b_E2eCommon.ps1:6-7` | 假测试/执行链/污染 | P0 | 旧快照无退役守卫；全文件无 `JM_UI_CONFIG/JM_DATA_DIR` 隔离 | 绕过守卫运行会改写真实 `ui.ini`/代理节点/下载目录 | 删除两份 `_p1b_*` |
| `cpp/shell/qmlui/qml/Regression.qml:1601-1628` vs `:329-353` | 执行链缺陷 | P0 | 默认 `buildSteps` 不含 `reader-sr`、`api-parity-ui`；默认日志 `build_logs/regress_latest.log` 无 `APU-*`/`SR-*`；显式运行两套件分别通过 15/28 条断言 | 43 条有效 UI/阅读器超分断言不在主门禁 | 加入默认步骤；本地 runner 校验套件清单等于 `qml/regress` 文件集合（完工后由 CI 校验） |
| `cpp/shell/qmlui/core/regression.cpp:144-159` + `qmlui/main.cpp:252` | 框架隔离缺陷 | P0 | `main.cpp:252` 先 `ProxyConfig::Load()`；`proxy_config.cpp:978` 调 `SyncDohClient()`；`:547-549` 对 API/图床域名执行 `Resolve()`；`doh_client.cpp:109` 在启用 ECH 时调用 `FetchEchConfig()`；`blockNetwork` 之后才执行且只关 H3 | “全程不触网”的隔离在代码路径上不完整；运行时实际流量未抓包量化 | `blockNetwork` 前关闭 DoH/ECH；增加出站请求计数断言 |

> **2026-12-15 复核更新（CI 降级）**：原 P0 表中的"全局执行链（CI）"一条已**降级为 P3 记录项**，移入 §4.4。项目未彻底完工前不开启 CI 是既定决策，"无 CI 消费"属阶段状态而非门禁缺陷。**但由此产生的直接后果是本阶段所有门禁脚本必须人工全量执行**（`run_host_tests.sh`、`regress_matrix.ps1`、`tests/desktop/run_all.ps1`、`tests/android/run_all.py` 及 `run_api_parity.py`），上述 P0/P1 项没有自动化兜底。CI 相关整改统一后移到完工阶段，届时升回 P0。逐条复核见 `docs/test_architecture_audit_review_2026-12-15.md` 的 P0-03。

### 4.2 P1（削弱有效性 / 关键缺口 / 假通过）

| 文件:行号 | 类型 | 级别 | 证据 | 原因 | 修复建议 |
|---|---|---|---|---|---|
| `cpp/shell/host_tests/test_batch_sr.cpp:240-245` | 假通过 | P1 | 实跑当前二进制：`SKIP: 超分不可用（缺少 onnxruntime.dll）`，最终 `PASS 37 / FAIL 0`，exit 0 | 推理用例未执行仍报通过 | 缺依赖退出非 0 或独立 SKIP 退出码 |
| `cpp/shell/host_tests/test_reader_vm.cpp:785-787` | 假通过 | P1 | 实跑当前二进制：`SKIP: 超分不可用`，最终 `PASS 196 / FAIL 0`，exit 0 | 超分段未执行仍报通过 | 同上 |
| `cpp/shell/host_tests/test_qml_viewmodels.cpp:325,1099-1234` | 脆弱/隔离失效 | P1 | `qunsetenv("JM_WEB_BASE")` 后调用 `registerAccount/resetPassword/...`；`jm_account.cpp:17-23,39` 默认真实域名；顶部 `:37-42` 声明“不触网” | 测试可能真实出网（未运行该二进制以避免写操作，代码路径明确） | 初始化后 `SetBases({"127.0.0.1:1"})` |
| `cpp/shell/host_tests/host_test_jm_api.cpp:422,426-431` | 外网依赖/弱断言 | P1 | 默认模式发起真网 `Search()`，仅断言 `items.isEmpty()?3:0`；已被 runner 的坏参数实际触发 | 随外网波动，且构成假绿 | 真网模式强制 `--live` 或拆独立二进制 |
| `cpp/shell/host_tests/host_test_download.cpp:426-435` | 覆盖缺口 | P1 | 手动 `emit ChapterReady` 注入，不经过 `JmApi::FetchChapter` | 空章节换域名、解密失败、401 与下载的真实接线未测 | 本地双域名 + 可注入解密的 `FetchChapter` 测试 |
| `cpp/shell/host_tests/test_qml_viewmodels.cpp:1253-1256,2359-2361` | 假测试（自证） | P1 | `beginSearchForTest/lastQueryForTest` 复刻 `search()` 的 query 拼装；`simulateAlbumExtrasForTest(...)` 后断言同值 | 测的是测试专用缝/setter，不是真实解析或搜索状态机 | 提取纯函数，走真实 `search()+SearchReady`/`AlbumReady` |
| `cpp/shell/host_tests/test_reader_vm.cpp:539-558` | 假测试（恒真） | P1 | `SetRoot(badRoot)` 因 `download_manager.cpp:195-196` 失败时 Root 不变 → `ok=true`，`if(!ok)` 不进入 | 唯一分支为空操作 | 用同名文件/只读占位使写入真实失败 |
| `cpp/shell/host_tests/test_local_favorites.cpp:562-584` | 假测试 | P1 | `JM_DATA_DIR=文件/sub` 被 `app_paths.cpp:127-146` 回退到 `QStandardPaths`，实际写入成功 | “写失败不崩”从未触发 | 令目标 JSON 路径被目录占位使 `QSaveFile` 失败 |
| `cpp/shell/qmlui/qml/Regression.qml:1134-1147` | 脆弱/条件跳过 | P1 | 去重断言 `else Regress.skip(...)`；历史 WSA 日志出现该 SKIP | 竞态失败分支转 SKIP 仍 exit 0 | 用可暂停下载器/状态夹具消除竞态 |
| `cpp/shell/qmlui/qml/regress/TestDetailExtras.qml:20-34` | 假测试 | P1 | 先 `simulateAlbumExtrasForTest(12,3456,…)` 再断言 `Detail.likes===12` | setter 自证；DEQ-02 只查进页 + 无警告 | 用 `HandleAlbumReady` JSON 夹具断言页面文案 |
| `Regression.qml:710-724` | 假测试 | P1 | `simulateNodesFinishedForTest` 在 `!testingNodes_` 时直接 return | 只验证 helper 早退，真实取消后晚到结果未跑 | 经真实 NodeTester 信号驱动 VM |
| `TestApiParityUi.qml:58-76` | 假测试/弱断言 | P1 | 直接发 `FavoriteFolderListReady(true,…)`，仅断言 `loggedIn/expiredReason` | 绕过 `/favorite` 请求与 401 判断；未查 `session.ini`；`ok=false` 未测 | 走真实 Unwrap 信号；断言 `session.ini`；补失败分支 |
| `TestStartupHome.qml:90-101` | 恒真 | P1 | 断言 `startupWarmupQueued===true`；`Main.qml:125` 已 `Qt.callLater(App.startupWarmup)` | 断言调用前已为真 | 复位 flag 或断言请求队列顺序 |
| `tools/regress_matrix.ps1:71-74` | 执行链 | P1 | 只看 `ExitCode`；`regression.cpp:616-625` 全 SKIP/0 断言也 exit 0 | PASS/SKIP 无阈值 | 解析汇总行要求 `PASS>=N, SKIP<=K`；加外部超时 |
| `tests/desktop/test_desktop_lifecycle.ps1:247-253,477-484` | 脆弱/数据污染 | P1 | 仅 case5 设 `JM_UI_CONFIG`；其它 case 使用真实用户配置/数据；单实例按 ConfigDir 命名，用户已开应用时新进程立即 exit0 | 测试受用户状态影响且污染真实数据 | 所有 case 使用唯一隔离 config/data/cache 并 finally 清理 |
| `tests/desktop/test_desktop_lifecycle.ps1:190-203,409-410,425-450,534-553,577-578` | 假测试（只存活） | P1 | `Stop-Process` 无 `-Force` 仍是 TerminateProcess；不查 `ExitCode`；resize 只 `Write-Info`；DPI 仅窗口出现；每轮新进程只采样一次 | 不能证明关闭/resize/DPI/泄漏行为 | 断言 `ExitCode=0`、期望尺寸、`devicePixelRatio`；单进程长时采样 |
| `tests/desktop/test_desktop_lifecycle.ps1:56-62,205-223,382-383,412-413` | 假测试（崩溃检测） | P1 | 仅靠 stderr 5 个子串；Windows 原生崩溃通常不写 stderr；强杀后扫描无意义；`:345` 进程早退仍 PASS | 真崩溃漏检 | 查退出码/异常码/WER；强杀轮不计崩溃扫描 |
| `tests/desktop/test_desktop_upgrade.ps1:218-305,308-335,635-638` | 覆盖缺口/过度宣称 | P1 | stderr 保存但不扫描；`Stop-JmApp` 不判失败；case5 隔离/备份只 `Write-Log INFO` | 坏 ini 隔离与崩溃回归漏检 | 断言 `.corrupt-*` 存在且字节等于原文件、`ui.ini` 重建；断言 stderr 无 QML 错误 |
| `tests/desktop/test_desktop_network_advanced.py:154-201,218-228,325-397` | 假测试（全静态） | P1 | 实跑 16/16 PASS，全部为文件存在/CMake 子串/符号计数/token 顺序；不运行二进制；`JM_WITH_QUIC` 只查 `#ifdef` 文本 | 不能证明 H3/ECH/DoH/超时行为 | 改本地死端口/假服务运行时门禁 |
| `tests/desktop/test_desktop_security_scan.py:55-61,347,285-364` | 弱规则 | P1 | rule3 按 basename 整文件豁免；仅 3 种语法；rule1 仅单行；rule4 仅 `%s` | 覆盖窄、可绕过；当前本身失败 | 行级 + 哈希白名单；支持多行日志；排除 host_tests |
| `tests/desktop/test_desktop_accessibility_pages.py:190-200` | 假测试（恒真） | P1 | `appbutton_effective = total`；TextField 只断言 `textfield_total>0`，缺失只 INFO；实跑 4/4 PASS | 不验证覆盖 | 逐块断言；TextField 缺失计 FAIL |
| `tests/desktop/test_desktop_startup_idle.ps1:92-98` | 假测试（吞异常） | P1 | QML 警告/TypeError 只 `NOTE` 不失败 | 带 QML 错误仍 PASS | 白名单无害警告，其余计 FAIL |
| `tests/desktop/run_all.ps1:5-21` | 执行链 | P1 | 只调 6/17 个桌面脚本；network_advanced/anim/motion/a11y/i18n/packaging/concurrent/disk_quota/multimonitor/window_events/hyperv 未接入 | “suite PASS”≠全量桌面通过 | 补齐或拆分命名并纳入本地全量 runner（完工后纳入 CI） |
| `tools/e2e/E2eCommon.ps1:52,499` | 假测试（死代码） | P1 | 编码损坏吞换行：`if (IsWindowVisible(h)...)` 与 `$warmSec = ...` 与前一行注释同行 | 可视窗口兜底与预热过滤失效，冷启动样本计入 uiP95 | 修编码或删除文件 |
| `tools/e2e/E2eCommon.ps1:578-581,741-744` | 假测试 | P1 | hwnd 找不到/样本不足时 `uiP95=-1`，`-1 > Max` 恒假；4 进程全非 0 且含 `sr-upscale: FAIL` 记 PASS；不查输出 PNG | 窗口标题不符时 UI 门禁全失效；并行 SR 全失败算通过 | 缺失即 FAIL；断言输出 PNG 存在/尺寸/非空白 |
| `tools/e2e/Run-Plan.ps1:139-149,227-231,119,122,128,197` | 假测试/覆盖缺口 | P1 | A9 四后端统一查日志前缀不验产物/后端；B11 仅“进程活 3s”；`pass=\d+` 允许 0 | 后端回退 CPU/空跑仍 PASS；自检 0 断言也过 | 校验后端名与 PNG；`pass=[1-9]\d*` |
| `cpp/tools/c1_w7_manual_check.py:453,495,499,547-556,685-686` | 假测试/过时 | P1 | F5 查 `startswith("zoom")` 而源码为 `缩放 N%`（`reader.cpp:1209,1281`）；F6 查 `two-page on` 而源码为 `read-mode`（`:1317`）；S2 忽略 `tap` 返回值 10 次；REVIEW/SKIP 不计退出码 | 与当前 c1shell 源码脱节；S2 不验翻页 | 改串/`logcat -c`；断言页码差=10；SKIP/REVIEW 非 0 |
| `cpp/tools/c1_w7_regression.sh:121-128,196,209,254-268,316-317` | 执行链（假绿） | P1 | 安装失败只写报告；PSS/FPS/启动不进退出码；APK 门禁 `|| true`；`:196` 日志串源码已无 | 安装失败/性能不达标仍 exit 0；针对不可重建旧目标 | 汇总入退出码；改调 `check_ui_apk_16kb.py` 去 `|| true`；退役或迁移 |
| `python/android/tools/host_test_crypto_android.py:160` + `requirements_android_ci.txt:21` | 脆弱测试（本机已复现失败） | P1 | 本机 pycryptodome 4.7.0 实跑输出 `FAIL python -OO -> backend=cffi (期望 ctypes)`，exit 1；依赖未钉版本 | pycryptodome 4.x 后端行为变化；恢复 CI 后存在确定红风险（本阶段该门不跑） | 钉 `pycryptodome==3.24.1` 或修改预期并单独验证 optimize 行为 |
| `tests/android/run_all.py:96-110` | 执行链 | P1 | `--apk` 只传 `regress`，grid/lifecycle 用已安装旧包；regress 失败仍继续 | 被测 APK 与断言对象不可追溯 | grid/lifecycle 也传 `--apk`；regress 非 0 即停 |
| `tests/android/test_apk_static.py:158-171` | 脆弱/选错产物 | P1 | 实跑默认选中 `cpp/dist/JMComic-Qt-1.01-x86_64-nomodels-wsa.apk`；报告验证的是 1.02（12-11） | 默认 APK 不可复现 | 显式 `--apk` 或校验 version/SHA256；统一选包逻辑 |
| `tests/android/test_apk_static.py:610-644,41-43` | 覆盖缺口（已实证） | P1 | 默认 APK 静态门禁 `PASS (19/19)`，但 `apksigner --print-certs` 显示 `CN=Android Debug`；`:626` 正则 `Signer #1 certificate DN` 与当前输出 `V3.0 Signer: certificate DN:` 不匹配，日志 `cert=unknown`；ABI 写死 x86_64 | debug 证书可通过发布门禁；证书信息未解析；arm64 无门禁 | 证书指纹白名单/拒绝 `CN=Android Debug`；修复 DN 正则；`--abi` 参数化 |
| `tests/android/test_device_lifecycle.py:911-920,635-702,387-400` | 弱断言/污染 | P1 | 旋转只 `settings put`+sleep+`assert_alive_resumed`；PSS 仅 `>0 且 ≤2048MB` 无增长比较；非 regress 启动触真实网络与数据目录 | 旋转/泄漏门禁名存实亡；真机数据污染（未实机复跑） | 断言方向值与无 QML 警告；PSS 首末增量；统一隔离参数 |
| `tests/android/test_device_network_stress.py:70-76` | 弱断言 | P1 | `am broadcast ...DEVICE_STORAGE_LOW` 返回值被忽略；之后只查 pid 存活与 RESUMED | 即使广播未送达，断言与广播前等价；是否被系统拒绝未实证 | 校验广播输出；用可验证信号；失败即 FAIL/SKIP |
| `python/android/tools` 中 12 个 UI host test（`app_state:30`、`download_card:32`、`input_focus:49`、`proxy_dropdowns:33`、`proxy_list_layout:34`、`search_popup:45`、`spin_focus:45`、`sr_layout:28`、`sr_model_list:34`、`table_touch:45`、`tap_gate:47`、`widget_guard_audit:35`） | 假通过通道 | P1 | 缺 PySide6 直接 `exit(0)`；本机实跑 `host_test_app_state.py`/`host_test_tap_gate.py` 均打印 SKIP 且 exit 0 | 接入门禁/CI 时依赖缺失即“全绿”（本阶段 CI 未开启，风险在接入时） | 非零退出，或 `JM_ALLOW_SKIP=1` 显式放行 |
| `python/android/tools` 26 个 host test 中多数无 runner | 执行链 | P1 | `android.yml` 只跑 5 道门；`wsl_run_host_test.sh:24` 只跑 sr_qnn；`check_pybundle_align.py` 全仓无调用 | 长期不跑→腐烂（本阶段无 CI，只能靠本地 runner） | 建统一矩阵 runner 按退出码全量；完工后挂 nightly |

### 4.3 P2（弱化证明力 / 局部缺口 / 环境脆弱）

| 文件:行号 | 类型 | 级别 | 证据 | 原因 | 修复建议 |
|---|---|---|---|---|---|
| `cpp/shell/host_tests/test_sr_vulkan.cpp:217-228,390-391` | 条件性假通过 | P2 | 缺 `sr_models` 或模型时 `Skip(...); return g_fail ? 1 : 0`；本机实跑因 VK-02~04 先失败：`PASS 5 FAIL 3 SKIP 1`，exit 1 | 条件路径存在：若前置项通过仅缺模型会以全 SKIP 退出 0；本机未复现该形态 | 缺依赖退出独立 SKIP 码；或要求显式允许跳过 |
| `cpp/shell/host_tests/run_host_tests.sh`（整体） | 执行链 | P2 | 修复 `\n` 后仍有多个 CMake 目标未列入脚本；`test_sr_vulkan` 只靠手动 ps1 | 门禁不完整 | 统一 runner 覆盖全部 19 个目标 |
| `cpp/shell/host_tests/CMakeLists.txt:558-559,620-621,655-656,689-690` | 脆弱构建 | P2 | 硬编码 `include/QtCore/6.12.0`、`QtGui/6.12.0` 私有头路径（`test_qml_viewmodels.cpp:70` 用 `qzipwriter_p.h`） | 换 Qt 小版本即构建失败 | 用 `Qt6::CorePrivate` 或移除私有头依赖 |
| `cpp/shell/host_tests/host_test_net_client.cpp:242-253,264-268` | 脆弱测试 | P2 | `.invalid` 域名期望 DnsError；TLS 失败接受 TimeOut | DNS 劫持/慢解析误报 | 本机 DNS 注入或放宽为明确集合 |
| `cpp/shell/host_tests/test_qml_viewmodels.cpp:342-350,501-542,2337` | 弱/恒真/名实不符 | P2 | 第二次 `loadTree()` 只断言 `treeLoading()==true`；“树为空时是空操作”实为越界夹紧；`CHECK(s.cacheFiles() >= 0)` | 分支未真验证 | 请求计数/generation；改真实空树/重试；删 `>=0` |
| `cpp/shell/host_tests/test_sr_nas.cpp:188-193` | 低价值 | P2 | `alsoBundled` 参数在 `sr_plugin.cpp:634` 已 `Q_UNUSED` | 标题宣称语义不存在 | 改断言“不扫描外部目录”回归 |
| `cpp/shell/host_tests/host_test_sr_nas.cpp`（SR/NAS 部分） | 覆盖缺口 | P2 | `ParseManifest` 非法 JSON/空 models/缺 base_url、Install sha 校验、`NasStore` 畸形 XML 未测 | 安装路径与安全边界无断言 | 补非法清单与路径穿越用例 |
| `cpp/shell/host_tests/host_test_update.cpp`（Check/ParseConfig） | 覆盖缺口 | P2 | `ParseConfig/IsNewer/VersionWeight/Check/RotateBase` 零覆盖；DownloadPackage 拒绝分支（`:466-491`）未测 | 更新判定逻辑全靠真网手测 | 表驱动版本比较 + 拒绝分支 |
| `cpp/shell/host_tests/host_test_account.cpp` | 覆盖缺口 | P2 | 缺换域名重试（`jm_account.cpp:221-236`）、无 toastr 2xx（`:271-276`）、500/404、转义引号 | 异常路径无断言 | 本地服务多路由故障注入 |
| `cpp/shell/host_tests/host_test_net_client.cpp`（未覆盖路径） | 覆盖缺口 | P2 | 只测 QNAM 直连 HTTP；`connectIp/NodeHttp/QUIC 回退/代理路由`（`net_client.cpp:215-290`）、重定向、HTTPS 成功、截断未测 | 高风险网络主路径无宿主测试 | 本地 TLS/节点/代理 mock |
| `Regression.qml:596-644,726-746` | 脆弱 | P2 | 40% `durationFast` 采样 opacity；Toast 第二项仅 30ms 余量；`busyProbe` 测隐藏探针动画 | 依赖帧时序 | 用 `finished` 信号/可控时钟 |
| `TestReaderGif.qml:174-185,269-287` | 脆弱 | P2 | 160ms 内帧号必须变化；硬编码 Qt 文案 `Error Reading Animated Image File` | 随 Qt 版本/负载变化 | 等 `currentFrameChanged`；用自有错误标志 |
| `TestReaderFullscreen.qml:61-71,156-170,265-275,290-294` | 脆弱/平台 | P2 | 真实窗口 visibility；FS-11 精确 width 相等而 DEQ-05 容差 32dp；FS-10b 无条件 skip | 平台夹紧假失败；缺口修好不变绿 | 抽象窗口状态/统一容差/条件断言 |
| `Regression.qml:476-495` | 强耦合 | P2 | 测试重写产品列数公式 + 600 阈值（`ComicGrid.qml:30-33`） | 改断点即红且发现不了公式错 | 断言不变量（铺满/无重叠） |
| `TestReaderAutoScroll.qml:129-131,222-237` | 脆弱夹具 | P2 | 假设 3 张图 `unitSize=2 unitCount=2`；依赖 `docs/testdata` 排序前 3 个与 4 级 `cdUp` | 数据/打包变化即假失败或整包 SKIP | 自生成固定夹具 |
| `Regression.qml:1381-1415,1311-1327` | 弱/假支撑 | P2 | 空白输入只查 `Search.query` 未变；`expireSession/fakeSession` 直改/直发信号 | 未测不发请求、401 分支、`session.ini` 持久化 | 断言 `takeApiLogs` 无新请求；走 Unwrap |
| `Regression.qml:1173-1227` | 假测试/重复 | P2 | 第 6 节自建 `ConfirmDialog` + 测试自有 `confirmedCount` 自增 | 断言测试自己接的槽，非业务动作 | 改测真实页面危险动作确认 + 取消副作用 |
| `qmlui/main.cpp:261` | 执行链/确定性 | P2 | `SetAutoDegradeEnabled(!parser.isSet(regressOpt))`；`--regress-suite/--gridcheck` 仍开降级 | 4s 后可能改 `durationFast` | 改 `!regressMode` |
| `TestApiParityUi.qml:18-56` | 弱断言 | P2 | 只 `open*ForTest` 打开弹层 + 无警告 + `liked===false` 默认值 | 不测收藏夹/重命名业务 | 点击后断言 `ComicActions.addFavorite(albumId,folderId)` 参数 |
| `tests/desktop/test_desktop_upgrade.ps1:12-13,480-481` | 文档不符 | P2 | 头部称验证 themeMode/fontScale/recent，夹具仅 theme/apiLine/http3 | 期望错位 | 修正文档或补夹具 |
| `tests/desktop/test_desktop_window_events.ps1:12-16,19-22` | 假测试/脆弱 | P2 | `else` 分支 `PostMessage($h=0,...)`；`Chk 'multi-monitor available' $true` 恒真；sleep 恒 SKIP；不判 exit code | 兜底失效、场景空转 | 修兜底/断言 ExitCode=0/删空检查 |
| `tests/desktop/test_desktop_multimonitor.ps1:4,6,15-20` | 假测试 | P2 | `<2` 屏 SKIP exit0；2 屏只判 `SetWindowPos` 返回 + 存活；硬编码用户路径 | 基本永远 SKIP 或只测不崩 | `GetWindowRect`/`MonitorFromWindow` 校验；隔离；缺环境 exit2 |
| `tests/desktop/test_desktop_disk_quota.ps1:4-8,33-35` | 从未运行/弱 | P2 | 管理员门 exit2；固定 X: 与个人路径；“alive after 2s” 无等待；仅窗口 + 存活 | 高风险场景零验证 | 用配额/受限目录替代 VHD；补等待与降级断言 |
| `tests/desktop/test_hyperv_sleep_wake.ps1:13-16,29-33,55-61` | 无用测试 | P2 | 全程不启动/不检查 JMComic；SKIP exit0；`-SkipHeartbeat` 时仍 `$okHb=$true` | 与桌面产品无关且伪 PASS | 移出桌面套件 |
| `tests/desktop/test_desktop_packaging.py:33,39,46-51` | 脆弱/低价值 | P2 | 默认 exe 相对 CWD；硬编码 `C:\Qt\6.12.0`；签名恒 SKIP；不检查 dist/部署 | 换机即失败，不证明可分发 | 参数化并验证部署目录 + 启动冒烟 |
| `tests/desktop/test_startup_wiring.py:59-61,88-98` | 弱静态 | P2 | check3 任一行含 `initialItem:` 即过；文档称扫所有 QML 实际只 `AppShell.qml`；实跑 PASS | 回归可绕过 | 解析 initialItem 目标 + 跑 `--regress-suite startup-home` |
| `test_anim_scene_coverage.py:47-231` 与 `test_desktop_motion_a11y.py:21-179` | 重复/脆弱 | P2 | 实跑 84/84 与 73/73 PASS；约 50 项重复；精确源码串；`anim:217` 只检查另一测试文件存在 | 重构即红、死代码可过 | 合并为一套，改行为断言，删自证项 |
| `tests/desktop/test_desktop_accessibility_i18n.py:12-41` | 静态冒充行为 | P2 | 实跑 11/11 PASS，仅计数/子串；ts 411 条 vs qsTr 839 未查覆盖率 | 不证明切换生效 | 断言 ts 覆盖率与运行时切换 |
| 桌面/qml/tool 脚本硬编码 Qt 路径 | 脆弱 | P2 | `lifecycle:45-46`、`upgrade:47-48`、`comic_grid:9`、`startup_idle:18-19`、`regress_matrix:17,21`、`run-sr-vulkan-test.ps1:30-31` | 换 Qt/机器即环境失败；全链路无超时 | `QTDIR`/参数探测；每步超时 |
| `tests/android/test_device_permissions.py:6,48-70` | 待真机复核/脆弱 | P2 | 当前 APK 声明 READ/WRITE（已静态实测）；脚本 `:48-50` 无可撤销权限时返回 2；硬编码 QtActivity；`topResumedActivity` 非行级；未清 logcat。无设备，未实机确认安卓 14 行为 | 权限模型可能使场景跳过；不构成假绿但覆盖不确定 | 真机复核权限模型；复用 resolve-activity；逐行解析授权；清理/宽限 logcat |
| `tests/android/test_device_lifecycle.py:1097-1104`、`test_device_grid_layout.py:56-70,184` | 环境归类/魔法数 | P2 | 包未安装 exit1 而非 2；grid 凡非 0（含 timeout）归类 PreconditionError→exit2；`len(grid_ok)<28` 魔法数（实际 35） | 测试失败伪装环境错误；用例增减即假失败 | 区分失败/环境；期望数由套件常量导出；finally 停应用 |
| `tests/android/test_device_regress.py:58-62,698-714` | 无用正则/弱 | P2 | `"QML error"` 全仓无产出点；`AndroidRuntime.*FATAL` 被 `FATAL EXCEPTION` 覆盖；汇总后只 `sleep(0.5)` 再抓日志 | 恒真且漏收尾崩溃 | 删无效正则；宽限窗口轮询 |
| `tests/android/test_shared_net_faults.py:17-33` | 孤立 + 脆弱 | P2 | 硬编码 `C:\Qt\...`、Windows 编译器路径无 `os.name` 判断；只判 `returncode==0`；无任何入口调用 | 跨平台必坏，0 用例也绿 | 跨平台配置；校验输出 `N passed`；接入 runner |
| `cpp/tools/account_mock_server.py:43-52,68-69,94` | 假测试（若接入） | P2 | 恒 200、单线程、不校验 Content-Type；无引用 | 只能测 happy path | `ThreadingHTTPServer` + 故障注入参数；接线 |
| `cpp/tools/update_mock_server.py:28-35` | 覆盖缺口 | P2 | 仅 3 路径 200/404，无 sha 缺失/错误/截断/status0/超时 | 计划中的失败路径无法实现 | 可注入响应表 |
| `tools/e2e/Prepare-TestData.ps1:5`、`gen_testdata.py:31-63` | 脆弱/覆盖 | P2 | 默认章节路径为作者本机；无真实目录静默生成 12 页，A2 硬编码 `pages=26`；`testdata/` 被 `.gitignore:232` 忽略 | 干净机器不可复现 | 提交合成夹具或 manifest |
| `python/android/tools/smoke_test_android.py:300-306,888-906` | 覆盖缺口/脆弱 | P2 | `manifestModels` 只做单向子集，真实 44/49 缺 5 个 `WAIFU2X_PHOTO_*` 仍通过；惯性阈值依赖真实时钟 | 清单缺项静默；慢 runner 抖 | 双向相等；注入时间戳 |
| `python/android/tools/host_test_download_card.py:71-78,222,298` | 不隔离 | P2 | 真 `DownloadView` 打开 `download.db`，`RemoveRecord` 删库；写 `build_logs` PNG | 污染真实状态 | chdir TMP、桩掉 DB |
| `tests/android/test_device_network_stress.py:36-37,78-79` | 脆弱 | P2 | `adb emu` 仅模拟器且无 `ro.kernel.qemu` 守卫；被 kill 时网络保持降级 | 真机必红且污染模拟器网络 | 检测守卫；trap 恢复 |

### 4.4 P3（低价值/冗余/文档漂移，抽选）

| 文件:行号 | 类型 | 级别 | 证据 | 修复建议 |
|---|---|---|---|---|
| `.github/workflows/CI.yml:17,54,92` + `android.yml:14-19,65-79` + `release.yml:11,32,50,...` | 执行链（**记录项，原 P0**） | P3 | `CI.yml`/`release.yml` 各 job 带 `if: github.repository == 'tonquer/JMComic-qt'`，本仓库（`origin=chiptrick/JMComic-qt-Plus`）全部跳过；`android.yml` 仅在 `main` 分支 push/PR 触发、只跑 5 道 Python 门；19 个 C++ 宿主目标无统一 runner | 项目未彻底完工前不开启 CI（既定决策）→ 本阶段不整改，仅记录事实。**完工后**恢复仓库条件、给 `android.yml` 补分支，并接入 `run_host_tests.sh` 全量 + `regress_matrix.ps1` + `tests/desktop/run_all.ps1` + Android 静态门禁，届时升回 P0 |
| `tests/api_parity/run_api_parity.py:68-141`（其余 20 条静态） | 仅静态/脆弱 | P3 | 与 `host_test_api_parity` 行为断言重复（68/76-84/93/114-118/132-134）；`count(...)==2` 与空白格式绑定（`:87-92`）；`'liked' in vm_detail.h` 注释即可满足 | 删除重复项；保留项改 AST/正则容错 |
| `tests/api_parity/run_api_parity.py:37-40,57-65` | 可移植性 | P3 | 硬编码 `C:/Qt/6.12.0`；`read()` 直接抛异常 | 环境变量覆盖 |
| `tests/android/run_all.py:7,67-73` | 文档/健壮性 | P3 | docstring 提 `--require-device` 未实现；`run_script` 未捕获 `TimeoutExpired` | 实现或删文档；捕获超时 |
| `tests/android/test_device_permissions.py:27` | 无用参数 | P3 | `--timeout` 未使用 | 删除 |
| `tests/android/test_device_regress.py:60` | 重复正则 | P3 | 被 `:59` 覆盖 | 删除 |
| 多份 `docs/*_report_*.md` | 文档过期 | P3 | PASS 108 vs 实测 625；api_parity 23/23 vs 实测 22/23；desktop suite PASS vs security scan FAIL | 由 runner 输出生成报告 |
| `cpp/shell/host_tests/test_login_request.cpp:75,86` | 重复 | P3 | LOG-N01/LOG-N04 同表达式 `Result(true,false,200)` | 合并 |
| `cpp/shell/host_tests/host_test_jm_crypto.cpp:161` | 弱断言 | P3 | 空图→空图恒真 | 删除 |
| `python/android/tools/smoke_test_android.py:371` | 恒真 | P3 | `assert sess.curl_options is not None or True` | 删除 |
| `python/android/tools/host_test_spin_focus.py:291` | 恒真 | P3 | `... hasSelectedText() or True` | 删除 |
| `python/android/tools/host_test_file_dialog.py:388` | 弱断言 | P3 | `isVisible() or text()`（text 非空） | 删 388 留 390 |
| `python/android/tools/host_test_crypto_android.py:93,143,161` | 弱断言/无超时 | P3 | `find_library is not None` 只查函数存在；`subprocess.run` 无 timeout | 实际调用断言；加 timeout |
| `python/android/tools/check_interfaces.py:61-92` | 覆盖缺口 | P3 | 无“解析数>0”守卫；正则失配时打印一致；只比参数个数 | 加非空断言、全 extern 块、restype |
| `python/android/tools/host_test_cache_dir.py:122` | 平台脆弱（已复现） | P3 | 本机 Windows 实跑 `AssertionError`，exit 1 | 双侧 normpath 或平台跳过 |
| `python/android/tools/host_test_sr_proc.py:12` | 脆弱 | P3 | 默认 `/root/jmcomic-build/src` | `__file__` 推导 |
| `python/android/tools/host_test_home_grid.py:59-69` | 重复/脆弱 | P3 | 与 `smoke:647-864` 重复；`visualItemRect` 被 smoke:695-697 判不可靠 | 删除或复用 smoke |
| `python/android/tools/host_test_gpu_layer.py:60-66,114-121` | 低价值 | P3 | 源码字符串禁令 + 常量算术，无真 GPU | 保留为静态审计或删 |
| `cpp/tools/onnx_*.py`（4 个） | 非测试资产 | P3 | 无断言/golden，不属于测试 | 移出测试清单 |
| `cpp/tools/apk_repack.py:177-206` | 重复弱检查 | P3 | `verify()` 空包返回 0；与 `check_ui_apk_16kb.py` 重复 | 复用 16KB 门禁 |
| `tools/run-opencode.ps1:14-15,21-22,74-88` | 非测试/执行链 | P3 | 固定路径；杀光所有 opencode；TIMEOUT/QUOTA 仍 exit 0 | 移出 e2e 目录并修退出码 |
| `cpp/shell/qmlui/core/regression.cpp:35-37` vs `kWatchdogMs=600000`；`tools/regress_matrix.ps1:72` | 其他 | P3 | 注释 180s 实际 600s；进程内 QTimer，runner 无外部超时 | 统一常量；runner 加超时 |
| `qml/Regression.qml:510-525,441-447` | 其他 | P3 | `--gridcheck`/suite 不验隔离；`expectDark:=Theme.dark` 自证 | 抽公共 preflight |
| `regression.h` 支撑函数 | 死代码 | P3 | `simulateAlbumFailedForTest`/`lastQueryForTest`/`TestProxyType.qml:20,58 toastCount` 未用 | 清理 |

---

## 5. 假测试清单与无用测试清单

### 5.1 假测试（判定依据）

| 类别 | 位置 | 判定依据 |
|---|---|---|
| 恒真断言 | `smoke_test_android.py:371`、`host_test_spin_focus.py:291`、`test_qml_viewmodels.cpp:2337`、`test_desktop_window_events.ps1:19-22`、`test_desktop_accessibility_pages.py:190-200`、`test_device_regress.py:58-62` | `or True`、`>= 0`、`Chk $true`、`appbutton_effective=total`、全仓无产出点的 `"QML error"` 正则 |
| 注入即断言（自证） | `TestDetailExtras.qml:20-34`、`Regression.qml:710-724`、`TestApiParityUi.qml:58-76`、`TestStartupHome.qml:90-101`、`test_qml_viewmodels.cpp:1253-1256,2359-2361`、`Regression.qml:1173-1227,1395-1415` | 断言 setter 刚写入的值 / 测试专用 helper 早退 / 测试自己 new 的确认框和计数器 |
| 只验证标识符或文案（源码形状） | `run_api_parity.py:97-99,135-136,139`、`test_desktop_network_advanced.py`、`test_anim_scene_coverage.py`、`test_desktop_motion_a11y.py`、`test_desktop_accessibility_i18n.py` | 字符串存在 ≠ 运行时行为；重构即失效；`run_api_parity.py:70` 已失效 |
| 缺失即通过 / 全失败也算通过 | `E2eCommon.ps1:578-581,741-744`、`run_api_parity.py:178-185`、`test_batch_sr.cpp:240-245`、`test_reader_vm.cpp:785-787`、12 个 PySide6 host test | 缺 exe/模型/依赖/SKIP 后退出 0；`uiP95=-1` 恒不超阈；4 进程全 FAIL 记 PASS |
| 条件性假通过 | `test_sr_vulkan.cpp:217-228`、`TestReaderSr.qml` 的缺模型分支（本机环境不触发） | 缺模型时推理段 SKIP 后退出码仅由此前 `g_fail` 决定；本机 `test_sr_vulkan` 因前置断言失败 exit 1，未复现 |
| 弱到不足以证明 | `test_device_regress.py:581-583`、`test_device_lifecycle.py:911-920,635-702`、`test_device_network_stress.py:70-76`、`test_desktop_lifecycle.ps1:190-203,56-62`、`test_desktop_startup_idle.ps1:92-98`、`TestApiParityUi.qml:18-56`、`Regression.qml:1381-1392` | `FAIL==0 && PASS>0`；旋转/低存储断言与操作前等价；只断言存活或窗口存在；QML 警告只 NOTE |
| 前提不成立（空操作分支） | `test_reader_vm.cpp:539-558`、`test_local_favorites.cpp:562-584`、`TestReaderFullscreen.qml:290-294` | 构造失败条件实际成功，`if(!ok)` 永不进入；无条件 skip |
| 测试数据/正则必然通过 | `Run-Plan.ps1:119,122,128,197,246`、`test_device_grid_layout.py:184` | `pass=\d+` 允许 0；`(OK|UNAVAILABLE)` 二选一；魔法数 28 |
| 条件跳过使断言不执行 | `Regression.qml:1134-1147` | 竞态失败分支转 SKIP 仍 exit 0 |
| 过度隔离/绕过真实路径 | `host_test_download.cpp:426-435` | 手动发出信号/跳过 API 层，真实接线未验证 |

### 5.2 无用 / 过时 / 重复 / 孤立测试（判定依据）

| 位置 | 判定 | 依据 |
|---|---|---|
| `tools/e2e/` 整套（`E2eCommon.ps1`、`Run-Plan.ps1`、`Invoke-Case.ps1`、`Prepare-TestData.ps1`、`gen_testdata.py`） | 过时（测已删目标） | exe 指向已删 `cpp/shell/ui/build/jmcomic_ui.exe`，旧 165 个 CLI flag 在 `qmlui` 不存在；虽加了退役守卫，但 `_p1b_*` 绕过 |
| `tools/e2e/_p1b_E2eCommon.ps1`、`_p1b_Run-Plan.ps1` | 无用 + 风险 | 旧快照，无引用、无守卫、无隔离 |
| `tools/e2e/run-opencode.ps1` | 非测试 | OpenCode CLI 驱动；exit 码不可靠、误杀进程 |
| `tests/desktop/test_hyperv_sleep_wake.ps1` | 无关 | 全程不启动、不检查 JMComic，SKIP 伪 PASS |
| `python/android/tools/host_test_home_grid.py` | 重复 | 与 `smoke_test_android.py:647-864` 重复且使用被 smoke 判不可靠的 `visualItemRect` |
| `test_desktop_anim_scene_coverage.py` + `test_desktop_motion_a11y.py` | 重复 | 约 50 项重复子串；`anim:217` 只检查另一测试文件存在（自证） |
| `test_login_request.cpp:75,86`、`host_test_jm_crypto.cpp:161` | 重复/恒真 | 同表达式重复；空图→空图 |
| `smoke_test_android.py:221-231,1335-1338`、`host_test_spin_focus.py:291`、`host_test_file_dialog.py:388` | 死代码/恒真 | 空循环、被覆盖赋值、`or True`/`or text()` |
| `cpp/tools/onnx_*.py`（4 个） | 非测试 | 无断言无 golden，应归为调试工具 |
| `cpp/tools/c1_w7_manual_check.py`、`c1_w7_regression.sh` | 过时 | 针对当前源码静态上不可重建的 c1shell（`main.cpp:253` 调不存在的 `RunSelfTest`），F5/F6 字符串与源码不符 |
| `python/android/tools/check_pybundle_align.py` | 孤立 | 全仓无任何 sh/ps1/yml 调用 |
| `tests/android/test_shared_net_faults.py` | 孤立 + 脆弱 | 无调用方；只判退出码；Windows 路径硬编码 |

> 注：`tests/desktop/test_desktop_concurrent_instances.ps1` 经实跑 PASS 且隔离配置完整，**不属于无用或过时测试**；它只覆盖“共享配置并发稳定性”，单实例行为需另测。

---

## 6. 建议新增的关键极端场景测试（按优先级）

### P0（先修执行链，否则新增用例不会被运行）

1. 修复并统一 runner：`run_host_tests.sh` 展开全部 19 个目标 + `timeout`；`host_test_jm_api` 增加 `--parse-all` 单入口与 `--live` 守卫；`tests/desktop/run_all.ps1`、`tests/android/run_all.py` 覆盖全部脚本；`--regress` 默认包含 `reader-sr`、`api-parity-ui`。（**CI job 不在本阶段**：项目完工前不开启 CI，完工后再把上述 runner 接入流水线，见 §4.4 记录项。）
2. `JmApi` 双本地域名行为测试：域 A 返回 401、域 B 200 → `/login` 旋转重试成功；`/favorite` 返回 401 不旋转且发 `SessionExpired`；空 `images` 首发→换域名重试一次；`jm3_version` 降级不覆盖；toggle 响应反向→断言第二次回滚 POST 且 `retries=0`；坏密文 envelope/非 JSON/BOM 明文失败不崩。
3. 会话流测试：401 → `MarkExpired` 保留 AVS、`session.ini` 含 `expiredAt`；重启 1200ms 探测成功恢复/失败保持未登录；logout 清 AVS 与签到额度；账号切换不串凭证（对应 `0c1b4ee`）。
4. 下载本地 HTTP E2E：`/chapter` 经真实 `JmApi` 解密接线；页 404 换 CDN；非图片字节落盘失败计数；运行中 `Cancel`；`Fetching` 中 `Pause`；已有 >1KB 但内容损坏文件的续传行为（当前 `download_manager.cpp:576-582` 会信任）；`.jm-download.json` 损坏恢复；同名章节目录消歧。
5. 更新包 E2E：扩展 `update_mock_server.py`，注入 sha 缺失/错误、截断、`status 0`、超时、取消、404、HTML 200、超 `kMaxPackageBytes`；`ParseConfig/IsNewer/VersionWeight/Check` 表驱动。

### P1

6. `NetClient` 运行时故障矩阵（本地服务）：连接拒绝/超时预算均分、重定向 3 次上限、chunked、Content-Length 截断、H3 探针失败回 QNAM、TLS 证书失败不回退、代理路由与节点回归直连。
7. 阅读器：在线章节成功/失败/0 图/大量图；跨章 `autoNextChapter`；换章 generation 作废旧回调（`page_loader.cpp:212,243,268`）；缓存 schema 失效重下；损坏图片占位摘除；复用现有 `pages_long`/`pages_huge` 夹具。
8. 超分：缺模型/后端回退 note（`sr_engine.cpp:2414-2489`）、`persist=false` 临时切换不泄露为永久偏好；`ParseManifest` 非法 JSON/路径穿越；批量取消/重名输出/输出=输入拒绝；`test_batch_sr`/`test_reader_vm`/`test_sr_vulkan` 缺依赖改非 0。
9. QML 真实页面行为：收藏失败回滚 toast、下载失败重试/pauseAll/resumeAll/removeMany（删文件断言）、搜索脏筛选/迟到 token/ok=false、详情乱序 albumId/失败、连点防抖、空数据页（评论/NAS/我的评论）空态。
10. 离线保证：在 `blockNetwork` 后统计出站 socket/DNS（或拦截 QNAM）断言 `--regress` 期间为 0；隔离 preflight 对所有模式生效。
11. 桌面：单实例真实行为（第 2 进程 exit0 + 首实例收到 show + 配置未写坏）、异配置并存、升级中断/只读 config/data、只读目录下启动、WM_CLOSE 退出码 0、resize 实际尺寸与 DPI、长时单进程（下载+翻页+SR 10min）RSS/句柄增量门限。
12. Android：设备脚本统一经 intent extra 走隔离配置（`JM_UI_CONFIG`/`JM_DATA_DIR` 或专用回归开关）；旋转断言方向值变化 + QML 无警告；PSS 首末增量；`am kill`/`send-trim-memory` 恢复；API 34 权限/SAF 拒绝（真机复核后）；arm64 APK 静态门禁；签名证书指纹白名单；版本与 `CMakeLists` 一致性。
13. APK/打包：`targetSdk>=34`、`android:exported`、`allowBackup`、cleartext、versionCode 单调性、测试钩子代码不进发布包。

### P2

14. 解码/加密边界：WebP 截断/有损/alpha/超大/0 尺寸；`Descramble num>height`（`jm_crypto.cpp:238-240`）、灰度 stride；加解密往返属性。
15. 账号 mock 4xx/5xx/换域名/toastr 转义引号/Cookie 合并；测试接入 `JM_WEB_BASE`。
16. 数据/配置：UTF-16 BOM 迁移、迁移中断、`.bak` 也坏、`ImportData` 空目录/半截/部分成功语义、写锁超时丢弃写入。
17. 搜索/分类/详情 error 分支与 total=0；历史落盘。
18. 设备/桌面崩溃检测：退出码/异常码/WER/tombstone/`am_crash` 替代 stderr 关键词。

---

## 7. 建议删除 / 合并 / 参数化

### 删除

- `tools/e2e/_p1b_Run-Plan.ps1`、`tools/e2e/_p1b_E2eCommon.ps1`；整个 `tools/e2e`（归档到 `docs/archive/`）；`run-opencode.ps1` 移出测试目录。
- `tests/desktop/test_hyperv_sleep_wake.ps1`。
- 恒真/重复用例：`host_test_jm_crypto.cpp:161`、`smoke_test_android.py:371,221-231,1335-1338`、`host_test_spin_focus.py:291`、`host_test_file_dialog.py:388`、`test_device_regress.py:60-61`、`test_qml_viewmodels.cpp:2337`、`test_login_request.cpp:86`。
- `run_api_parity.py` 中与 C++ 行为断言重复的静态项（68/76-84 中重复项、93、114-118、132-134），`:70` 已失效必须删。
- `cpp/tools/onnx_*.py` 从测试清单移出（保留为调试工具）。

### 合并 / 改写

- 合并 `test_anim_scene_coverage.py` + `test_desktop_motion_a11y.py`（删自证项，其余行为化）。
- `host_test_home_grid.py` 并入 `smoke_test_android.py` 或删除。
- `test_device_network_stress.py` 的有效部分并入 lifecycle；`test_shared_net_faults.py` 并入宿主测试 runner。
- `test_api_parity` 的静态检查改为“每条门禁必须对应一个行为/QML 断言”。
- 三处 `find_adb`、APK 选包、logcat 清理抽公共模块。
- `c1_w7_manual_check.py`/`c1_w7_regression.sh` 修正或随 c1shell 退役。
- `E2eCommon.ps1` 若保留，先修 `:52,499` 编码吞行并强制配置隔离。

### 参数化

- Qt/MinGW 路径（`run-sr-vulkan-test.ps1:30-31`、`regress_matrix.ps1:17,21`、lifecycle/upgrade/startup_idle/comic_grid、`run_api_parity.py:37-40`）→ `QTDIR`/参数探测。
- `test_apk_static.py` 的 ABI / minSdk / targetSdk / 包名从 CMake 或参数读取。
- `test_device_grid_layout.py:184` 期望检查数由套件常量导出。
- `test_local_favorites.cpp` FAV-E08（2000 本逐次全量保存）降为 200 本或批量 API。
- `TestReaderFullscreen` FS-05/05b 与 FS-02/04 参数化；`test_qml_viewmodels` SRCH 合法/脏值参数化。

---

## 8. 改进手段（超越“覆盖率数字”的有效性建设）

1. **变异测试（优先用于核心纯逻辑）**
   - 对 `jm_api.cpp` 的 `Unwrap`/`IsLineFailure`/`NormalizeId`/`CompareVersions`、`jm_crypto.cpp`、`data_migrator.cpp`、`download_manager.cpp` 的状态/路径函数做源码变异（LLVM `mull` 或简单条件翻转/常量替换脚本），要求现有测试能杀掉变异体。恒真/静态断言会在此暴露。
   - Python 检查脚本可用 `mutmut`。

2. **故障注入**
   - 扩展现有本地 `QTcpServer` mock（`host_test_net_client`/`host_test_update`/`host_test_account` 骨架）为可配置故障表：超时、截断 body、HTML 200、坏 JSON、BOM、401 envelope、500、慢响应、重定向环。
   - 复用 `JM_H3_FAIL_INJECT` 思路；QML 动画用 `finished` 信号/注入时钟替代 sleep 采样。

3. **契约测试**
   - 为 `/login`、`/album`、`/chapter`、`/favorite`、`/forum`、`/setting` 建立离线 golden 响应（含异常 envelope），解析输出做字段级契约断言。
   - C++ `qmlui` viewmodel ↔ QML 属性、Java `SafService` ↔ Python bridge、`models.txt` ↔ `ModelNames` ↔ 磁盘模型做双向清单契约。

4. **属性测试**（`hypothesis` / 自写生成器）
   - `CompareVersions`/`VersionWeight` 的反对称与传递性；
   - `SafeName`/路径模板的无穿越、幂等、长度上限；
   - scramble/descramble 往返；
   - zip 导入“失败即完整回滚”不变量；
   - URL 构建参数编码。

5. **门禁语义改造**
   - 统一 PASS/FAIL/SKIP/ENV 四态退出码（SKIP 不得为绿，或门禁显式要求 `SKIP<=K` 且 `PASS>=基线`）；
   - runner 解析汇总行而非只看 exit code；缺依赖/缺 exe 返回 ENV=2；
   - 门禁分层为"快门禁（纯逻辑宿主测试）"与"慢门禁（设备/桌面）"，本阶段由本地脚本按此分层执行；**完工后**再交由 CI 分层运行并记录 flaky 率（当前不开启 CI）。

6. **测试隔离基线**
   - 像 `Regression::UseIsolatedConfig` 一样给所有桌面/设备脚本强制唯一 `JM_UI_CONFIG`/`JM_DATA_DIR`/`JM_CACHE_DIR`，并断言隔离生效；
   - `--regress` 增加出站请求计数断言。

7. **选择性分支覆盖**
   - 用 `llvm-cov`/`gcov` 对 `jm_api.cpp`、`download_manager.cpp`、`session.cpp`、`data_migrator.cpp`、`net_client.cpp` 出分支覆盖报告，仅用于定位未测分支并映射到矩阵，不把百分比当结论。

8. **报告自动化**
   - 测试报告由 runner 输出生成，杜绝 `PASS 108`/`23/23`/`suite PASS` 这类手写数字漂移。

---

## 9. 复核记录与仍不确定事项（2026-12-15）

### 9.1 本次复核实际执行的检查

| 检查 | 实测结果 |
|---|---|
| `run_host_tests.sh:64` 参数解析复现 | `run_one` 首参为 `host_test_qml_corenrun_one`，其余同样带 `nrun_one` 后缀；五项均不执行 |
| `host_test_jm_api` 坏参数（模拟 runner） | 请求真实 `/setting` 与 `/search`，搜索词 `--parse-albumnrun_one` 返回 80 条结果，`ALL PASS`，exit 0 |
| `host_test_jm_api` 五个正确离线模式 | login/album/favorites/items/comments 全部 `ALL PASS`，exit 0 |
| `host_test_api_parity.exe` 离线 | `PASS 64 / FAIL 0`，`ALL PASS` |
| `run_api_parity.static_checks()` | 23 项中 1 项失败（`FetchSetting`）；返回 1 |
| `run_qml_suite()` 缺失 exe 模拟 | 打印“跳过 QML 套件”，返回 0 |
| `test_desktop_security_scan.py` | `RESULT: FAIL (files=183, hits=8, allowed=4)`，exit 1 |
| `test_desktop_concurrent_instances.ps1` | 两个实例同时存活，隔离配置无损坏，`[RESULT] PASS`，exit 0 |
| `jmcomic_qml.exe --regress-suite api-parity-ui` | `PASS 15 / FAIL 0 / SKIP 0` |
| `jmcomic_qml.exe --regress-suite reader-sr` | `PASS 28 / FAIL 0 / SKIP 0` |
| 桌面默认回归日志 `build_logs/regress_latest.log` | `PASS 625 / FAIL 0 / SKIP 5`，不含 `APU-*`/`SR-*` |
| `test_sr_vulkan.exe` | 缺模型目录：`PASS 5 FAIL 3 SKIP 1`，exit 1（VK-02~04 先失败） |
| `test_batch_sr.exe` | 缺 ORT 的 SKIP 后 `PASS 37 / FAIL 0`，exit 0 |
| `test_reader_vm.exe` | 缺 ORT 的 SKIP 后 `PASS 196 / FAIL 0`，exit 0 |
| `python/android/tools/host_test_crypto_android.py`（pycryptodome 4.7.0） | `-OO` 后端为 cffi，期望 ctypes 失败，exit 1 |
| `host_test_app_state.py` / `host_test_tap_gate.py`（无 PySide6） | 打印 SKIP，exit 0 |
| `host_test_read_mode.py` / `vfs` / `text_select` / `saf_bridge` | 全部通过，exit 0 |
| `host_test_cache_dir.py`（Windows） | `:122` AssertionError，exit 1 |
| `check_interfaces.py` | 22 声明 / 22 定义 / 21 绑定，exit 0 |
| `test_apk_static.py`（默认选包） | 选中 `JMComic-Qt-1.01-x86_64-nomodels-wsa.apk`，`SUMMARY: PASS (19/19)` |
| `apksigner verify --print-certs`（该 APK） | `CN=Android Debug`；与 `test_apk_static.py:626` 的 DN 正则不匹配，门禁日志 `cert=unknown` |
| 桌面静态门禁 | network_advanced 16/16、anim 84/84、motion 73/73、a11y pages 4/4、i18n 11/11、startup_wiring PASS |

复核未修改被跟踪文件；`git status --short -- tests cpp/shell/host_tests cpp/shell/qmlui python/android/tools tools/e2e` 无输出。

> **2026-12-15 补充（CI 降级）**：按项目决策，**项目未彻底完工前不开启 CI**。因此"全局执行链（CI）"一条已由 §4.1 P0 移至 §4.4 P3 记录项，本轮 P0 处置范围为 11 条；同时 §9.2 第 1 条（GitHub Actions 实际红绿）随之失去整改意义——本阶段不查询远端运行记录，待完工恢复 CI 后再验证。逐条复核见 `docs/test_architecture_audit_review_2026-12-15.md`。

### 9.2 仍证据不足、不能升级为确定结论的事项

1. GitHub Actions 的实际红绿：未查询远端运行记录；仅证明本机 pycryptodome 4.7.0 下单测失败。
2. Android 权限脚本在目标设备上的实际退出码：无 adb 设备；已撤回“恒 exit 2”的确定性说法。
3. `DEVICE_STORAGE_LOW` 广播是否必被系统拒绝：未实机验证；只确认脚本忽略广播结果、断言与广播前等价。
4. 旋转、PSS/FD、低内存等设备测试的实际运行表现：未实机复跑；只作代码级弱断言判断。
5. `test_qml_viewmodels` 是否真实发出账号注册/找回请求：代码路径指向真实域名，但为避免账号相关写操作未运行该二进制。
6. QML 回归期间 DoH/ECH 的实际流量大小：调用链已核实（`Load→SyncDohClient→Resolve→FetchEchConfig`），但未抓包量化。
7. c1shell 是否绝对无法重建：当前源码静态不匹配，未尝试完整构建。
8. 桌面 lifecycle/upgrade 完整套件当前是否通过：未启动整套 GUI；只确认 `run_all.ps1` 第一步已失败。

### 9.3 H 批实机/复测结果（2026-12-16 回填；对应 §9.2 待定事项）

- **H-01** 完成：五组 `--parse-login/album/favorites/items/comments` 全部通过（PASS 15/11/8/20/35，rc=0），输出含 `[offline]`；`--parse-all` 总计 `PASS 89 / FAIL 0 / SKIP 0`。
- **H-02** 完成：死代理环境下 `host_test_jm_api --bogus` rc=2，仅打印用法/退出码说明，无任何网络请求（旧版真网搜索假绿已由 A-02 根治，不再 exit 0）。
- **H-03** 完成：`--regress-suite api-parity-ui` `PASS 30 / FAIL 0 / SKIP 0`；`reader-sr` `PASS 32 / FAIL 0 / SKIP 0`；两者 `outbound=0`，rc=0。
- **H-04** 完成：完整模型/着色器/ORT 环境 `test_sr_vulkan.exe` `PASS 126 / FAIL 0 / SKIP 0`；VK-00~VK-15 全部实跑通过（VK-02~04 在有模型环境正常通过，不再是缺模型失败）。
- **H-05** 完成：`test_qml_viewmodels.exe` 隔离后离线运行 `PASS 824 / FAIL 0 / SKIP 0`（账号基址 `http://127.0.0.1:1` + `JM_REGRESS_OFFLINE=1`，无真实域名请求）。
- **H-06** 完成（已修复）：`requirements_android_ci.txt`（`python/src/` 与 `python/android/app_src/` 两份）按 APK p4a recipe 实际版本钉 `pycryptodome==3.23.0`（`buildozer_full.log`：v3.23.0；4.7+ 新增预编译 cffi 声明会破坏 `-OO→ctypes` 机制断言）。实跑 `host_test_crypto_android.py`：`PASS 3 / FAIL 0 / SKIP 1`、rc=3（ENV）：`-OO -> backend=ctypes` 通过；`-O -> backend=ctypes` 因 pycryptodome 3.x 在 Windows Python≥3.12 主动禁用 cffi（`_raw_api.py` 平台守卫）记为平台 SKIP，Linux CI 仍严格断言 `-O→cffi`。Python 宿主矩阵由 `PASS 6 / FAIL 1 / SKIP 21` 变为 `PASS 6 / FAIL 0 / SKIP 22`（无 FAIL）。
- **H-07** 完成（WSA：Android 17 / API 37 / x86_64 / 3072x1920@320dpi / root）：
  - 使用当前工作区重建 `cpp/dist/JMComic-Qt-1.01-x86_64-nomodels.apk`（sha256 `2d341291f70c7bf88af7f7de6c4f0b9c1d76e5f9e7dbc2bcf90dc39eebeef5ec`，16KB 对齐/ECH/ORT 门禁全过）安装到 WSA；
  - `test_device_regress.py`：**PASS 824 / FAIL 0 / SKIP 10**，rc=0（15 个核心套件标记齐全、汇总与 `regress-result.log` 一致、无 FATAL/Fatal signal/ANR；`reader-fullscreen`/`reader-sr` 显式 SKIP）；
  - `test_device_grid_layout.py`：**PASS 54 / FAIL 0 / SKIP 0**（49 条 `[GRID]` = 7 宽度 × 7 断言）；
  - `test_device_lifecycle.py --cycles 3`：**PASS 82 / FAIL 0**（旋转 0°→90°→0° 实测 `ROTATION_0/ROTATION_90`、PSS 首末 115.03MB→108.94MB delta=-6.08MB、强杀恢复、隔离、崩溃/QML 警告扫描全过）；
  - `test_device_permissions.py`：默认 **ENV exit 2**（API 37 新装包 READ/WRITE 存储权限未授予，无可撤销权限）；先 `pm grant` 两个存储权限后 **PASS 5 / skips 0**（撤销→`am start -W` Status ok→RESUMED→无崩溃/无 QML 警告并恢复原值）；API 34 权限语义仍建议 API 34 实机复核；
  - `test_device_network_stress.py`：**AVD（Pixel_9a，Android 17/API 37，16KB 页镜像）PASS checks=14**：网络降级（gprs/gsm，min latency>0）下回归 `PASS 819 / FAIL 0 / SKIP 10`，8 并发 `am start` 全成功且 RESUMED，低存储广播（userdebug `adb root` 后发送 `DEVICE_STORAGE_LOW/OK`，rc=0 Broadcast completed）通过，网络/广播/进程恢复校验 `minLatency=0`；WSA 上为 ENV（无 `adb emu`）。AVD 上额外修复：崩溃扫描仅统计应用进程的 `Fatal signal`（16KB 镜像 `android.hardwar` HAL 自身崩溃为已知噪音）、DLQ 下载失败夹具模式（`SetSuppressNetworkChapterForTest` 丢弃真实 ChapterReady 防 Connection refused 竞态）与受保护广播前自动 `adb root`；
  - `test_shared_net_faults.py`（宿主侧）：47/0/0。
  - 备注：WSA 上整改前旧 APK 基线为 `PASS 591 / FAIL 0 / SKIP 7`；新 APK 暴露并修复了 D-09/DEQ-01 详情夹具与真实死端口请求的跨平台时序竞态（新增夹具模式 `Detail.openForFixtureTest` / `suppressNetworkAlbumReadyForTest`，投递仍走 `ParseAlbumPayload → AlbumReady → HandleAlbumReady`）；WSA 重装后外部目录归属旧 UID，需 root `chown -R 10113:1078 /sdcard/Android/data/org.jmcomic.ui`（测试环境操作，非产品改动）。
- **H-08** 完成：`--regress --size 1280x800` 期间轮询进程 TCP 64 次采样，`non_loopback_tcp=0`；输出 `outbound=0`（DoH/ECH HTTP=0 · 系统 DNS=0 · 代理对外返回=0），日志无真实域名/`doh`/`h3 handshake`/`ech=`；exit 0。
- **H-09** 完成（确认不可重建）：Qt android_x86_64 工具链构建 `c1shell` 失败于 `reader.cpp:28: 'QtConcurrent' file not found` 与 `main.cpp:253: no member named 'RunSelfTest' in 'ReaderView'`（桌面 CMake 构建另缺 `android/log.h` 与 Qt6::Concurrent）；c1shell 已按 B-09 退役。
- **H-10** 完成：隔离配置实跑桌面 `lifecycle` **PASS 158 / FAIL 0**、`upgrade` **PASS 68 / FAIL 0**（`run_all.ps1` 整套）；`disk_quota`（需管理员）与 `multimonitor`（需 ≥2 屏）本机仍 ENV。

