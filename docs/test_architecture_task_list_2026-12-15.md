# JMComic-qt 测试体系整改任务清单（2026-12-15）

> **执行状态（2026-12-15 晚）**：A–F 批 52 项已全部落地并完成整合验证，H 批 10 项已于 2026-12-16 在本机/WSA 复测并回填（见 §2 H 批末尾），验收证据、遗留项（G 批待完工）与顺手修复的产品缺陷见 [test_architecture_remediation_report_2026-12-15.md](test_architecture_remediation_report_2026-12-15.md)；由 runner 汇总行生成的当前测试状态见 [test_status_2026-12-15.md](test_status_2026-12-15.md)；历史缺陷→用例映射见 [test_defect_traceability_2026-12-15.md](test_defect_traceability_2026-12-15.md)。

> **来源**：整合 `docs/test_architecture_audit_2026-12-15.md`（审查报告）与 `docs/test_architecture_audit_review_2026-12-15.md`（逐条复核）两份文档，去重、剔除复核确认不成立的子结论、采用复核修正后的文件路径与行号，重排为可执行任务。
> **基线**：分支 `feat/qml-ui-rewrite`，HEAD `40d1adc`。行号以该基线为准；落地时若发现偏移，以函数名/用例名定位并在本文档回填。
> **项目决策（2026-12-15）**：**项目未彻底完工前不开启 CI**。所有 CI 相关任务统一放入 **G 批（完工阶段）**，本阶段不执行。
> **本阶段直接后果**：没有自动化兜底，`run_host_tests.sh`、`tools/regress_matrix.ps1`、`tests/desktop/run_all.ps1`、`tests/android/run_all.py`、`tests/api_parity/run_api_parity.py` 必须**人工全量执行**。

---

## 0. 使用口径

| 项 | 口径 |
|---|---|
| 任务 ID | `A-xx` 执行链 / `B-xx` 假测试与弱断言 / `C-xx` 隔离与安全 / `D-xx` 业务异常路径补测 / `E-xx` 构建与参数化 / `F-xx` 文档与报告 / `G-xx` 完工阶段 CI / `H-xx` 需实机验证 |
| 级别 | 复核后的建议级别（P0/P1/P2/P3），已含降级/升级结论 |
| 验收标准 | 必须可观察、可复跑；禁止用"字符串存在""文件存在"充当验收 |
| 来源 | 审查报告 `§x` / 复核文档结论 ID（P0-xx、P1-xx、P2-xx、P3-xx、G-xx、M-xx、漏报#n） |
| 已剔除项 | 见 §3，复核判定不成立的子结论**不生成任务** |
| 路径 | 见 §4，采用复核修正后的真实路径（含本次新发现 4 处） |

---

## 1. 总览

| 批次 | 主题 | 任务数 | 最高级别 | 是否本阶段执行 |
|---|---|---|---|---|
| A | 执行链与门禁语义 | 11 | P0 | 是 |
| B | 假测试 / 自证 / 恒真 / 弱断言 | 10 | P0 | 是 |
| C | 隔离与安全基线 | 6 | P0 | 是 |
| D | 核心业务异常路径补测（行为级） | 12 | P0 | 是 |
| E | 构建、夹具与参数化 | 10 | P2 | 是 |
| F | 文档、报告自动化与自述修正 | 3 | P2 | 是 |
| G | 完工阶段：CI 接入 | 4 | P0（届时） | **否（完工后）** |
| H | 需实机验证的前置项 | 10 | — | 条件满足即做 |

**建议执行顺序**：A → C-01/C-03 → B → D → E → F；G 待完工；H 随对应批次穿插。

---

## 2. 任务明细

### A 批：执行链与门禁语义（先修，否则新增用例不会被运行）

| ID | 任务 | 依据（文件:行号） | 验收标准 | 级别 | 来源 |
|---|---|---|---|---|---|
| A-01 | 修复 `run_host_tests.sh:64` 字面 `\n`：拆成多行，逐项加 `timeout` | `cpp/shell/host_tests/run_host_tests.sh:64`（Git Bash 实测分词为 1 次调用、首参 `host_test_qml_corenrun_one`） | `host_test_qml_core/update/account/sr_nas/download` 五个目标实际执行；脚本中不再出现 `nrun_one`；每项有超时 | P0 | P0-01 |
| A-02 | 修复 `run_host_tests.sh:67` 字面 `\n`；`host_test_jm_api` 增加 `--parse-all` 单入口，真网模式必须 `--live` 显式开启 | `run_host_tests.sh:67`；`cpp/shell/host_tests/host_test_jm_api.cpp:386-397`（未匹配即落 `:397-431` 真网搜索）、`:422`、`:426` | 无 `--live` 时不发任何真网请求（缺参数直接非 0 退出并提示）；runner 断言离线输出标记；`--parse-*` 五组仍全通过 | P0 | P0-02、P1-04 |
| A-03 | `run_host_tests.sh` 补齐 9 个未列入的 CMake 目标 | `cpp/shell/host_tests/CMakeLists.txt`（19 个 `add_executable`）vs `run_host_tests.sh:60-67`（10 个）；差集：`host_test_api_parity`、`host_test_config_lock`、`test_category_api_parse`、`test_login_request`、`test_local_favorites`、`test_qml_viewmodels`、`test_reader_vm`、`test_batch_sr`、`test_sr_vulkan` | 脚本覆盖 19/19；`test_sr_vulkan` 纳入或由独立 ps1 承接并支持 SKIP 退出码 | P1 | P2-02 |
| A-04 | 统一四态退出码：SKIP / 缺依赖 / 缺 exe **不得 exit 0** | `cpp/shell/host_tests/test_batch_sr.cpp:240-245,316-317`（实跑 SKIP 后 `PASS 37 / FAIL 0` exit 0）；`test_reader_vm.cpp:781-787,951-952`；`test_sr_vulkan.cpp:220-221,226-227`；`tests/api_parity/run_api_parity.py:179-182,197`；`cpp/shell/qmlui/core/regression.cpp:616-625`；`python/android/tools/host_test_*.py` 12 个（`app_state:28-30` 等） | 缺 ORT/缺模型/缺 exe/缺 PySide6 时返回独立 ENV 码（建议 3），汇总行含 SKIP 计数；runner 解析汇总行要求 `PASS>=基线` 且 `SKIP<=K` | P0 | P1-01、P1-02、P2-01、P0-06、P1-14、P1-35、P0-08 |
| A-05 | `run_api_parity.py` 退出码语义修正（不得复用 2） | `tests/api_parity/run_api_parity.py:179-182,197,206-210`；`cpp/shell/qmlui/main.cpp:384-393`（Regression 加载失败/驱动创建失败已 `return 2`） | 缺 exe → 独立退出码（3）或 `--allow-skip-qml` 显式放行；加载失败仍为 2 但汇总标注"失败"而非"环境不足" | P0 | P0-06、漏报#4 |
| A-06 | `tools/regress_matrix.ps1` 解析汇总行 + 外部超时；统一看门狗常量 | `tools/regress_matrix.ps1:71-74`；`cpp/shell/qmlui/core/regression.cpp:35-37`（注释 180s vs `kWatchdogMs=600000`） | 全 SKIP / 0 断言判 FAIL；单次运行有外部超时（建议 900s）；注释与常量一致 | P1 | P1-14、P3-21 |
| A-07 | `--regress` 默认纳入 `reader-sr`、`api-parity-ui` | `cpp/shell/qmlui/qml/Regression.qml:544,1602-1628`（默认 15 个）vs `buildSuite:320-359`（17 个）；`build_logs/regress_latest.log` 无 `APU-*`/`SR-*` | 默认 `--regress` 汇总含 `APU-*`/`SR-*` 断言；本地 runner 增加"套件清单 == `qml/regress` 文件集合"校验 | P0 | P0-11 |
| A-08 | `--regress-suite` 帮助文本补 `api-parity-ui` | `cpp/shell/qmlui/main.cpp:156-163`（只列 16 个 id）vs `Regression.qml:357`（17 个） | 帮助文本与 `buildSuite` 支持的 id 集合一致 | P2 | 漏报#13 |
| A-09 | `tests/desktop/run_all.ps1` 补齐 11 个未接入脚本 + 单步超时 | `tests/desktop/run_all.ps1:5-21`；`tests/desktop` 共 18 个文件（含 run_all），差集 11 个（network_advanced、accessibility_pages、accessibility_i18n、packaging、anim_scene_coverage、motion_a11y、concurrent_instances、multimonitor、disk_quota、window_events、hyperv_sleep_wake） | run_all 覆盖全部脚本或拆分为命名子集；每步有超时；security scan 失败后不再继续拉起整套 GUI（或显式标注） | P1 | P1-23、漏报#20 |
| A-10 | `tests/android/run_all.py`：grid/lifecycle 也传 `--apk`；regress 非 0 即停；捕获 `TimeoutExpired`；实现或删除 `--require-device` 文档 | `tests/android/run_all.py:96-110`（仅 regress 带 `--apk`）、`:7`（docstring）、`:48-57`（无超时捕获）；`test_device_grid_layout.py:141`、`test_device_lifecycle.py:1027-1031` 支持 `--apk` | 三个设备脚本用同一 APK；regress 失败即停；超时被捕获并归类 | P1 | P1-30、P3-03 |
| A-11 | `python/android/tools` 统一矩阵 runner（覆盖 26 个 host test）；`wsl_run_host_test.sh` 补 `exit $?` | `.github/workflows/android.yml:65-79`（5 道门）；`python/android/tools/wsl_run_host_test.sh:21-22`（执行后只 echo，恒 0）；`python/android/tools/wsl_run_smoke.sh:71-100`（已覆盖 12 个） | 26 个 host test 均有本地 runner 且退出码聚合；sr_qnn 失败不再返回 0 | P1 | P1-36、漏报#12 |

### B 批：假测试 / 自证 / 恒真 / 弱断言

| ID | 任务 | 依据（文件:行号） | 验收标准 | 级别 | 来源 |
|---|---|---|---|---|---|
| B-01 | 删除 `run_api_parity.py:70` 失效静态项（`FetchSetting` 已迁至 `vm_app.cpp:29`），改行为断言或由 `TestStartupHome` 承担；修 `jm_crypto.h:25` 过期注释 | `tests/api_parity/run_api_parity.py:70-71`（实跑 23 项 1 失败）；`cpp/shell/qmlui/main.cpp:286-291`；`cpp/shell/qmlui/core/vm_app.cpp:29`；`cpp/shell/jm_crypto.h:25` | `static_checks()` 不再因重构必然失败；过期注释与实现一致 | P0 | P0-05 |
| B-02 | `run_api_parity.py` 静态项瘦身与去格式绑定 | `tests/api_parity/run_api_parity.py:76-77`（`count("512 * 1024, true,\n                0);")` 写死 16 空格缩进）、`:93-94`（`"Accept-Language"` 唯一命中 `jm_crypto.h:39` 注释）、`:139`（`'liked' in vm_detail.h` 注释即可满足） | 删除与 `host_test_api_parity.cpp` 行为断言重复的约 9-10 项；保留项改为 AST/正则容错，不依赖缩进与注释 | P3 | P3-01 |
| B-03 | QML 回归中的自证/恒真断言改为真实行为断言 | `cpp/shell/qmlui/qml/regress/TestDetailExtras.qml:20-34`（`simulateAlbumExtrasForTest` 自证，`vm_detail.cpp:207-216` 为纯 setter）；`qml/Regression.qml:710-724`（`simulateNodesFinishedForTest` 早退，产品同构守卫在 `vm_proxy.cpp:72-82`）；`qml/regress/TestApiParityUi.qml:58-76` + `core/regression.cpp:206-227`（直写 UserState / 直发信号，`vm_app.cpp:103-107` 的 `ok=false` 分支全仓无调用）；`qml/regress/TestStartupHome.qml:90-101`（`startupWarmupQueued` 恒真，`Main.qml:125` 已 callLater，`main.cpp:291` regress 下关闭预热）；`qml/Regression.qml:1173-1227`（自建 ConfirmDialog + 自增计数）；`qml/Regression.qml:1381-1415`（空白输入只查 query，未用 `takeApiLogs`/`apiIdle`） | 详情扩展走 `HandleAlbumReady` JSON 夹具；节点取消走真实 `NodeTester` 信号；收藏夹走真实 Unwrap 并断言 `session.ini`、补 `ok=false`；启动预热断言请求队列顺序；危险动作用真实页面确认框；空白输入断言"无新请求" | P1 | P1-09、P1-10、P1-11、P1-12、P1-13、P2-16、P2-17 |
| B-04 | C++ 宿主测试中的自证/恒真/死分支修复 | `cpp/shell/host_tests/test_qml_viewmodels.cpp:1253-1256`（`beginSearchForTest` 复刻 `vm_search.cpp:81-82`）、`:2359-2361`（`simulateAlbumExtrasForTest`，`vm_detail.cpp:207-216`）、`:2337`（`cacheFiles() >= 0` 恒真）、`:342-350`（第二次 `loadTree()` 只判 `treeLoading`）、`:501-542`（标题与实际断言不符）、`:325` + `:1074-1229` + `:2087-2089`（`qunsetenv("JM_WEB_BASE")` + 账号默认真实域名 + 300ms 事件循环 → **必然真实出网**，`jm_account.cpp:17-23,39`）；`test_reader_vm.cpp:539-558`（`SetRoot` 死分支，`cpp/shell/ui/download_manager.cpp:195-196`）；`test_local_favorites.cpp:562-584`（`JM_DATA_DIR` 回退，`cpp/shell/ui/app_paths.cpp:127-132`；`:134` 已开 Qt test mode） | 搜索/详情走真实 `search()`+`SearchReady`/`HandleAlbumReady`；账号用例初始化后 `SetBases({"127.0.0.1:1"})`；下载根用同名文件/只读占位使写入真失败（用例名 RDR-E16 同步修正）；收藏夹令 JSON 路径被目录占位使 `QSaveFile` 真失败；删除 `>= 0` 类恒真断言 | P1 | P1-03、P1-06、P1-07、P1-08、P2-05 |
| B-05 | 桌面"静态冒充行为"脚本改造 | `tests/desktop/test_desktop_network_advanced.py:154-166`（`is_file()+size>0`，证据串恒为 `f"{rel}:1"`，与 `:4` docstring 自相矛盾）、`:169-201`、`:218-228`、`:325-378`、`:209`；`test_desktop_anim_scene_coverage.py`（84 项）+ `test_desktop_motion_a11y.py`（73 项，68 项重复）、`anim:217-218` 自证；`test_desktop_accessibility_i18n.py:12-41`（qsTr 839 / ts `<message>` 411 / unfinished 0，`:15 acc>0` 恒真）；`test_desktop_accessibility_pages.py:190-200`（`appbutton_effective = total` 恒真）；`test_startup_wiring.py:59-61`（任一行含 `initialItem:` 即过）、`:102-118` 自证 | network_advanced 改为本地死端口/假服务运行时门禁；anim+motion 合并为一套并删除自证项；i18n 断言 ts 覆盖率与运行时切换；a11y 逐块断言、TextField 缺失计 FAIL；startup_wiring 解析 `initialItem` 目标 | P1 | P1-19、P1-21、P2-26、P2-27、P2-28、漏报#17、#18 |
| B-06 | 桌面生命周期/升级套件从"只验存活"改为行为断言 | `tests/desktop/test_desktop_lifecycle.ps1:190-203`（优雅停止用 TerminateProcess，不查 ExitCode）、`:534-553`（resize 未断言客户区尺寸）、`:575-578`（DPI 无断言）、`:425-450`（每轮单次采样、case4 无崩溃扫描）、`:56-62`（崩溃检测仅 5 个 stderr 子串）、`:345`（空断言）、`:247-253,477-484`（仅 case5 隔离）；`test_desktop_upgrade.ps1:218-305`（stderr 不扫描）、`:308-335`（`Stop-JmApp` 不判失败）、`:635-638`（case5 只 INFO）、`:12-13` vs `:480-481`（文档与夹具不符）；`test_desktop_startup_idle.ps1:92-98`（QML 警告只 NOTE） | 关闭走 WM_CLOSE 并断言 `ExitCode=0`；resize 断言实际尺寸、DPI 断言 `devicePixelRatio`；单进程长时采样；崩溃检测改退出码/异常码/WER；upgrade 断言 `.corrupt-*` 存在且字节等于原文件、`ui.ini` 重建、stderr 无 QML 错误；QML 警告白名单外计 FAIL | P1 | P1-15、P1-16、P1-17、P1-18、P1-22、P2-20 |
| B-07 | 桌面窗口/多屏/磁盘/打包脚本修正 | `tests/desktop/test_desktop_window_events.ps1:12-16`（else 分支 `PostMessage($h=0)` 无效）、`:19-22`（恒真 Chk、sleep 恒 SKIP）；`test_desktop_multimonitor.ps1:4`（`<2` 屏 SKIP exit 0）、`:15-20`；`test_desktop_disk_quota.ps1:4-8,33-35`（管理员门 exit 2、两个 Chk 之间无等待）；`test_desktop_packaging.py:33,39,46-51`（相对 CWD、硬编码 Qt、签名只 print、依赖外部 PowerShell） | 兜底分支有效或删除；多屏用 `GetWindowRect`/`MonitorFromWindow` 校验、缺环境 exit 2；磁盘场景补等待与降级断言；打包参数化并验证部署目录 + 启动冒烟 | P2 | P2-21、P2-22、P2-23、P2-25 |
| B-08 | 设备侧弱断言（无设备时先做代码修正，真机复核后验收） | `tests/android/test_device_regress.py:581-583`（仅 `fail==0 && pass>0`）、`:58-62`（`"QML error"` 全仓无产出点；漏 native `Fatal signal` 与 ANR）、`:706`（`sleep(0.5)`）、`:773-778`（finally 重抓 logcat 不参与判定）；`test_device_lifecycle.py:911-920`（旋转未断言方向/Activity 重建）、`:635-702`（PSS 无增量）、`:396-400`（非 regress 走真实网络与数据目录）；`test_device_network_stress.py:70-76`（广播返回值被忽略）、`:36-37`（无 `ro.kernel.qemu` 守卫）、`:77-79`；`test_device_grid_layout.py:184`（阈值 28 vs 实际 35）、`:56-70`；`test_device_permissions.py:48-70`（硬编码 QtActivity、全文子串、无 `logcat -c`）、`:27`；`test_shared_net_faults.py:20-24`（cfg 硬编码）、`:33` | 断言 `PASS>=基线`、`SKIP<=K`、核心套件清单；补 `Fatal signal`/ANR 并让收尾日志参与判定；旋转断言方向值 + 无 QML 警告；PSS 首末增量；设备脚本统一走 intent extra 隔离；grid 期望数由套件常量导出；广播结果校验、模拟器守卫、trap 恢复 | P1 | P0-08（降 P1）、P1-33、P1-34、P2-30、P2-31、P2-32、P2-33、P2-39 |
| B-09 | 无用 / 过时 / 孤立测试处置 | `tools/e2e/_p1b_Run-Plan.ps1:15`、`tools/e2e/_p1b_E2eCommon.ps1:6-7`（无退役守卫、全目录无 `JM_UI_CONFIG/JM_DATA_DIR/JM_CACHE_DIR`）；`tools/e2e/E2eCommon.ps1:7`（指向僵尸 exe `cpp/shell/ui/build/jmcomic_ui.exe`，`.gitignore:194`）、`:52,499`（编码吞行，`_p1b_E2eCommon.ps1:44-46` 为未损坏基线）；`tests/desktop/test_hyperv_sleep_wake.ps1:13-16,29-33,55-61`；`cpp/tools/c1_w7_manual_check.py:453`（`startswith("zoom")` vs `cpp/shell/reader.cpp:1209,1281` 的 `缩放 %1%`）、`:495`（`two-page on` 源码无此串，`reader.cpp:1311` 为 `read-mode`）、`:547-556`、`:685-686`；`cpp/tools/c1_w7_regression.sh:121-128,196,209,254-268,316-317` + `cpp/shell/main.cpp:253`（调不存在的 `RunSelfTest`，`reader.h:186-191`）；`cpp/tools/onnx_*.py`（4 个，0 断言）；`python/android/tools/host_test_home_grid.py:59-69`（与 `smoke_test_android.py:647-708` 重叠）；`tools/e2e/run-opencode.ps1`（全文件无 exit）；`cpp/tools/account_mock_server.py:46,67-69,95`；`cpp/tools/update_mock_server.py:28-35` | 删除两份 `_p1b_*`；`tools/e2e` 归档（若保留先修编码并强制隔离）；删除 hyperv 脚本；c1_w7 修正字符串或随 c1shell 退役；onnx 工具移出测试清单；home_grid 合并或删除；run-opencode 移出测试目录并修退出码；mock server 支持故障注入 | P0 | P0-09、P0-10、P1-27、P1-28、P2-24、P2-34、P2-35、P3-16、P3-18、P3-20 |
| B-10 | 恒真 / 重复 / 死代码批量清理（低风险） | `cpp/shell/host_tests/host_test_jm_crypto.cpp:161`；`test_login_request.cpp:74-75,85-86`；`python/android/tools/smoke_test_android.py:371,221-231,1335-1338`；`host_test_spin_focus.py:291`；`host_test_file_dialog.py:388`（`:390-391` 已覆盖内容）；`host_test_crypto_android.py:93,143-144,161-162`（无 timeout）；`check_interfaces.py:61-92`（解析 0 个也 `return 0`）；`host_test_cache_dir.py:122,127`；`host_test_sr_proc.py:12`；`host_test_gpu_layer.py:60-66,114-121`；`cpp/tools/apk_repack.py:177-206`；`cpp/shell/host_tests/host_test_sr_nas.cpp:188-193`（`alsoBundled` 在 `cpp/shell/sr_plugin.cpp:635` 已 `Q_UNUSED`）；`cpp/shell/qmlui/core/regression.h:66-67,113`（`emitSearchReady`/`apiIdle` 死代码）、`vm_detail.h:67`、`vm_search.h:66`、`qml/regress/TestProxyType.qml:20,24,58`；`qml/regress/TestApiParityUi.qml:82,85`（APU-05 断言名沿用 APU-03） | 恒真断言删除或改为有判别力的断言；`check_interfaces` 加"解析数>0"守卫并比类型/顺序；`subprocess.run` 加 timeout；`cache_dir` 平台归一化；`apk_repack.verify()` 空包不得返回 0（复用 `check_ui_apk_16kb.py`）；`alsoBundled` 用例改为"不扫描外部目录"回归 | P2 | P3-07、P3-08、P3-09、P3-10、P3-11、P3-12（升 P2）、P3-13（升 P2）、P3-14、P3-15、P3-17、P3-19、P2-06、漏报#15、#21 |

### C 批：隔离与安全基线

| ID | 任务 | 依据（文件:行号） | 验收标准 | 级别 | 来源 |
|---|---|---|---|---|---|
| C-01 | 回归门禁"全程不触网"做成硬保证 | `cpp/shell/qmlui/main.cpp:252`（`ProxyConfig::Load()` 早于 `:283` `blockNetwork`）；`cpp/shell/ui/proxy_config.cpp:978`（`SyncDohClient()`）、`:541-551`（Configure + Resolve）、`:119-120` 与 `:922-923`（DoH/ECH 默认 true，隔离 ini 无键仍 true）、`:1118-1129`（进程级代理工厂）、`:1070-1072`（mode=None 返回 `NoProxy`）；`cpp/shell/doh_client.cpp:107-109`（`FetchEchConfig`）、`:286`、`:335`（系统 DNS 兜底）；`cpp/shell/qmlui/core/regression.cpp:96-111`（`UseIsolatedConfig` 不写任何 ini）、`:144-159`（死端口兜底被工厂覆盖）；`cpp/shell/qmlui/core/appcontext.cpp:43-73`；实测已观测真实 `api GET https://www.cdnhjk.net/promote/` 与 `h3 handshake ok ... ech=...` | regressMode 下在 `ProxyConfig::Load()` 之前关闭 DoH/ECH/H3，或让代理工厂在 regress 下返回死端口；`--regress` 期间出站 socket/DNS 计数断言为 0（抓包或拦截 QNAM 证明） | P0 | P0-12、漏报#1、M-18 |
| C-02 | 桌面/设备脚本统一隔离基线 | `tests/desktop/test_desktop_lifecycle.ps1:247-253,477-484`（仅 case5 隔离）、`:285`（隔离根在 `%TEMP%`，按 `docs/desktop_test_report_2026-12-11.md:25` 与 `cpp/shell/ui/app_paths.cpp:46-58,127-132` 的 `ProbeWritable` 会被拒写并回退真实配置）；`tests/android/test_device_lifecycle.py:396-400` | 所有 case 强制唯一 `JM_UI_CONFIG`/`JM_DATA_DIR`/`JM_CACHE_DIR`（隔离根用 `AppData\LocalLow`），并断言隔离生效；finally 清理 | P1 | P1-15、漏报#8 |
| C-03 | `security_scan` 整改并重跑 | `tests/desktop/test_desktop_security_scan.py`（实跑 `RESULT: FAIL (files=183, hits=8, allowed=4)`、exit 1）：命中 `cpp/shell/host_tests/test_local_favorites.cpp:372/544/559`、`cpp/shell/qmlui/core/vm_library.cpp:663/669/676/684`、`cpp/shell/qmlui/core/vm_reader.cpp:543`；`:29`（`EXCLUDED_DIR_NAMES` 不含 `host_tests`）、`:55-61` 与 `:347`（basename 整文件豁免）、`:243`（rule1 逐行）、`:254-256`（`session restored user=` 模式级放行）、`:285-364`、`:376-381`（rule4 仅 `%s`）；`tests/desktop/run_all.ps1:6-7,22`；`docs/desktop_test_report_2026-12-11.md:15` | 重跑 `RESULT: PASS`；`host_tests/` 排除；审计 `vm_library.cpp`/`vm_reader.cpp` 删除路径；规则改行级 + 哈希白名单、支持多行日志与 `.arg()`；报告更新 | P0 | P0-04、P1-20、漏报#6、#7 |
| C-04 | APK 静态门禁：证书指纹、DN 正则、ABI、选包统一 | `tests/android/test_apk_static.py:626`（正则 `Signer #1 certificate DN:` 与实测输出 `V3.0 Signer: certificate DN:` 不匹配 → `cert=unknown`）、`:628`（`signature_ok` 只看 rc 与 v2/v3，debug 证书通过；实测 `CN=Android Debug`）、`:42-43`（ABI 写死 x86_64）、`:162-171`（选包未排除 `-wsa`）；`tests/android/run_all.py:31-34`（排除 `-wsa`，两入口选包不一致） | debug 证书必须 FAIL；证书指纹白名单；DN 正则匹配当前 apksigner 输出；`--abi` 参数化；两入口选包统一并校验 versionName/SHA256 | P1 | P1-31、P1-32、漏报#9 |
| C-05 | 宿主测试配置隔离隐患（当前未触发，需防回归） | `cpp/shell/host_tests/host_test_net_client.cpp`、`host_test_jm_api.cpp`、`host_test_api_parity.cpp`、`host_test_update.cpp` 均不设 `JM_UI_CONFIG`/`JM_DATA_DIR`、不开 `QStandardPaths::setTestModeEnabled(true)`；`cpp/shell/ui/proxy_config.cpp:83-95`（无 `JM_UI_CONFIG` 时 `MigrateLegacyFile("ui.ini")`）、`cpp/shell/ui/app_paths.cpp:166-196` | 上述测试统一开 test mode 并设隔离环境变量；断言不读写真实 `ui.ini`/`session.ini` | P2 | 复核补充（宿主测试组漏报） |
| C-06 | 宿主测试临时目录移出仓库 build 目录 | `cpp/shell/host_tests/test_qml_viewmodels.cpp:313`、`test_local_favorites.cpp:139,566`、`host_test_sr_nas.cpp:151,173,285`、`host_test_update.cpp:276`（`QTemporaryDir` 建在 `applicationDirPath()`） | 临时目录改 `QDir::tempPath()` 或独立目录，测试产物不落在仓库树内 | P2 | 漏报#16 |

### D 批：核心业务异常路径补测（行为级，禁止源码字符串/文件存在充当断言）

| ID | 任务 | 依据（文件:行号） | 验收标准 | 级别 | 来源 |
|---|---|---|---|---|---|
| D-01 | `JmApi` 双本地域名行为测试（本地 `QTcpServer`） | `cpp/shell/jm_api.cpp:966-986`（空 images → `RotateDomain("chapter empty images")` → 重试，`:971`）、`:1484-1540`（toggle 回滚，`:1547` `已自动回滚`）、`:446-454`（`StripBom`）、`:1332-1342` 与 `:1403`（401 → `SessionExpired`）、`:329-335,559-567`（仅线路失败轮换域名）；现状：`tests/api_parity/run_api_parity.py:97-99,135-136` 只查字符串；`host_test_api_parity.cpp:228-291` 打死端口、`RunLive:358` 注释自认首发即成功 | `/login` 域 A 401 → 域 B 200 旋转成功；`/favorite` 401 不旋转且发 `SessionExpired`；空 images 首发 → 换域名重试一次；`jm3_version` 降级不覆盖；toggle 反向响应 → 断言第二次回滚 POST 且 `retries=0`；坏密文 envelope/非 JSON/BOM 明文失败不崩；完成后可删除 `run_api_parity.py:97-99,135-136` | P0 | P0-07、M-02、§6-2 |
| D-02 | 会话流测试 | `cpp/shell/ui/session.cpp:42-53`（`.bak` 回退）、`:78-97` 与 `:162-166`（`expiredReason`/`expiredAt` 落盘）、`:189-190`、`:195-198`（`MarkExpired` 不删 AVS/uid）；`cpp/shell/qmlui/core/appcontext.cpp:56-64`（1200ms 探测 `FavoriteFolder(1)`）；`cpp/shell/qmlui/core/vm_app.cpp:103-107`、`:314-357`（账号切换）；现状：`TestApiParityUi.qml:58-76` 合成信号、全仓无 `session.ini` 断言 | 401 → `MarkExpired` 保留 AVS 且 `session.ini` 含 `expiredAt`；重启探测成功恢复/失败保持未登录；logout 清 AVS 与签到额度；账号切换不串凭证（对应 `0c1b4ee`） | P0 | M-01、§6-3 |
| D-03 | 下载本地 HTTP E2E（经真实 `JmApi::FetchChapter`） | `cpp/shell/host_tests/host_test_download.cpp:426-435`（手动 `emit ChapterReady`，绕过 API 层）；`cpp/shell/ui/download_manager.cpp:119-125` 与 `:577`（续传仅判 >1024 字节）、`:678`（页失败最多 3 次轮换）、`:710`（单章 >4GB 停止，`:39 kMaxTaskBytes`）、`:40,358-368,379-400,417`（`.jm-download.json` meta）；`cpp/shell/jm_api.cpp:956-986`；host_tests 全目录无 `Unwrap`/解密失败断言 | `/chapter` 走真实解密接线；页 404 换 CDN；非图片字节落盘失败计数；运行中 `Cancel`；`Fetching` 中 `Pause`；>1KB 但内容损坏的续传行为（当前会信任）；meta 损坏恢复；同名章节目录消歧；解密失败路径有断言 | P1 | P1-05、M-05、§6-4 |
| D-04 | 更新包 E2E + 判定逻辑表驱动 | `cpp/tools/update_mock_server.py:28-35`（仅 3 路径 200/404）；`cpp/shell/update_checker.cpp:466-491`（5 个入参守卫分支未触发）；`cpp/shell/host_tests/host_test_update.cpp`（只调 `DownloadPackage`，`/badsha`、`/trunc`、`/status0`、`/cancel` 已覆盖）；`ParseConfig`/`IsNewer`/`VersionWeight`/`Check`/`RotateBase` 在整个 host_tests 零覆盖 | mock 注入 sha 缺失/错误、截断、`status 0`、超时、取消、404、HTML 200、超 `kMaxPackageBytes`；版本比较表驱动（含反对称/传递性） | P1 | P2-08、M-08、§6-5 |
| D-05 | `NetClient` 运行时故障矩阵 | `cpp/shell/net_client.cpp:215-290`（`connectIp`/NodeHttp/QUIC，`:226`）、`:47-52,150,174-176`（重试/超时均分）、`:321-341`（H3 探针回退 QNAM）；`cpp/shell/host_tests/host_test_net_client.cpp:187-197`（**已有** `maxBytes` 截断用例，勿重复）、`:242-253`（`.invalid` 期望 DnsError）、`:255-268`（TLS 三选一含 TimeOut）、`:142`（已排除系统代理）；`cpp/shell/host_tests/host_test_api_parity.cpp:230-231`（主动关 H3） | 连接拒绝/超时预算均分、重定向 3 次上限、chunked、H3 探针失败回 QNAM、TLS 证书失败不回退、代理路由与节点回归直连、本地 HTTPS 成功用例 | P1 | P2-04、P2-10、M-04、§6-6 |
| D-06 | 账号网页表单故障注入 | `cpp/shell/host_tests/host_test_account.cpp:389`（只设一个 base → 换域名重试不可达）、`:192-196,205-209,220-222`（POST 全回 200 + toastr）、`:229-233`（引号直接拼接）；`cpp/shell/jm_account.cpp:221-236`（换域名重试）、`:271-276`（无 toastr 2xx）、`:87-90`（转义引号） | 换域名重试、2xx 无 toastr、500/404、转义引号、Cookie 合并均有断言；测试接入 `JM_WEB_BASE` | P2 | P2-09、M-07、§6-15 |
| D-07 | 阅读器在线章节与换章竞态 | `cpp/shell/ui/page_loader.cpp`（换章 generation 作废旧回调，原报告锚点 `:212,243,268`）；现状：在线章节成功/失败/0 图/跨章未测；缓存 schema 失效无测试 | 在线章节成功/失败/0 图/大量图；跨章 `autoNextChapter`；换章后旧回调被丢弃；缓存 schema 失效重下；损坏图片占位摘除；复用 `pages_long`/`pages_huge` 夹具 | P1 | M-09、§6-7 |
| D-08 | 超分引擎与模型包边界 | `cpp/shell/sr_engine.cpp:2414-2489`（QNN→Vulkan→CPU 回退）；`cpp/shell/sr_plugin.cpp:173-177`（非法 JSON）、`:182-186`（无 models 数组）、`:205-209`、`:429-443`（缺 base_url）、`:575-583`（sha 校验）、`:635`（`alsoBundled` 已 `Q_UNUSED`）；`cpp/shell/ui/nas_store.cpp:598`（畸形 XML）；`cpp/shell/host_tests/host_test_sr_nas.cpp:127,141`（`ParseManifest` 两次均传 `nullptr` baseUrl）；host_tests 无 `SrPlugin::Install` 调用 | 缺模型/后端回退 note 可断言；`persist=false` 不泄露为永久偏好；`ParseManifest` 非法 JSON/空 models/缺 base_url/路径穿越；`Install` sha 校验；`NasStore` 畸形 XML；批量取消/重名输出/输出=输入拒绝 | P1 | P2-06、P2-07、M-10、§6-8 |
| D-09 | QML 真实页面业务行为 | `cpp/shell/qmlui/core/vm_search.cpp:38-40`、`vm_category.cpp:43,227`、`vm_detail.cpp:96-100`（迟到响应丢弃）；`vm_detail.cpp:174-179`（`simulateAlbumFailedForTest` 未被使用）；现状：收藏失败回滚 toast、下载失败重试/pauseAll/resumeAll/removeMany、搜索脏筛选/迟到 token/`ok=false`、详情乱序 albumId/失败、连点防抖、空数据页空态均无行为断言 | 上述场景均有真实页面级断言（含删文件断言、`takeApiLogs` 请求计数） | P1 | M-11、M-12、§6-9 |
| D-10 | 数据/配置边界 | `cpp/shell/ui/data_migrator.cpp:71,94,125,172,176`（`.bak`/迁移）、`:264-268`（导入失败抹 `session.ini`）；`cpp/shell/ui/session.cpp:42-53`（`.bak` 回退）；`cpp/shell/ui/config_lock.cpp:31-48`（写锁超时，`:41` 警告） | UTF-16 BOM 迁移、迁移中断、`.bak` 也坏、`ImportData` 空目录/半截/部分成功语义、写锁超时丢弃写入均有断言 | P2 | M-06、§6-16 |
| D-11 | 解码/加密边界 | `cpp/shell/jm_crypto.cpp:231-234,238-240,255-257`（`Descramble` 守卫与 `num>height`）；`cpp/shell/host_tests/host_test_jm_crypto.cpp:161`（空图断言无法失败）、`:164`（有判别力） | WebP 截断/有损/alpha/超大/0 尺寸；`Descramble num>height`、灰度 stride；加解密往返属性（可做属性测试） | P2 | P3-08、§6-14 |
| D-12 | 历史缺陷 → 用例追溯清单 | 分散在 `host_test_jm_crypto.cpp`、`host_test_data_migrator.cpp`、`test_sr_vulkan.cpp`；历史缺陷：分块数误用带扩展名致图片错位、页缓存旧结果复用、DeviceLost/Vulkan 回退、QNN 缺库假报 NPU、导入失败抹 `session.ini`（`cpp/shell/ui/data_migrator.cpp:264-268`） | 建立"缺陷 → 用例"映射表；DeviceLost 与导入失败保护有专门断言 | P2 | M-17 |

### E 批：构建、夹具与参数化

| ID | 任务 | 依据（文件:行号） | 验收标准 | 级别 | 来源 |
|---|---|---|---|---|---|
| E-01 | 去除 Qt 私有头硬编码 | `cpp/shell/host_tests/CMakeLists.txt:558-559,620-621,655-656,689-690`（硬编码 `include/QtCore/6.12.0`、`QtGui/6.12.0`）vs `:10`（`find_package(Qt6 6.5 ...)`）；`test_qml_viewmodels.cpp:70`（`qzipwriter_p.h`） | 换非 6.12.0 的 Qt 也能构建；或移除私有头依赖 | P2 | P2-03 |
| E-02 | Qt/MinGW 路径参数化 + 每步超时 | `tests/desktop/test_desktop_lifecycle.ps1:45-46`、`test_desktop_upgrade.ps1:47-48`、`test_desktop_startup_idle.ps1:18-19`、`test_comic_grid_layout.ps1:9`、`test_desktop_window_events.ps1:2`、`test_desktop_multimonitor.ps1:5`、`test_desktop_disk_quota.ps1:9`、`test_desktop_concurrent_instances.ps1:2`、`tools/regress_matrix.ps1:17,21`、`tools/run-sr-vulkan-test.ps1:30-31`、`tests/api_parity/run_api_parity.py:37-40` | 全部支持 `QTDIR`/参数探测；缺环境返回 ENV 码而非崩溃；每步有超时 | P2 | P2-29、P3-02 |
| E-03 | 硬编码用户路径参数化 | `tests/desktop/test_desktop_multimonitor.ps1:6`、`test_desktop_disk_quota.ps1:7`、`test_desktop_window_events.ps1:3`、`test_desktop_concurrent_instances.ps1:3`、`tools/e2e/Prepare-TestData.ps1:5` | 无绝对个人路径；缺路径返回 ENV 码 | P2 | P2-29、P2-36 |
| E-04 | 帧时序脆弱夹具改为信号/可控时钟 | `cpp/shell/qmlui/qml/Regression.qml:596-644,726-746`（40% `durationFast` 采样、Toast 仅 30/40ms 余量、`:72-78` 隐藏探针）；`qml/regress/TestReaderGif.qml:174-185`（160ms 内帧号变化，夹具 `:121` 帧间隔 100ms）、`:95-107,269-287,299-301`（硬编码 Qt 文案）；`qml/regress/TestReaderFullscreen.qml:61-71,156-170,265-275,290-294`（真实窗口 visibility、FS-11 精确相等 vs `TestDetailExtras.qml:81-84` 容差 32dp、FS-10b 无条件 skip）；`qml/regress/TestReaderAutoScroll.qml:222-237`（3 张图 `unitSize=2 unitCount=2`；`regression.cpp:283-288` 4 级 cdUp、`:300-301,304-310` 取前 3 张） | 用 `finished`/`currentFrameChanged` 等信号或注入时钟；GIF 夹具自生成固定帧；全屏断言统一容差并抽象窗口状态；自动滚动夹具自生成 | P2 | P2-11、P2-12、P2-13、P2-15 |
| E-05 | 解除对产品公式的强耦合 | `cpp/shell/qmlui/qml/Regression.qml:476-495`（重写列数公式 + 600 阈值）vs `qml/components/ComicGrid.qml:28`（`narrow: width < 600`）、`:30-33`（columns）、`:38`（cellWidth） | 断言不变量（铺满/无重叠），产品改断点不假失败 | P2 | P2-14 |
| E-06 | 自动降级开关覆盖 suite/gridcheck | `cpp/shell/qmlui/main.cpp:261`（`SetAutoDegradeEnabled(!parser.isSet(regressOpt))`）vs `:199-200`（`regressMode` 含 suite/gridcheck）；默认门禁强制 software 后端（`:209-215`）故当前不可触发 | 改 `!regressMode`；显式覆盖 `QT_QUICK_BACKEND` 时也不降级 | P3 | P2-18 |
| E-07 | 回归隔离断言补齐 | `cpp/shell/qmlui/qml/Regression.qml:510-515`（gridOnly 的 blockNetwork `verify` 为 null）、`:517-526`（suite 只验 `apiDomain`）、`:441-447`（`expectDark := Theme.dark` 自证）；隔离本身由 `main.cpp:219-220` 强制 | gridcheck/suite 模式也断言 `configIsIsolated`/`dataIsIsolated`；删除自证断言 | P3 | P3-22 |
| E-08 | 网络用例环境依赖收敛 | `cpp/shell/host_tests/host_test_net_client.cpp:242-253`（`.invalid` 期望 DnsError，依赖本机 DNS）、`:255-268`（TLS 三选一含 TimeOut）；`:4-6` 声称"不打外网"但实际发起真实 DNS 查询 | 本机 DNS 注入或改为明确错误集合；TLS 断言不放行 TimeOut | P2 | P2-04、复核补充 |
| E-09 | 打包脚本参数化并验证部署 | `tests/desktop/test_desktop_packaging.py:33-34`（exe 相对 CWD）、`:39`（硬编码 `C:\Qt\6.12.0`）、`:46-51`（签名只 print、依赖外部 PowerShell） | 参数化；验证 `dist/` 部署目录 + 启动冒烟；签名结果影响退出码 | P2 | P2-25 |
| E-10 | 测试数据夹具契约化 | `tools/e2e/gen_testdata.py:54-59`（真实目录复制全部页，无 26 上限）、`:60-63`（合成回退 12 页）vs `tools/e2e/Run-Plan.ps1:116,231`（硬编码 `pages=26`）；`.gitignore:232`（`tools/e2e/testdata/` 被忽略） | 提交合成夹具或 manifest；页数由夹具常量导出，不硬编码 | P2 | P2-36 |

### F 批：文档、报告自动化与自述修正

| ID | 任务 | 依据（文件:行号） | 验收标准 | 级别 | 来源 |
|---|---|---|---|---|---|
| F-01 | 测试报告由 runner 输出生成，消除手写数字漂移 | `docs/cpp_ui_qml_migration.md:109`（PASS 108 vs 实测 `PASS 625 / FAIL 0 / SKIP 5`）；`docs/api_parity_test_report_2026-12-14.md:194`（23/23 vs 实测 22/23）；`docs/desktop_test_report_2026-12-11.md:15`（suite PASS vs security scan FAIL）；`docs/test_coverage_gap_2026-12-11.md:51`（称 `--parse-*` 已接入，但 `run_host_tests.sh:67` 四项被 `\n` 破坏） | 报告数字由 runner 汇总行生成；旧报告标注为历史快照 | P3 | P3-06、G-12 |
| F-02 | 脚本/源码自述失真修正 | `tests/desktop/test_desktop_concurrent_instances.ps1:37`、`tests/desktop/test_desktop_lifecycle.ps1:19-22,470`（称"single-instance is NOT implemented"，实际 `cpp/shell/qmlui/main.cpp:228-234,343-348` + `cpp/shell/ui/single_instance.cpp:15-20`）；`tests/desktop/test_desktop_network_advanced.py:4`（docstring 与 `:157-166` 自相矛盾）；`cpp/shell/qmlui/core/regression.cpp:35-37`（注释 180s vs 600000）；`cpp/shell/jm_crypto.h:25`（过期注释） | 自述与实现一致 | P2 | G-08、漏报#17、P3-21、B-01 |
| F-03 | 重做并发/单实例测试（**报告级误报，必须处理**） | `tests/desktop/test_desktop_concurrent_instances.ps1:14-15`（两实例共用 cfg + `--page home`）→ 第二实例被 `main.cpp:228-234` 拦截立即退出（**本次实跑 EXIT=1、`FAIL instance2`**；最小复现第二实例输出 `single-instance: 已有实例在运行，已请求显示主窗口`）；且 `StartServer` 在 `main.cpp:345`（`loadFromModule` 之后）→ 已退化为竞态；单实例由 `1cbeb12`(2026-12-13) 引入，exe 构建于 2026-12-14 | 改为"单实例真实行为"测试（第 2 进程 exit 0 + 首实例收到 show + 配置未写坏）+ 异配置并存；脚本不再依赖竞态 | P0 | G-08、§6-11 |

### G 批：完工阶段（CI 接入，本阶段不执行）

| ID | 任务 | 依据 | 验收标准 | 级别 | 来源 |
|---|---|---|---|---|---|
| G-01 | 恢复 `CI.yml`/`release.yml` 仓库条件；`android.yml` 补目标分支 | `.github/workflows/CI.yml:17,54,92`、`release.yml:11,32,50,157,232,296,360,432`（`if: github.repository == 'tonquer/JMComic-qt'`，本仓库 `origin=chiptrick/JMComic-qt-Plus`）；`android.yml:14-19`（仅 `main`） | 本仓库 push/PR 能触发流水线 | P0（届时） | P0-03、G-05 |
| G-02 | 接入全量门禁 | `run_host_tests.sh`（19 目标）、`tools/regress_matrix.ps1`、`tests/desktop/run_all.ps1`、`tests/android/run_all.py`、Android 静态门禁 | 流水线覆盖全部本地 runner | P0（届时） | P0-03、§6-1 |
| G-03 | CI 分层跑快/慢门禁并记录 flaky 率 | 报告 §8-5 | 快门禁（纯逻辑宿主）与慢门禁（设备/桌面）分层；flaky 率可见 | P2（届时） | §8-5 |
| G-04 | 完工时把 CI 项升回 P0 作为上线前置条件 | 本清单 §0 项目决策 | 升回 P0 并纳入发布检查单 | P0（届时） | P0-03 |

### H 批：需实机验证的前置项（条件满足即做，结果回填本文档）

| ID | 待验证 | 原因 | 最小验证方式 |
|---|---|---|---|
| H-01 | `host_test_jm_api --parse-*` 五组离线模式 | 报告记录通过，本次未复跑（避免误触真网分支） | 单跑五组并断言输出含离线标记 |
| H-02 | `host_test_jm_api` 坏参数的真网行为 | 会向真实站点发请求，仅做静态确证 | 断网/死代理环境跑一次，确认是否仍 exit 0 |
| H-03 | `--regress-suite api-parity-ui` / `reader-sr` | 需启动 GUI；静态计数（15/28）与报告自洽 | 无人值守环境各跑一次 |
| H-04 | `test_sr_vulkan.exe` | 依赖模型目录与 GPU | 有模型环境跑一次，确认 VK-02~04 失败原因 |
| H-05 | `test_qml_viewmodels.exe` | 涉及账号注册/找回写操作（当前**必然真实出网**） | 隔离 + 本地账号 mock 后运行 |
| H-06 | `host_test_crypto_android.py` 实跑 | 会建临时目录/子进程；只读确认 pycryptodome 4.7.0 默认后端为 cffi | 单独跑一次确认 exit 1 |
| H-07 | Android 设备类（旋转/PSS/权限/网络压测/grid） | 本机无 adb 设备 | 真机复跑；权限模型需 API 34 实机 |
| H-08 | QML 回归期间 DoH/ECH 实际流量 | 未抓包 | 回归模式下统计出站连接或拦截 QNAM（与 C-01 合并验收） |
| H-09 | c1shell 可重建性 | 未尝试完整构建 | 构建一次确认 `cpp/shell/main.cpp:253` 的 `RunSelfTest` 链接失败 |
| H-10 | 桌面 lifecycle/upgrade 整套 GUI | 未启动整套 GUI（避免污染真实配置） | 统一隔离参数后整套跑 |

### H 批结果回填（2026-12-16 实机/复测）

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


---

## 3. 已剔除的不成立子结论（不生成任务）

| # | 原报告表述 | 复核结论 | 证据 |
|---|---|---|---|
| 1 | `host_test_net_client` "截断未测" | 不成立 | `cpp/shell/host_tests/host_test_net_client.cpp:187-197` 即 `maxBytes 截断` 用例 |
| 2 | `check_pybundle_align.py` 全仓无调用 | 不成立 | `cpp/tools/c1_w7_regression.sh:317` 调用（`\|\| true`） |
| 3 | lifecycle "`:345` 进程早退仍 PASS" | 不成立 | `:343`/`:344` 会先 FAIL；`:345` 是永不单独失败的空断言（改为 B-06 清理项） |
| 4 | `test_shared_net_faults.py` "Windows 编译器路径无 `os.name` 判断" | 不成立 | `:16` 已守卫 `:17-19`；真正问题是 `:20-24` 的 cfg 硬编码（B-08） |
| 5 | lifecycle "`Stop-Process` 无 `-Force`" | 部分不成立 | `:200` 有 `-Force` 升级、`:181` 本就带 `-Force`；真正缺陷是用 TerminateProcess 而非 WM_CLOSE（B-06） |
| 6 | lifecycle "resize 只 Write-Info" | 部分不成立 | 断言了 `SetWindowPos` 返回/存活/句柄；未断言的是客户区尺寸（B-06） |
| 7 | `run_host_tests.sh` 形成"假绿" | 需限定 | 脚本整体因 MISSING 置 `FAILED=1` 而**恒红**；假绿在 `host_test_jm_api` 单二进制层（A-01/A-02） |
| 8 | `tools/e2e` "exe 已删"、"依赖旧 165 个 flag" | 需修正 | 构建目标已删、僵尸 exe 仍在盘（`.gitignore:194`）；165 是已删 `main_desktop.cpp` 的 `addOption` 数，脚本实际 29 个 app flag（B-09） |
| 9 | anim/motion "约 50 项重复" | 数字错误 | 实测 motion 73 项中 68 项（93%）在 anim 有对应，仅 5 项独有（B-05） |
| 10 | `run_api_parity.py` "20 条静态与 C++ 行为断言重复"、空白绑定在 `:87-92` | 夸大 + 行号错 | 行为级重复约 9-10 项；空白/缩进绑定在 `:76-77`（B-02） |
| 11 | `test_sr_vulkan.cpp:390-391`、"全 SKIP" | 行号/表述错 | 相关行为 `:220-221`/`:226-227`；VK-00..04 已执行，汇总含 SKIP 计数（A-04） |
| 12 | `test_desktop_concurrent_instances.ps1` "实测通过、有效" | **不成立（报告级误报）** | 本次实跑 EXIT=1；根因单实例守卫，且已退化为竞态（F-03） |

---

## 4. 引用路径修正表（落地时按此定位）

| 原报告/复核中的写法 | 真实路径 |
|---|---|
| `cpp/shell/download_manager.cpp` | `cpp/shell/ui/download_manager.cpp` |
| `cpp/shell/app_paths.cpp` | `cpp/shell/ui/app_paths.cpp` |
| `cpp/shell/ui/reader.cpp` | `cpp/shell/reader.cpp` |
| `cpp/shell/c1shell/main.cpp` | `cpp/shell/main.cpp` |
| `host_tests/test_sr_nas.cpp` | `cpp/shell/host_tests/host_test_sr_nas.cpp` |
| `tests/desktop/test_desktop_comic_grid.ps1` | `tests/desktop/test_comic_grid_layout.ps1` |
| `tools/run-opencode.ps1` | `tools/e2e/run-opencode.ps1` |
| `session.cpp` | `cpp/shell/ui/session.cpp` |
| `config_lock.cpp` | `cpp/shell/ui/config_lock.cpp` |
| `data_migrator.cpp` | `cpp/shell/ui/data_migrator.cpp` |
| `localfavoritestore.cpp` | `cpp/shell/qmlui/core/localfavoritestore.cpp` |
| `historystore.cpp` | `cpp/shell/qmlui/core/historystore.cpp` |

> 后 4 行（`session.cpp` / `config_lock.cpp` / `data_migrator.cpp` / `localfavoritestore.cpp`）是本次整理任务清单时**新发现**的路径不精确，复核文档中的对应引用同样需要按此修正。

---

## 5. 验收与记录要求

1. **每批一次性完成**：同批任务尽量一次改完，避免半修状态造成新的假绿。
2. **改完即补/改测试**：任何修复都要同步产出或更新对应测试脚本，禁止"改实现不改断言"。
3. **更新项目完成情况记录**：每批完成后在项目完成情况文档中登记已完成任务 ID、验收证据（命令 + 输出摘要）与遗留项。
4. **门禁语义先于覆盖率**：A-04 完成前，SKIP/缺依赖不得计入通过；任何"通过数量"不得替代行为断言。
5. **本阶段无 CI 兜底**：每批完成后必须人工全量执行 §0 列出的 5 个 runner，并把汇总行贴进完成记录。
6. **H 批结果回填**：实机验证完成后，把结论与证据回填本文档对应行，并同步更新审查/复核两份文档的"仍不确定事项"。
