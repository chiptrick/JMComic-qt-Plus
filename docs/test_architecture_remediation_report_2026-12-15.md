# JMComic-qt 测试体系整改完成记录（A–F 批，2026-12-15）

- 依据：`docs/test_architecture_task_list_2026-12-15.md`（来源：审查报告 + 逐条复核报告）
- 基线：分支 `feat/qml-ui-rewrite`，HEAD `40d1adc` + 本次工作区改动（未提交）
- 范围：**A 批 11 项、B 批 10 项、C 批 6 项、D 批 12 项、E 批 10 项、F 批 3 项全部落地**；G 批（CI，完工后）未执行；H 批（需实机/外部环境）部分由本机等价验证覆盖，其余保留待真机复核
- 当前状态报告（数字来自 runner 汇总行，由 `tools/gen_test_report.py` 生成）：`docs/test_status_2026-12-15.md`
- 历史缺陷追溯清单：`docs/test_defect_traceability_2026-12-15.md`

---

## 1. 整合验证结果（全部为整改后代码重新构建后实跑）

> 环境说明：本会话的本地沙箱限制「位于仓库目录内的可执行文件」只能写仓库与 `AppData\LocalLow`，禁止写 `%TEMP%`；因此宿主 exe 运行前将环境变量 `TEMP/TMP` 指向 `C:\Users\WQ159\AppData\LocalLow\jm-agent-temp`（正常机器无需此步，测试代码本身按任务要求使用 `QDir::tempPath()`）。

| Runner / 门禁 | 命令 | 结果摘要 | 退出码 |
|---|---|---|---|
| 宿主测试（19 目标） | `BUILD_DIR=cpp/shell/host_tests/build-win bash cpp/shell/host_tests/run_host_tests.sh` | `host tests: PASS 19 / FAIL 0 / SKIP 0`；各目标 PASS：net_client 47 / update 250 / jm_crypto 61 / jm_api 89（--parse-all）/ api_parity 137 / jm_webp 34 / data_migrator 196 / qml_core 40 / account 115 / sr_nas 145 / download 114 / config_lock 122 / category_api_parse 116 / login_request 24 / local_favorites 297 / qml_viewmodels 824 / reader_vm 624 / batch_sr 131 / sr_vulkan 126 | 0 |
| API 对齐门禁 | `python tests/api_parity/run_api_parity.py --no-build` | 静态检查 11 项失败 0；C++ `PASS 137 / FAIL 0 / SKIP 0`；QML `api-parity-ui` `PASS 30 / FAIL 0 / SKIP 0` | 0 |
| QML 离线回归 | `jmcomic_qml.exe --regress --size 1280x800` | `PASS 888 / FAIL 0 / SKIP 6`；`outbound=0`（DoH/ECH HTTP=0 · 系统 DNS=0 · 代理对外返回=0）；默认流程含 `SR-*`/`APU-*`；无真实网络日志 | 0 |
| 网格门禁 | `jmcomic_qml.exe --gridcheck --size 1280x800` | `PASS 54 / FAIL 0 / SKIP 0`（`[GRID]` ok 49） | 0 |
| 套件清单校验（A-07） | `tools/regress_matrix.ps1 -CheckSuitesOnly` | `buildSuite=17 default=17 regressFiles=17 mappedFiles=17` 通过 | 0 |
| 桌面套件 | `tests/desktop/run_all.ps1 -Python C:\Python315\python.exe` | 19 步中：security scan / anim / motion / grid / accessibility x2 / concurrent(26/26) / lifecycle / upgrade / startup_idle / startup_wiring / window_events / network_advanced 等全部 PASS；**FAIL：`test_desktop_packaging.py`（当前本地 exe 未签名，按 E-09/B-07 设计 FAIL；加 `--allow-unsigned` 时 PASS 7/0/2）**；ENV（未验证）：`test_desktop_disk_quota.ps1`（需管理员建 VHD）、`test_desktop_multimonitor.ps1`（需 ≥2 屏） | 1（仅 packaging 设计内失败） |
| Android 静态门禁 | `python tests/android/run_all.py --skip-device` | 选包与 `test_apk_static` 统一为 `JMComic-Qt-1.01-x86_64-nomodels.apk`；`SUMMARY: FAIL (20 passed, 1 failed: apksigner_verify_v2_or_v3)` —— 现有 APK 为 dev/自签证书且未配置指纹白名单，按 C-04 设计应 FAIL；设备脚本未运行（无 adb 设备） | 1（预期） |
| Android Python 宿主矩阵 | `python python/android/tools/run_host_tests.py` | `PASS 6 / FAIL 0 / SKIP 22`（28 个脚本）；H-06 修复后 `host_test_crypto_android.py` 为 `PASS 3 / FAIL 0 / SKIP 1`（rc=3 ENV：`-OO→ctypes` 通过，`-O→cffi` 因 pycryptodome 3.x 在 Windows Python≥3.12 主动禁用 cffi 记平台 SKIP，Linux CI 仍双断言）；SKIP 为缺 PySide6/QNN/模型/`libsr_qnn.so` | 3（仅 ENV/SKIP，无 FAIL） |
| 多视口回归矩阵 | `tools/regress_matrix.ps1` | 最终安静环境重跑 **9/9 全部 exit 0**（6 视口 888/0/6；no-anim 与 reduced-motion 883/0/6；low-perf 888/0/6），见 §1.1 | 0 |
| 安全扫描 | `python tests/desktop/test_desktop_security_scan.py` | `RESULT: PASS (files=164, hits=0, allowed=9)`；`--selftest` PASS | 0 |

### 1.1 多视口回归矩阵结果

`tools/regress_matrix.ps1`（安静环境单独运行）**9/9 全部 exit 0**：`360x640 / 400x800 / 899x700 / 900x700 / 1280x800 / 1920x1080` 均 `PASS 888 / FAIL 0 / SKIP 6`；`--no-anim` 与 `JM_REDUCED_MOTION=1` 均 `PASS 883 / FAIL 0 / SKIP 6`；`JM_LOW_PERF=1` `PASS 888 / FAIL 0 / SKIP 6`；末行 `OK: 9 次回归（6 视口 + --no-anim + 减少动效 + 低性能档）全部 exit 0，汇总行 FAIL=0 且 PASS>=600`，`MATRIX_EXIT=0`。

> 过程中该矩阵曾以偶发 `0xC0000005` / 单条断言失败暴露两处问题并已修复：(1) `vk_api.cpp` 并发 `EnumerateDevices()` 改写全局 `g_api` 的竞争（见 §3）；(2) `Regression.qml` 页面切换步骤在无人值守窗口瞬时失活时 `activeFocusItem` 变空造成的焦点假失败（`pageStep` 等待 260→450ms，并在窗口未激活时回退到页面逻辑焦点 `item.focus`，页面未设焦点仍会 FAIL）。修复后重跑即上述 9/9 干净结果。

---

## 2. 任务逐项完成情况

### A 批 · 执行链与门禁语义（11/11）

| ID | 状态 | 落地与验收证据 |
|---|---|---|
| A-01 | 完成 | `run_host_tests.sh:64` 字面 `\n` 拆行，5 目标实际执行；所有 `run_one` 使用 `timeout -k 5`（默认 300s，`HOST_TEST_TIMEOUT` 可调），超时按 FAIL；脚本无 `nrun_one` |
| A-02 | 完成 | `run_host_tests.sh:67` 拆行；`host_test_jm_api --parse-all` 单入口（总计 PASS 89）；无参数/未知参数打印用法并 rc=2、不创建网络对象；真网仅 `--live`；每模式输出 `[offline]` 标记与汇总；runner 断言 `[offline]`；C-05 隔离（test mode + 临时配置 + 哨兵） |
| A-03 | 完成 | runner 覆盖 19/19 CMake 目标（缺 CMakeLists 差集 9 个全部纳入）；`test_sr_vulkan` 纳入并由 `tools/run-sr-vulkan-test.ps1` 承接（缺环境 rc=3 ENV/SKIP） |
| A-04 | 完成 | 退出码统一 0/1/3：`test_batch_sr`（无 ORT PASS 65 / FAIL 0 / SKIP 6 rc=3；完整 131/0/0 rc=0）、`test_reader_vm`（无 ORT 584/0/9 rc=3；完整 624/0/0 rc=0）、`test_sr_vulkan`（缺环境 5/0/1 rc=3；完整 126/0/0 rc=0）、`run_api_parity.py`（缺 exe→3、QML rc=2→1 失败）、12 个 PySide6 Python host test 缺依赖→`PASS 0/FAIL 0/SKIP 1` rc=3；全部宿主测试输出含 SKIP 计数的标准汇总行 `PASS n / FAIL m / SKIP k`；`run_host_tests.sh` 解析汇总行并校验 FAIL=0、PASS≥基线（表已按最终断言数更新）、SKIP≤K；`Regression::finish()` 全 SKIP/0 断言判 FAIL |
| A-05 | 完成 | `run_api_parity.py` 退出码：缺 QML exe 默认 ENV=3（`--allow-skip-qml` 显式放行）；Regression 加载/驱动失败（app rc=2）判 FAIL 并打印「失败」；构建环境不足判 ENV=3；不再复用 2 |
| A-06 | 完成 | `tools/regress_matrix.ps1` 捕获输出并解析汇总行（FAIL=0、PASS>0、PASS≥`-MinPass` 600、缺汇总判失败）；每次运行外部超时 900s 并杀进程树；`regression.cpp` 看门狗注释与 `kWatchdogMs=600000` 对齐 |
| A-07 | 完成 | `Regression.qml` 默认流程新增 `reader-sr`、`api-parity-ui`（全量回归出现 `SR-*`/`APU-*`）；`tools/regress_matrix.ps1` 新增套件清单校验（`buildSuite` 支持 id == 默认调用集合 == `qml/regress/*.qml` 文件映射，17/17/17）；`-CheckSuitesOnly` 实跑通过 |
| A-08 | 完成 | `qmlui/main.cpp --regress-suite` 帮助文本补 `api-parity-ui`，与 `buildSuite` 17 个 id 一致 |
| A-09 | 完成 | `tests/desktop/run_all.ps1` 动态发现全部 `test_*.py/.ps1`（含原差集 11 个脚本）；每步 600s 超时并杀进程树；security scan 失败立即停不再拉起 GUI；区分 FAIL/ENV（exit 2）；PS 5.1 `Start-Process -PassThru` 的 `ExitCode` 空值缺陷已规避（`$null=$p.Handle`） |
| A-10 | 完成 | `tests/android/run_all.py`：三个设备脚本统一传 `--apk`；regress 非 0 立即停；捕获 `TimeoutExpired` 记 `TIMEOUT rc=124` 并按失败聚合；实现 `--require-device`（无在线设备 exit 2）；与 `test_apk_static` 共用 `find_default_apk`（排除 `-wsa`、支持 `--abi`） |
| A-11 | 完成 | 新增 `python/android/tools/run_host_tests.py` 统一矩阵 runner（发现全部 28 个 `host_test_*.py`，超时/过滤/汇总/退出码聚合）；`wsl_run_host_test.sh` 保存并 `exit $rc`（不再恒 0） |

### B 批 · 假测试 / 自证 / 恒真 / 弱断言（10/10）

| ID | 状态 | 落地与验收证据 |
|---|---|---|
| B-01 | 完成 | 删除 `run_api_parity.py` 失效的 `main.cpp FetchSetting` 静态项；`jm_crypto.h:25` 注释改为实际 `AppVm::startupWarmup()/vm_app.cpp` |
| B-02 | 完成 | 静态门禁 23→11 项（删除与 `host_test_api_parity.cpp` 行为断言重复项）；剥离注释/按函数体空白无关正则；`retries=0` 不再绑定 16 空格缩进；`Accept-Language`/`liked` 改为字符串字面量/`Q_PROPERTY` 匹配，不再被注释满足 |
| B-03 | 完成 | `TestDetailExtras` 改 JSON→`ParseAlbumPayload`→真实 `AlbumReady`→`HandleAlbumReady`；节点取消改真实 `NodeTester::NodesFinished`（删除 helper 自证守卫，增加正对照）；`TestApiParityUi` 经 `JmApi::DeliverFavoriteResponseForTest` 走真实 `Unwrap` + `session.ini` 落盘/`ok=false` 分支；`TestStartupHome` 用入队 trace 断言 `/promote/`、`/latest/` 先于 `/setting` 且启动只排一次；危险操作改真实页面 `ConfirmDialog` 并断言确认清空历史/取消保留；空白搜索断言无新请求入队/日志；删除自建确认框与自增计数 |
| B-04 | 完成 | `test_qml_viewmodels`：账号用例 `SetBases({http://127.0.0.1:1})` + `JM_REGRESS_OFFLINE=1`（不再出网）；搜索走真实 `search()`+`SearchReady`（含迟到 token）；详情走真实 `open()`+`AlbumReady`/`HandleAlbumReady`；删除 `cacheFiles()>=0` 恒真；分类在飞中计数验证；用例名实一致；`test_local_favorites` FAV-E13 用同名目录占位使 `QSaveFile` 真失败；`test_reader_vm` RDR-E16 用同名文件占位进入 `SetRoot`/`saveImage` 真失败分支。实跑：qml_viewmodels 824/0/0、local_favorites 297/0/0 |
| B-05 | 完成 | `network_advanced` 去伪造 `:1` 证据，改结构化真实行号 + 2 项本地运行时门禁（host_test_net_client 47/0 + loopback H3→QNAM 回退）；anim+motion 合并为 88 项唯一实现（motion_a11y 为兼容入口），删除自证项；i18n 断言 ts 覆盖率（411/839、唯一串 341/658）与运行期 `language=en_US` 加载；a11y 逐块断言、TextField 缺失计 FAIL；startup_wiring 解析 `initialItem` 目标与真实加载接线，删除自证检查 |
| B-06 | 完成 | lifecycle：WM_CLOSE 优雅关闭并断言 ExitCode=0；resize 断言实际窗口/客户区尺寸；DPI 断言（GetDpiForWindow）；崩溃检测扩展为退出码/异常码/WER + 日志；case4 扫描；单进程多轮采样；删除空断言；全部 case 隔离到 LocalLow 唯一目录并断言生效/清理；upgrade：stderr QML 错误扫描、Stop 失败传播、case5 真实断言 `.corrupt-*` 字节一致与 `ui.ini` 重建、文档/夹具对齐；startup_idle：白名单外 QML 警告计 FAIL（实跑 5/5 PASS）。整套 run_all 中 lifecycle/upgrade/startup_idle 均 PASS |
| B-07 | 完成 | window_events 删除 `PostMessage(0)` 无效分支与恒真/SKIP 项，WM_CLOSE 前后行为断言 + 隔离；multimonitor 缺屏 exit 2 ENV、参数化、`GetWindowRect`+`MonitorFromWindow` 校验；disk_quota 环境门 exit 2、参数化盘符/路径、补等待与存活/窗口断言；packaging 参数化、Qt 探测、签名结果影响退出码、dist 校验与最小 PATH 启动冒烟 |
| B-08 | 完成（代码级；真机项 H 批） | `test_device_regress.py` 增加 PASS≥600/SKIP≤12/核心套件清单/计数一致性/收尾日志参与判定/崩溃正则补 `Fatal signal`+ANR/确定性等待；`test_device_lifecycle.py` 旋转方向值与 QML 警告、PSS 首末增量、`--regress --page home` 隔离与污染比对、崩溃正则；`network_stress` 校验 adb emu/Broadcast 返回值、`ro.kernel.qemu` 守卫（真机 ENV exit 2）、pending 恢复 + 信号/`--restore-only`；`grid_layout` 期望数由常量导出(7×7=49)与超时/失败归类；`permissions` `--timeout` 生效、运行时解析入口 Activity、精确组件匹配、`logcat -c`；`shared_net_faults` cfg 跨平台化与汇总/行为断言（实跑 47/0/0）。全部 py_compile + 无设备 ENV 路径验证；真机复核清单见各脚本 H 批 |
| B-09 | 完成 | 删除 `_p1b_*` 两份与 `test_hyperv_sleep_wake.ps1`；旧 `tools/e2e` 退役脚本移入 `docs/archive/tools_e2e/`（含 README，E2eCommon 两处损坏已按基线恢复）；`run-opencode.ps1` 移出测试目录到 `tools/run-opencode.ps1` 并补退出码 124/75/1；`host_test_home_grid.py` 删除（README 已更新）；`c1_w7_manual_check.py` 按当前源码修正字符串/断言并让 REVIEW/SKIP 影响退出码；`c1_w7_regression.sh` 退役 c1shell 段并去除 `\|\| true` 吞码；`onnx_*.py` 标注非测试工具；`account_mock_server.py`/`update_mock_server.py` 支持故障注入（update mock 自带 34 项自测）；`apk_repack.verify()` 空包不返回 0 |
| B-10 | 完成（1 项合理保留） | 删除/修复：`host_test_jm_crypto` 空图恒真、`test_login_request` 重复用例（25→24）、`smoke_test_android` 恒真/死循环/冗余 monkeypatch、`host_test_spin_focus` 恒真、`host_test_file_dialog` 弱断言、`host_test_crypto_android` 弱断言+timeout、`check_interfaces` 解析数>0 守卫+类型/顺序比较、`host_test_cache_dir` 平台归一化、`host_test_sr_proc` SRC 探测、`host_test_gpu_layer` 运行期渲染断言、`host_test_sr_nas` alsoBundled→外部目录不扫描回归、`regression.h` 删除 `emitSearchReady`（保留仍被使用的 `apiIdle`）、删除 `simulateAlbumExtrasForTest`、`TestProxyType` toastCount、`TestApiParityUi` APU-05 断言名修正。说明：`vm_search.h lastQueryForTest` 保留——B-04 后 `test_qml_viewmodels.cpp`（SRCH-N01）实际用它断言真实 `search()` 写入的查询串，已非死代码 |

### C 批 · 隔离与安全基线（6/6）

| ID | 状态 | 落地与验收证据 |
|---|---|---|
| C-01 | 完成（P0） | `main.cpp` parser 后立即设 `JM_REGRESS_OFFLINE=1`；`proxy_config.cpp` 离线硬开关：`Load/SyncDohClient/ResolveRoute` 不预热/不解析、`EchEnabled()/Http3Enabled()` 恒假、进程代理工厂一律返回 `127.0.0.1:1`（覆盖 mode=None NoProxy）；`doh_client.cpp` HTTP/系统 DNS/ECH 全域短路并埋点计数；`appcontext.cpp` 离线直接把接口/图床域名钉死死端口；`Regression` 断言 outbound=0 并打印；实测全量回归 outbound=0、无真实 H3/ECH/DoH 流量 |
| C-02 | 完成（桌面实测；Android 代码级） | 桌面所有 GUI case 统一唯一 `JM_UI_CONFIG/JM_DATA_DIR/JM_CACHE_DIR`（LocalLow 唯一根）+ 隔离生效断言 + finally 清理（lifecycle/upgrade/startup_idle/concurrent/window_events）；Android `test_device_lifecycle` 走 `--regress --page home` 内建隔离 + 日志断言 + 外部产物清理（真机项 H 批） |
| C-03 | 完成（P0） | 安全扫描 `host_tests` 排除；`vm_library`/`vm_reader` 删除路径审计与加固；删除 basename 整文件豁免与 `session restored user=` 模式级放行；rule1 支持多行语句、rule4 支持 `.arg()`；白名单改为文件+精确语句文本（不绑行号）；`--selftest` 通过；实跑 `RESULT: PASS (files=164, hits=0, allowed=9)` |
| C-04 | 完成 | apksigner DN 正则兼容新旧输出；debug/dev 证书必须 FAIL，指纹白名单（常量/`JM_APK_CERT_SHA256`/`--cert-sha256`）纳入 `signature_ok`；`--abi` 参数化；与 `run_all.py` 共用 `find_default_apk`（排除 `-wsa`）；versionName 校验 + SHA256 输出/比对；对现有 dev 签名 APK 实测按预期 FAIL |
| C-05 | 完成 | `host_test_net_client/api_parity/update/jm_api` 及 `category_api_parse` 等统一 `QStandardPaths::setTestModeEnabled(true)` + 临时 `JM_UI_CONFIG/JM_DATA_DIR` + 路径落在临时目录断言（失败退出 2）；`jm_api` 另做默认位置哨兵快照断言不读写 |
| C-06 | 完成 | `QTemporaryDir` 全部从 `applicationDirPath()` 改为 `QDir::tempPath()`（qml_viewmodels/local_favorites/sr_nas/update/qml_core），仓库内无新增临时产物 |

### D 批 · 核心业务异常路径补测（12/12）

| ID | 状态 | 落地与验收证据 |
|---|---|---|
| D-01 | 完成（P0） | `host_test_api_parity.cpp` 新增本地 QSslServer 双域名（A/B）行为测试 41 条：/login 域名 A 401→B 200 轮换、/favorite 401 不轮换 + SessionExpired（HTTP 401 与 envelope code=401）、空 images 轮换重试一次/双空失败、jm3_version 升降级、toggle 反向响应回滚第二次 POST 且 retries=0、坏密文/非 JSON/BOM/403/500/传输失败；`run_api_parity.py` 删除两条已由行为测试覆盖的静态项（13→11）。实跑 `PASS 137 / FAIL 0 / SKIP 0` |
| D-02 | 完成（P0） | 同上文件新增会话流 31 条：401→`MarkExpired` 保留 AVS+`session.ini` 含 `expiredAt`；重启按未登录启动/`Load()` 读回；`.bak` 回退；探测成功恢复/401 保持未登录/传输失败保留凭证；logout 清 AVS/uid/签到额度且保留本地偏好；账号切换 Cookie 仅新 AVS、session.ini 无旧 AVS。QML `api-parity-ui` 30 项覆盖真实 Unwrap + AppVm 恢复/失效落盘 |
| D-03 | 完成（P1） | `host_test_download.cpp` 重写为本地 TLS 测试服务端 + AES envelope，经真实 `JmApi::FetchChapter` 解密→下载端到端；新增 114 项断言：真解密接线、404 换 CDN、非图片字节失败、Cancel、Fetching Pause、损坏页续传、meta 损坏恢复、同名目录消歧、解密失败路径；修复 `download_manager` 续传盲目信任损坏页、meta done 下调、`host:port` 图床轮换 3 处缺陷 |
| D-04 | 完成（P1） | `host_test_update.cpp` 26→250 断言：故障注入（sha 缺失/错误、截断、status0、超时、取消、404、HTML 200、超 `kMaxPackageBytes`、/nolen 流式超限）；`DownloadPackage` 入参守卫（含非 http(s) scheme 拒绝修复）；`VersionWeight/IsNewer/ParseConfig/Check/FetchConfig/RotateBase` 表驱动 + 反对称/传递性；mock server 34 项自测通过 |
| D-05 | 完成（P1） | `host_test_net_client.cpp` 13→47 断言：重试/超时预算均分、NodeHttp 3 次与 QNAM 5 次重定向上限、跨 host 重定向、chunked/截断、connectIp/peerName/代理路由/NoProxy、TLS 证书失败不回退（SSLErr && attempts==1）、本地 HTTPS 成功（测试 CA 注入）、H3 探测回 QNAM；修复 QNAM 半截体误判成功、NodeHttp TLS 错误分类 |
| D-06 | 完成（P2） | `host_test_account.cpp` 39→115 断言：`JM_WEB_BASE` 优先级与隔离、换域名重试（主 base 断连→备 base 成功/双失败/连接拒绝/单 base 不重试）、2xx 无 toastr、500/404、toastr 引号转义（修复 `ParseToastr` JS 反转义）、Cookie 合并、不触外网收尾断言 |
| D-07 | 完成（P1） | `test_reader_vm.cpp` 209→584/624 断言（OL-* 17 组）：真实 TLS 章节加载成功/失败/0 图/40 页/大页、`autoNextChapter` 边界、换章旧回调丢弃（迟到页/迟到 chapter/Cancel/重复 ChapterReady）、缓存 schema 失效重下、坏缓存占位摘除；修复 `page_loader` 坏缓存校验/重复 ChapterReady 守卫与 `vm_reader` done 重复计数/失败清态/本地切换 Cancel |
| D-08 | 完成（P1） | `host_test_sr_nas.cpp` 20→145 断言：`ParseManifest` 非法/空 models/缺 base_url/路径穿越/重复名拒绝；`Install` sha 校验（本地 HTTP：成功/sha 错/尺寸错/截断/取消/base_url 缺失/穿越）；`NasStore` 畸形 XML（ParsePropfind/ListDir）；外部目录不扫描回归；`test_sr_vulkan` 50→126 断言：VK-12 `persist=false` 不落盘、VK-13 缺模型/后端回退 note、VK-14 引擎取消、VK-15 DeviceLost（单次重建/两次熔断/引擎回退 CPU）；修复 sr_plugin 重名条目与 sr_engine Vulkan note |
| D-09 | 完成（P1） | QML 真实页面业务行为（Regression.qml §8.5 + TestDownloadsActions 大幅扩展）：收藏连点防重入/失败回滚 danger toast/pending 释放；下载失败态与重试、pauseAll/resumeAll/多任务失败推进、removeMany（默认删页文件/meta、页面确认框取消与确认）；搜索脏筛选参数、迟到 token、ok=false 空态；详情乱序 albumId/失败态/重试入口与 `open()` 清 liked/seriesId；收藏/购买连点；空数据空态（书架/本地收藏/历史/下载/搜索/评论/首页）与 PageProxy toast 连接修复；全量回归 PASS 888 |
| D-10 | 完成（P2） | `host_test_data_migrator.cpp` 32→196 断言（UTF-16LE/BE BOM 迁移与规范化、半截/中断、双坏 `.bak`、ImportData 空/半截/部分成功/历史缺陷回归、Session `.bak` 回退）；`host_test_config_lock.cpp` 54→122 断言（跨进程持锁超时丢弃写入且原文件逐字节不变、恢复；公平 FIFO 修复）；修复 `DataMigrator` UTF-16 解析/坏 `.bak`/ImportData 安全/写锁与 ConfigLock 饥饿缺陷 |
| D-11 | 完成（P2） | `host_test_jm_crypto.cpp` →61 断言（Descramble 边界 num>height/INT_MAX/灰度 stride/索引色调色板/560 组往返属性/Segmentation 公式与分块属性/AES 往返与坏 padding）；`host_test_jm_webp.cpp` →34 断言（截断全前缀/有损/alpha/超大尺寸头/0 尺寸边界）；修复 `Descramble` Indexed8 调色板丢失；`test_login_request` 去重 25→24 |
| D-12 | 完成（P2） | 新建 `docs/test_defect_traceability_2026-12-15.md`（5 项点名缺陷 + 6 项近期缺陷映射到可失败断言；DeviceLost 已由 VK-15 补测，导入失败保护由 host_test_data_migrator 场景 9d 覆盖；QNN 真机项列 H 批） |

### E 批 · 构建、夹具与参数化（10/10）

| ID | 状态 | 落地与验收证据 |
|---|---|---|
| E-01 | 完成 | `host_tests/CMakeLists.txt` 私有头版本由 `QT6_INSTALL_PREFIX`/`Qt6Core_VERSION`/`Qt6Gui_VERSION` 动态推导（去除 4 处 6.12.0 硬编码）；`test_qml_viewmodels` 去除 `qzipwriter_p.h` 依赖改手写 zip 夹具；另顺手修复 `qmlui/CMakeLists.txt:186-189` 同类硬编码 |
| E-02 | 完成 | 桌面 ps1 / `regress_matrix` / `run-sr-vulkan-test.ps1` / `run_api_parity.py` 全部支持 `QTDIR`/参数/环境变量探测，缺环境 ENV 退出并明确提示；各外部步骤带超时 |
| E-03 | 完成 | multimonitor/disk_quota/window_events/concurrent_instances 去除硬编码个人路径；`Prepare-TestData.ps1`（归档版）改为转发 `gen_testdata.py`；缺路径 ENV |
| E-04 | 完成 | `Regression.qml` 帧时序/Toast 改事件/条件驱动（不再固定 40% 采样与 30/40ms 余量）；`TestReaderGif` 改信号/条件等待与自生成固定帧、去硬编码 Qt 文案；`TestReaderFullscreen` 抽象窗口状态、统一 32dp 容差、FS-10b 不再无条件 skip；`TestReaderAutoScroll` 与 `seedReaderImages` 改自生成确定性图片夹具 |
| E-05 | 完成 | `Regression.qml` / `RegressionGrid.qml` 删除产品列数公式与 600 阈值复制，改断言布局不变量（列数/capacity/首行 delegate/右侧余量/无越界）；实跑 gridcheck 54/0/0 |
| E-06 | 完成 | `main.cpp` `SetAutoDegradeEnabled(!regressMode)` 覆盖 suite/gridcheck |
| E-07 | 完成 | gridOnly/suite 分支补齐 `apiDomain===deadHost` + `configIsIsolated()` + `dataIsIsolated()`；system 主题去掉 `Theme.dark===Theme.dark` 自证 |
| E-08 | 完成 | `NetClient::SetDnsResolveHookForTest` 使 `.invalid` 用例确定性 DnsError 不查系统 DNS；TLS 断言收紧为精确 `SSLErr && attempts==1`（不放行 TimeOut）；文件头说明修正 |
| E-09 | 完成 | `test_desktop_packaging.py` 参数化 exe/dist/Qt（QTDIR 探测）、签名结果影响退出码（`--allow-unsigned` 显式放行）、dist 11 文件校验 + sr_models 39 完整 + 最小 PATH 启动冒烟；实跑 `--allow-unsigned` PASS 7/0/2，默认因未签名 FAIL |
| E-10 | 完成 | `tools/e2e/gen_testdata.py` 固定 `STANDARD_PAGES=26` 等契约常量、支持 `--real-pages` 截断/不足报错、写 `manifest.json`（页数/尺寸/字节数/sha256）；提交契约快照 `tools/e2e/testdata_manifest.json`；归档 `Run-Plan.ps1` 读取 manifest 不硬编码 26 |

### F 批 · 文档、报告自动化与自述修正（3/3）

| ID | 状态 | 落地与验收证据 |
|---|---|---|
| F-01 | 完成 | 新增 `tools/gen_test_report.py`（8 个检查组，`--run`/`--from-logs`/`--save-logs`/`--only`/`--skip-slow`，数字全部取 runner 汇总行，缺失汇总判 FAIL，四态 PASS/FAIL/ENV/未验证）；4 份过期报告（`cpp_ui_qml_migration.md`、`api_parity_test_report_2026-12-14.md`、`desktop_test_report_2026-12-11.md`、`test_coverage_gap_2026-12-11.md`）顶部加历史快照横幅与针对性勘误；当前状态报告 `docs/test_status_2026-12-15.md` 由生成器产出 |
| F-02 | 完成 | `test_desktop_concurrent_instances.ps1`/`test_desktop_lifecycle.ps1` 删除「single-instance is NOT implemented」失真自述；`network_advanced` docstring 与实现一致；`regression.cpp:35-37` 看门狗注释 180s→600s；`jm_crypto.h:25` 过期注释修正 |
| F-03 | 完成（P0） | `test_desktop_concurrent_instances.ps1` 重写并实跑 PASS 26/26：确定性等待单实例 named pipe（`jmcomic-<sha1(ConfigDir)前12位>`）、同配置第二实例 exit 0 + stderr `single-instance` + 首实例存活/窗口有效 + `ui.ini` 哈希不变无 `.corrupt-*`、异配置实例并存（两个 pipe）、WM_CLOSE 优雅退出 0、隔离根 LocalLow 并清理 |

---

## 3. 本次顺手修复的产品缺陷（被行为测试钉住）

- `jm_crypto.cpp`：`Descramble` 对 `Format_Indexed8` 重建图丢失调色板（整幅偏色）。
- `download_manager.cpp`：续传仅按 `>1024B` 信任损坏页；`LoadPersisted` done 只增不减；`host:port` 图床轮换 URL 非法。
- `page_loader.cpp` / `vm_reader.cpp`：缓存命中未验证可解码；重复 ChapterReady 重复启动下载；`done_` 重复计数、失败未清态、本地阅读未取消在途在线章节。
- `jm_account.cpp`：`ParseToastr` 未反转义 JS 引号转义。
- `data_migrator.cpp` / `config_lock.h`：UTF-16/32 BOM ini 被 QSettings 误判损坏；坏 `.bak` 未隔离；ImportData 失败路径安全性；同进程 ConfigLock 竞争饥饿/丢唤醒。
- `update_checker.cpp`：`DownloadPackage` 未限制 scheme（`file://`/盘符可绕过），补 http/https 守卫与环境可调超时/上限（默认不变）。
- `net_client.cpp` / `node_http.cpp`：QNAM 已收头但 body 截断/3xx 被误判成功；NodeHttp TLS 错误分类不足导致可重试/误导。
- `sr_plugin.cpp` / `sr_engine.cpp`：`ParseManifest` 重复 file/name 未拒绝；显式 Vulkan 偏好被 QNN 探测覆盖回退 note。
- `nas_store.cpp`：`ParsePropfind` 畸形/截断 XML 及非 multistatus 根未拒绝。
- `vm_batchsr.cpp`：推理完成到写盘窗口内 cancel/pause 仍落盘并标完成。
- `vm_detail.cpp`：`open()` 未清空 `liked_`/`seriesId_`。
- `PageProxy.qml`：`Connections { target: Proxy }` 被 JS 全局 `Proxy` 遮蔽导致 toast 连接失效（改为别名/C++ 连接并由 D-09 断言）。
- `qmlui/core/regression.cpp` 离线隔离（C-01 见上）。
- `vk/vk_api.cpp`：在反复跑多视口回归矩阵时暴露的偶发访问违例（`0xC0000005`）根因——打开 SR 页时主线程 `SrVm::refreshGpuDevices()` 与 `SrBenchVm::reload()` 的 QtConcurrent 工作线程会同时调用 `vk::EnumerateDevices()`，而旧实现共用全局 `g_api` 并在临时 instance 后 `ResolveInstance()/ResetInstanceEntries()` 改写/清空全局函数指针表。修复：`Load/ResolveInstance/ResetInstanceEntries` 与 `EnumerateDevices` 共用递归互斥锁，`EnumerateDevices` 只在局部解析临时 instance 的函数指针、不再触碰全局 `g_api`（修复后 9 变体矩阵复跑结果见 §1.1）。

---

## 4. 遗留与后续

- **G 批（CI 接入，待项目完工后执行）**：G-01~G-04 按 2026-12-15 项目决策整体后移，本阶段未改 workflow。
- **H 批（需真机/外部环境）**：已于 2026-12-16 完成本机/WSA 复测，完整结果与证据见 §5；其中仅 `disk_quota` 需管理员、`multimonitor` 需 ≥2 屏、`network_stress` 需支持 `adb emu` 的模拟器、真实驱动 DeviceLost 与 API 34 权限语义仍保留为外部环境限定项。
- **DeviceLost 为故障注入状态机验证**；真实驱动 `VK_ERROR_DEVICE_LOST`（GPU watchdog）仍需真机/桌面真卡复测。
- **签名门禁**：当前本地 exe/APK 未配置发布证书，`test_desktop_packaging.py` 默认 FAIL（设计如此）；发布前需提供可信证书指纹（`JM_APK_CERT_SHA256`/`--cert-sha256`）并签名构建。
- **`test_sr_vulkan` 部分环境**：有 Vulkan+模型但缺 ORT 时 SKIP=7（runner `MAX_SKIP=7` 已放宽）；完整环境 126 PASS。

---

## 5. H 批复测结果（2026-12-16，WSA Android 17 / API 37）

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


### 5.1 H 批复测带出的额外改动

- **D-09/DEQ-01 夹具时序修复**（Android 暴露）：`DetailVm` 新增测试夹具模式 `openForFixtureTest()`（与 `open()` 共用 `ResetForOpen()`，不发网络请求）与 `suppressNetworkAlbumReadyForTest()`（丢弃迟到的真实网络 `AlbumReady`，测试注入经 `BeginTestAlbumReady/EndTestAlbumReady` 窗口放行）；`Regression::deliverAlbumPayloadForTest()` 仍走 `ParseAlbumPayload → AlbumReady → HandleAlbumReady` 真实链路；桌面全量回归仍 `PASS 888 / FAIL 0 / SKIP 6`。
- **WSA 重新构建的 APK 未入库**（`cpp/dist/` 已被 .gitignore 忽略）；设备测试操作备注：重装后需 root 修正 `/sdcard/Android/data/org.jmcomic.ui` 归属 UID，否则应用写不出 `regress-result.log`。
