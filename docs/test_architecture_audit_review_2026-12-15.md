# JMComic-qt 测试架构审查报告 · 逐条复核（2026-12-15）

- 被复核文档：`docs/test_architecture_audit_2026-12-15.md`（未跟踪文件，本次未修改）
- 复核基线：分支 `feat/qml-ui-rewrite`，HEAD `40d1adc`（与被复核报告声明一致）
- 复核方式：只读代码核对 + 隔离环境实机验证（未修改任何被跟踪文件；临时脚本全部放在 `%TEMP%` 并已清理）
- 复核口径：**成立 / 部分成立 / 不成立 / 证据不足**；"建议级别"为复核后的建议严重度（与原报告不同时给出升降级理由）
- 结论 ID 编号规则：`P0-xx / P1-xx / P2-xx / P3-xx` 按原报告 §4.1/§4.2/§4.3/§4.4 表格行序编号；`G-xx` 为报告级结论（§1/§2/§5/§9）；`M-xx` 为 §3.2 场景矩阵行

---

## 0. 复核结论摘要

| 维度 | 数量 | 说明 |
|---|---|---|
| 逐条结论总数 | 110（按原报告级别：P0 12 / P1 36 / P2 39 / P3 23） | 全部逐条给出判断与依据 |
| 成立 | 91 | 事实与定性均成立 |
| 部分成立 | 19 | 主体成立，但含不成立子结论、行号/路径错误或表述需限定 |
| 整体不成立 | 0 | 但有 **7 条子结论不成立**（见 §6），其中 1 条属报告级结论（§2.1/§5.2/§9.1 的 concurrent_instances） |
| 证据不足 | 2 个子项 | pycryptodome `-OO` 实跑失败、Android 权限/旋转真机行为（无 adb 设备） |
| 建议升级 | 3 | P0-12（回归隔离）、P3-12、P3-13 |
| 建议降级 | 11 | P0-03（CI，按项目决策暂不开启）、P0-08、P1-01、P1-02、P1-04、P1-05、P1-06、P1-07、P1-08、P2-06、P2-18 |
| 报告漏报（本次新发现且成立） | 21 条 | 见 §7，其中 11 条严重度不低于 P1（含 2 条 P0） |

> **项目决策澄清（2026-12-15 更新）**：项目未彻底完工前**不开启 CI**。因此"CI 执行链缺失"属于既定阶段的规划状态，而非门禁缺陷；原报告 §4.1 的 CI 一项由 **P0 降级为 P3（记录项，完工前不整改）**。凡以"无 CI 消费"为前提推导出的假绿危害（P0-08、P1-01、P1-02 等）同步按"接入即需修"的口径保留结论、不再作为阻断项。CI 相关的整改动作统一**后移到项目完工阶段**。

**一句话结论**：报告主体判断可信、证据链基本可复现，是一份高质量审查；主要问题集中在 **① 一条已失效的"实测通过"结论（单实例守卫使 `test_desktop_concurrent_instances.ps1` 在当前 HEAD 必然失败且已变成竞态测试）、② 约 14 处文件路径/行号错误、③ 5 条子结论与代码不符、④ 对"回归门禁不触网"的严重性估计不足（代理工厂覆盖死端口兜底 + DoH/ECH 默认开启，已实测到真实 H3/ECH 流量）**。

---

## 1. P0 复核表（原报告 §4.1，12 条）

> 其中 **P0-03（CI 执行链）已按项目决策降级为 P3**：项目未彻底完工前不开启 CI。本阶段实际需处置的 P0 为 11 条。

| 结论ID | 原结论 | 复核判断 | 依据 | 建议修正 | 建议级别 |
|---|---|---|---|---|---|
| P0-01 | `run_host_tests.sh:64` 字面 `\n` 致 5 个宿主二进制不执行 | **成立**（需补"恒红"） | `run_host_tests.sh:64` 单行含 5 个 `run_one`；用 Git Bash 实测分词：1 次调用、`argc=5`、首参 `host_test_qml_corenrun_one` → `run_one:51-54` 走 MISSING → `FAILED=1`；`:60-63` 的 4 个目标正常执行 | 补一句"该缺陷使脚本**必然 exit 1（恒红）**，不是假绿；修好 `\n` 后仍有 9 个 CMake 目标未列入（见 P2-02）" | P0 维持 |
| P0-02 | `run_host_tests.sh:67` 使 `host_test_jm_api` 落入真网搜索并假绿 | **成立**（假绿在单二进制层） | Git Bash 实测 `argv[1]=--parse-albumnrun_one`；`host_test_jm_api.cpp:386-395` 无任何匹配 → `:397-431` 真网 `FetchSetting()+Search()`，`:422 rc = items.isEmpty()?3:0` → 非空即 `ALL PASS`/exit 0 | 明确"runner 整体仍因 P0-01 恒红；本条是**单二进制假绿 + 真网副作用**"；建议 `--parse-all` 单入口 + `--live` 显式守卫 | P0 维持 |
| P0-03 | CI 执行链失效（`CI.yml:17,54,92`、`android.yml:65-79`） | **成立（事实无误），但不构成当前阶段缺陷** | 事实：`CI.yml:17/54/92` 均为 `if: github.repository == 'tonquer/JMComic-qt'`；`git remote -v` 显示 `origin=chiptrick/JMComic-qt-Plus` → 本仓库全部 job 跳过；`release.yml:11,32,50,157,232,296,360,432` 同样门禁到上游；`android.yml:14-19` 仅 `push/PR: branches:[main]`；`android.yml:65-79` 为 5 道 Python 门。**但项目当前明确"完工前不开启 CI"**，上述条件是既定阶段安排，不是遗漏 | 保留事实记录；不要求现在补 CI job。**后移到项目完工阶段**再处理：①在 `CI.yml` 去掉 `if: github.repository == ...` 或新增本仓库自托管 job；②`android.yml` 增加目标分支；③把 `run_host_tests.sh` 全量 + `regress_matrix.ps1` + `tests/desktop/run_all.ps1` + Android 静态门禁纳入流水线。在此之前，门禁可信度只能靠本地脚本，故 P0-01/P0-02/P0-04/P0-05/P0-11/P0-12 必须手工执行 | **P3（降级理由：项目未完工前不开启 CI，属既定决策而非缺陷；完工后再升回 P0）** |
| P0-04 | `security_scan` 8 处命中 + `run_all.ps1` 整体非 0，报告仍写 PASS | **成立**（本机复跑一致） | 实跑 `python tests/desktop/test_desktop_security_scan.py` → `RESULT: FAIL (files=183, hits=8, allowed=4)`、exit 1；命中行号与报告完全一致（`test_local_favorites.cpp:372/544/559`、`vm_library.cpp:663/669/676/684`、`vm_reader.cpp:543`）；`run_all.ps1:6-7` 判非 0 → `:22 exit 1`；`docs/desktop_test_report_2026-12-11.md:15` 仍写 `suite PASS，exit 0` | 补"`:29 EXCLUDED_DIR_NAMES` 不含 `host_tests` → 测试代码被扫"与"`:254-256` 模式级放行（任何含 `session restored user=` 的行自动放行）" | P0 维持 |
| P0-05 | `run_api_parity.py:70` 静态门禁恒失败 | **成立**（本机复跑） | 实跑 `static_checks()` → 23 项 1 失败（`P0-2 QML 启动调用 FetchSetting()`）、返回 1；`qmlui/main.cpp` 全文无 `FetchSetting`（`:286-291` 注释明确已迁到 `Main.qml` → `AppVm::startupWarmup`）；`vm_app.cpp:29` 有该调用 | 改为行为断言或由 `TestStartupHome` 承担；顺带修 `jm_crypto.h:25` 的过期注释（正是该失效的诱因） | P0 维持 |
| P0-06 | `run_api_parity.py:178-185,197,210` 缺 exe 返回 0 假绿 | **成立**（建议方案需修正） | `:179-182` exe 不存在即 `print("跳过 QML 套件")` + `return 0`；`:197 qml_rc = 0 if args.skip_qml else run_qml_suite()`；`:206-210` 汇总只看 rc | 原报告建议"缺失返回 2"与 `qmlui/main.cpp:384-393`（Regression 加载失败/驱动创建失败 `return 2`）冲突，退出码 2 已被占用 → 建议独立退出码或 `--allow-skip-qml` 显式放行 | P0 维持 |
| P0-07 | `run_api_parity.py:97-99,135-136` 只查字符串 | **成立** | `:97-99` 只查 `FetchChapterAttempt(chapterId, emptyRetries - 1);` 与 `chapter empty images`；`:135-136` 只查 `PostFavoriteToggle` 与 `已自动回滚`；实现侧 `jm_api.cpp:969-975`、`:1524-1547` 确为字符串级；`host_test_api_parity.cpp` 无 empty-images/回滚断言（`RunRetryBudget:228-291` 打死端口；`RunLive:358` 注释自认"正常情况首发即成功"） | 维持；补本地 `QTcpServer` 行为断言 | P0 维持 |
| P0-08 | `test_device_regress.py:581-583` 弱断言 | **成立** | `:581-583` 仅 `fail_count == 0` 与 `pass_count > 0`，SKIP 仅 print；`build_checks():554-596` 无 PASS 基线 / SKIP 上限 / 核心套件清单 | 维持结论；**建议降级**（该脚本无 CI、无设备，当前不会被消费，危害在"接入即假绿"） | **P1（降级理由：无 runner/无 CI）** |
| P0-09 | `tools/e2e` 整套过时 | **部分成立** | `E2eCommon.ps1:7` 确指向 `cpp\shell\ui\build\jmcomic_ui.exe`；`main.cpp:134-173` 确为 10 个 flag；但"已删 exe"需修正：该 exe 仍在盘（`.gitignore:194` 忽略），`cpp/shell/ui` 已无 CMakeLists/reader/main（`fe75526` 删除）→ **构建目标已删、僵尸 exe 仍在**；"165 个 flag"实为已删 `main_desktop.cpp` 的 `addOption` 数，脚本实际只用 29 个 app flag；退役守卫 `E2eCommon.ps1:8-15` 存在且 `Run-Plan.ps1:15`、`Invoke-Case.ps1:37` 均 dot-source → 仅 `_p1b_*` 绕过 | 表述修正："已删 exe"→"构建目标已删、僵尸 exe 仍在盘"；"依赖旧 165 flag"→"脚本 29 个 app flag vs 已删入口 165 个选项" | P0 维持 |
| P0-10 | `_p1b_*` 无守卫、无隔离 | **成立** | 两文件受 git 跟踪；`_p1b_Run-Plan.ps1:15` dot-source `_p1b_E2eCommon.ps1`（`:6-7` 同 exe 路径）；对 `tools/e2e` 全目录 grep `JM_UI_CONFIG/JM_DATA_DIR/JM_CACHE_DIR` = 0 命中；`_p1b_E2eCommon.ps1` 无 `JM_E2E_ALLOW_ZOMBIE` 守卫 | 维持（删除两份即可闭合） | P0 维持 |
| P0-11 | 默认 `--regress` 缺 `reader-sr` / `api-parity-ui` | **成立**（43 为上限） | `Regression.qml:1602-1628` + `:544` 默认分支共 15 次 `buildSuite`；`buildSuite:320-359` 支持 17 个 id，差集 = {`reader-sr`, `api-parity-ui`}；`build_logs/regress_latest.log`（12-14 17:13）末行 `PASS 625 / FAIL 0 / SKIP 5`，`APU-`/`SR-` 命中 0；`TestReaderSr.qml:51-61` 在夹具写入失败或 `srAvailable=false` 时整套 SKIP | 补"`main.cpp:156-163` 的 `--regress-suite` 帮助文本只列 16 个 id，漏 `api-parity-ui`" | P0 维持 |
| P0-12 | 回归隔离不完整（`main.cpp:252` 早于 `blockNetwork`，DoH/ECH 触发真实请求） | **成立且更严重** | `main.cpp:252 ProxyConfig::Load()` → `proxy_config.cpp:978 SyncDohClient()` → `:541-551 Configure+Resolve` → `doh_client.cpp:107-109 FetchEchConfig` → `:286 nam_->post`（真实外网）；`:335 QHostInfo::lookupHost`（系统 DNS）；DoH/ECH 默认 true（`proxy_config.cpp:119-120`，隔离 ini 无键时 `:922-923` 仍取 true；`Regression::UseIsolatedConfig`（`regression.cpp:96-111`）不写任何 ini）；`blockNetwork` 在 `main.cpp:283`，晚于 `:252` 与 `appcontext.cpp:43-73`；**报告未提**：`regression.cpp:156-158` 的死端口应用代理被进程级工厂覆盖（`proxy_config.cpp:1118-1129 setApplicationProxyFactory` 已在 `appcontext.cpp:73` 安装，mode=None 时 `queryProxy:1070-1072` 返回 `NoProxy`）→ 兜底失效；本次实跑非 regress 启动已观测到真实 `api GET https://www.cdnhjk.net/promote/` 与 `h3 handshake ok ... ech=...` | 补"死端口兜底被代理工厂覆盖"与"已实测真实 H3/ECH 流量"；建议 regressMode 下在 `Load()` 之前关 DoH/ECH 或让工厂在 regress 下返回死端口 | **P0（升级理由：隔离缺口比原报告描述更实）** |

---

## 2. P1 复核表（原报告 §4.2，36 条）

| 结论ID | 原结论 | 复核判断 | 依据 | 建议修正 | 建议级别 |
|---|---|---|---|---|---|
| P1-01 | `test_batch_sr.cpp:240-245` 缺 ORT 时 SKIP 仍 exit 0 | **成立**（本机复跑） | 实跑 `test_batch_sr.exe` → `SKIP: 超分不可用（缺少 onnxruntime.dll）` 后 `PASS 37 / FAIL 0`、**EXIT=0**；`:240-245` 推理用例全在 else 内；`:316-317` 汇总无 SKIP 计数 | 补"跳过是文件头 `:8-9` 显式设计"，问题实质是"跳过与通过在退出码/汇总行不可区分"；**建议降级**（该目标不在任何 runner/CI，属 9 个差集目标之一） | **P2** |
| P1-02 | `test_reader_vm.cpp:785-787` 同上 | **成立** | `:781-787` 与 `:951-952` 原文一致；`:785` 之前静态计数 196 处 `CHECK(`，与"PASS 196"吻合；`:776-778` 注释已声明跳过设计 | 同 P1-01 | **P2** |
| P1-03 | `test_qml_viewmodels.cpp:325,1099-1234` 可能真实出网 | **成立，且应改为"必然"** | `:325 qunsetenv("JM_WEB_BASE")` 主动移除唯一账号域名隔离钩子；`:334` 只对 JmApi 兜底 `SetDomains({"127.0.0.1:1"})`；`jm_account.cpp:17-23` 默认 5 个真实域名、`:39 bases_ = DefaultWebBases()`；触发点 `:1074-1229`（registerAccount / resetPassword / refreshCaptcha 共约 14 次）；`:2087-2089` 的 300ms 事件循环会让在飞请求真正推进 | 改为确定性表述："必然向 `kDefaultWebBases[0]`（comic18j-jjeg.cc）发起真实 HTTPS 请求（pre-GET /signup、/lost、/captcha）" | P1 维持 |
| P1-04 | `host_test_jm_api.cpp:422,426-431` 默认真网 + 弱断言 | **成立**（事实），级别偏高 | `:426` 真网 `FetchSetting()+Search()`；`:422 rc = items.isEmpty()?3:0`；但文件头 `:1-3` 声明"真网端到端"，`run_host_tests.sh:65` 注释"仅手动" | 改为"设计意图明确、已被门禁脚本排除；真实风险来自 P0-02 的 `\n` 缺陷使其意外落入默认模式" | **P2（单独看）** |
| P1-05 | `host_test_download.cpp:426-435` 手动 `emit ChapterReady` | **成立** | `:426-435` 确为唯一 emit 点；`host_tests` 全目录 grep `Unwrap`/`解密失败` 零命中；缺口位于 API 层 `jm_api.cpp:956-986`；下载器本体（队列/限并发/暂停续传/meta）覆盖良好；文件头 `:10-18` 已声明该边界 | 明确"缺口在 `JmApi::FetchChapterAttempt`（API 层）而非下载层"；补"解密失败全仓零覆盖"这一更硬证据 | **P2** |
| P1-06 | `test_qml_viewmodels.cpp:1253-1256,2359-2361` 自证 | **成立**（限定两处） | `vm_search.cpp:81-82` 的 `beginSearchForTest` 与生产 `search():165-166` 逐字相同；`vm_detail.cpp:207-216 simulateAlbumExtrasForTest` 直接写成员绕过 `HandleAlbumReady`；测试 `:2359-2361` 断言刚写入的值 | 限定为"这两处断言测的是缝；同块 `:1245-1250`、`:2363-2367` 走真实代码" | **P2** |
| P1-07 | `test_reader_vm.cpp:539-558` 恒真（`SetRoot(badRoot)` 失败分支永不进入） | **成立**（路径错误） | 报告写 `cpp/shell/download_manager.cpp` **不存在**，实为 `cpp/shell/ui/download_manager.cpp:195-196`（`if (!AppPaths::IsWritable(dir)) return false;`，失败不改 `downloadDir`）；`:551-554` 的 `if(!ok)` 为死分支，`:557 Root()==dlRoot` 也因此恒真 | 路径改 `cpp/shell/ui/download_manager.cpp:195-196`；补"用例名 RDR-E16『下载根不可写时 saveImage 如实失败』与实际行为不符" | **P2** |
| P1-08 | `test_local_favorites.cpp:562-584` 写失败从未触发 | **成立**（路径错误 + 需限定） | 报告写 `cpp/shell/app_paths.cpp`，实为 `cpp/shell/ui/app_paths.cpp:127-132`（`JM_DATA_DIR` 不可写即回退）；`localfavoritestore.cpp:19-26` 每次重取 `AppPaths::DataDir()` → `QSaveFile` 写得进回退目录；**限定**：`:134 QStandardPaths::setTestModeEnabled(true)` → 回退目录非真实用户目录 | 路径修正 + 补"因开了 Qt test mode，不会污染真实用户数据" | **P2** |
| P1-09 | `Regression.qml:1134-1147` 竞态失败转 SKIP 仍 exit 0 | **成立** | `:1139` 条件 + `:1143-1146 else Regress.skip(...)`；`regression.cpp:616-617` 仅打印、`:625 exit(fail_>0?1:0)`；补充：离线死端口下 resume 后状态多为 Queued/Failed，该断言在门禁里基本不会执行 | 维持 | P1 维持 |
| P1-10 | `TestDetailExtras.qml:20-34` setter 自证 | **成立** | `:24 simulateAlbumExtrasForTest(12,3456,78,20,false)` → `:26-28` 断言同值；`vm_detail.cpp:207-216` 为纯 setter（连 albumId 都不校验）；DEQ-02（`:36-45`）只查进页与无警告 | 维持 | P1 维持 |
| P1-11 | `Regression.qml:710-724` 只验证 helper 早退 | **成立** | `:713-715` `beginNodeTestForTest()` → `Proxy.cancel()` → `simulateNodesFinishedForTest`；`vm_proxy.cpp:278-281 if(!testingNodes_) return;`；**补充**：产品侧同构守卫在 `vm_proxy.cpp:72-82`，删掉产品守卫门禁仍绿 | 维持 + 补产品侧同构守卫证据 | P1 维持 |
| P1-12 | `TestApiParityUi.qml:58-76` 直接发信号绕过 401 | **成立** | `:59 fakeExpiredSession`、`:61-64` 只断言 loggedIn/expiredReason、`:66 emitFavoriteFolderReadyForTest(true)`；`regression.cpp:206-219` 直写 UserState（使 `:63` 断言自证）、`:221-227` 直接发 `FavoriteFolderListReady`；`vm_app.cpp:103-107` 的 `ok=false` 分支全仓无调用；全仓无 `session.ini` 断言 | 维持 | P1 维持 |
| P1-13 | `TestStartupHome.qml:90-101` 恒真 | **成立** | `:92-93` 调两次、`:95-97` 断言 `startupWarmupQueued===true`；`Main.qml:125 Qt.callLater(App.startupWarmup)`；步骤机靠 QML Timer 必须等事件循环 → callLater 必然先执行；**补充**：`main.cpp:291 SetStartupWarmupEnabled(!regressMode)` 使该套件声称验证的"预热排在首屏请求之后"在门禁下无法验证 | 维持 + 补 regressMode 关闭预热的证据 | P1 维持 |
| P1-14 | `tools/regress_matrix.ps1:71-74` 只看 ExitCode | **成立** | `:71` 只跑 `--regress`、`:74` 只判 ExitCode；`regression.cpp:616-625` 全 SKIP/0 断言也 exit 0（`:606-608` 残留 QML 警告额外记一条 FAIL） | 维持 | P1 维持 |
| P1-15 | `test_desktop_lifecycle.ps1:247-253,477-484` 仅 case5 隔离 | **成立** | `JM_UI_CONFIG/JM_DATA_DIR` 仅出现在 `:247-248`、`:477-478`、`:483-484`、`:602-603`；case1/2/3/4/6/7 用真实目录；单实例 server name 由 ConfigDir 决定（`single_instance.cpp:15-20`） | **补充（报告未提）**：case5 隔离根在 `%TEMP%`（`:285`），按 `docs/desktop_test_report_2026-12-11.md:25` 与 `app_paths.cpp:46-58/127-132` 的 ProbeWritable 行为可能被拒写 → 隔离失效并回退真实配置 | P1 维持 |
| P1-16 | lifecycle 只存活断言（Stop-Process 无 -Force / 不查 ExitCode / resize 只 Write-Info / DPI / 单次采样） | **部分成立** | ①`:193` 优雅首刀确无 `-Force`，但 `:200` 有 `-Force` 升级、`Stop-AppForce:181` 本就带 `-Force`；②全脚本无 `$p.ExitCode` 断言成立；③resize 断言了 `SetWindowPos` 返回值/存活/句柄（`:534-536`、`:550-552`），真正客户区尺寸仅 `:537`/`:553 Write-Info`；④DPI 无任何断言（`:575-578`）；⑤`:425-450` 每轮新进程 + `:435` 单次采样成立 | 把"Stop-Process 无 -Force"改为"优雅首刀无 -Force 但有升级；真正缺陷是用 TerminateProcess 而非 WM_CLOSE，且只验'进程消失'"；"resize 只 Write-Info"改为"客户区尺寸未断言" | P1 维持 |
| P1-17 | lifecycle 崩溃检测仅靠 stderr 5 子串；强杀后扫描无意义；`:345` 早退仍 PASS | **部分成立**（含 1 条不成立子结论） | ①`:56-62` 五个子串、`:205-223` 日志缺失判失败（这点是好的）成立；②"强杀后扫描"仅 case3（`:409-413`），case2 在存活时扫描（`:381-383`），**case4（`:425-450`）完全无崩溃扫描**；③"`:345` 进程早退仍 PASS"**不成立**：`:343`/`:344` 会先 FAIL，`:345` 实为"永不单独失败的空断言" | 删除"早退仍 PASS"子结论，改为"`:345` 为空断言"；补"case4 无崩溃扫描" | P1 维持 |
| P1-18 | upgrade stderr 不扫描 / `Stop-JmApp` 不判失败 / case5 只 INFO | **成立** | `:238-243` 重定向 stderr、`:304` 返回，全脚本 grep 5 个崩溃子串零命中；`:308-335` 无 Check/无失败传播；`:635-638` 仅 Write-Log INFO | 维持 | P1 维持 |
| P1-19 | `test_desktop_network_advanced.py` 16 项全静态 | **成立** | 实跑 `SUMMARY: checks=16 pass=16 fail=0`；`:154-166` 仅 `is_file() and st_size>0` 且证据串恒为 `f"{rel}:1"`（伪造行号）；`:169-201` CMake 子串、`:218-228` 调用点计数、`:325-378` token 顺序、`:209` 只查 `#ifdef` 文本；全脚本无 subprocess | 维持；补"`:4` docstring 自称 never treats 'file exists' as sufficient，与 `:157-166` 自相矛盾" | P1 维持 |
| P1-20 | `security_scan` 弱规则（basename 整文件豁免 / 仅 3 种语法 / 单行 / 仅 %s） | **成立** | `:55-61` 白名单、`:347` basename 判定、`:285-364` 规则实现、`:243` 逐行、`:376-381` 仅 `%s` | 维持；补 `:254-256` 模式级放行 | P1 维持 |
| P1-21 | `test_desktop_accessibility_pages.py:190-200` 恒真 | **成立** | `:190-192` `appbutton_effective = total if component_ok else explicit`，`AppButton.qml:16 Accessible.name: text` 使 component_ok 恒真；实跑 `128/128 (component default=True, explicit=0)`；`:198-200` TextField 只判 `>0`，缺失仅 INFO | 维持 | P1 维持 |
| P1-22 | `test_desktop_startup_idle.ps1:92-98` QML 警告只 NOTE | **成立** | `:92-98` 注释"只记录，不判失败" + `Write-Host "[NOTE] ..."` | 维持 | P1 维持 |
| P1-23 | `tests/desktop/run_all.ps1:5-21` 只调 6/17 | **成立** | 实列 6 个调用（security_scan / comic_grid_layout / startup_idle / startup_wiring / lifecycle / upgrade）；`tests/desktop` 共 18 个文件（含 run_all），差集 11 个未接入；3 个 workflow 均不引用 | 维持 | P1 维持 |
| P1-24 | `E2eCommon.ps1:52,499` 编码损坏吞换行 | **成立** | `:52` 的 `if (IsWindowVisible(h) && found == IntPtr.Zero) found = h;` 与前一段 `//` 注释同行 → 死代码；`:499` 的 `$warmSec = $UiWarmupMs / 1000.0` 被注释掉 → `:508` 退化为 `>= 0`，冷启动样本全部计入 uiP95 | 维持；补"`_p1b_E2eCommon.ps1:44-46` 是未损坏基线，可直接恢复" | P1 维持 |
| P1-25 | `E2eCommon.ps1:578-581,741-744` 假测试（uiP95=-1 恒不超阈 / 4 进程全失败记 PASS / 不查 PNG） | **成立**（"样本不足"需限定） | `:578` `-1 > Max` 恒假；`:581` 被 `$hwnd -ne Zero` 短路 → **hwnd 找不到时连"样本不足"都不报**（hwnd 存在时仍会报）；`:742-744` 4 进程全非 0 且日志均含 `sr-upscale: FAIL` 时不加 reason → PASS；`out_$i.png` 只出现在 `:650` 参数里，全程无校验 | 把"样本不足"限定为"hwnd 存在时 `:581` 仍会报；真正漏洞是 hwnd=Zero 时整条 UI 门禁失效" | P1 维持 |
| P1-26 | `Run-Plan.ps1` A9 四后端只查日志前缀 / B11 只验存活 / `pass=\d+` 允许 0 | **成立**（B11 需限定） | `:139-149` 四后端共用 `RequireLogRegex='sr-upscale: 1024x1024 -> '`，无 ShotPath/无后端名校验；`:227-229` B11a-c 无任何断言，`:230` B11d（`sr-models: total=39`）与 `:231` B11e（RequireShot + `pages=26`）有实质断言；`:119,122,128,197` 的 `pass=\d+` 允许 `pass=0` | B11 描述限定为 B11a-c | P1 维持 |
| P1-27 | `c1_w7_manual_check.py` F5/F6 字符串与源码不符、S2 忽略返回值、REVIEW/SKIP 不计退出码 | **成立**（路径/行号需修正） | `:453 startswith("zoom")` vs 源码 `cpp/shell/reader.cpp:1209/:1281` 的 `缩放 %1%` → F5 恒 REVIEW；`:495 "two-page on"` 全仓源码无此串，`read-mode` 在 `reader.cpp:1311`（报告写 `:1317` 实为 `ToggleTwoPage()` 定义）；`:547-556` 丢弃 `tap()` 返回值且无页码差断言；`:685-686` REVIEW/SKIP 不计；**路径修正**：报告写 `cpp/shell/ui/reader.cpp` 不存在，现为 `cpp/shell/reader.cpp` | 路径与行号修正；补"F5 叠加 `:685-686` 后实际永不失败" | P1 维持 |
| P1-28 | `c1_w7_regression.sh` 安装失败/性能不进退出码、APK 门禁 `\|\| true`、`:196` 日志串已无、c1shell 不可重建 | **成立**（路径需修正） | `:121-128` 只写报告；`:325-332` 退出码只覆盖崩溃与 5 个日志项；`:316-317` 两个 `\|\| true`；`:196` 的 `selftest done` 源码已无；**路径修正**：`RunSelfTest` 断点在 `cpp/shell/main.cpp:253`（`reader.h:186-191` 无 `RunSelfTest`；`cpp/shell/c1shell/` 目录不存在） | 路径修正 + 说明 ReaderView 无 `RunSelfTest` | P1 维持 |
| P1-29 | `host_test_crypto_android.py:160` + `requirements_android_ci.txt:21` 本机实跑失败、依赖未钉版本 | **部分成立**（实跑子项证据不足） | `python/src/requirements_android_ci.txt:21` 确为未钉版本的 `pycryptodome`（同文件 `:19`/`:23` 已钉）；`:160-171` 断言 `-OO→ctypes`、`-O→cffi`；本机只读确认 `pycryptodome 4.7.0`、`Crypto.Util._raw_api.backend == 'cffi'`；**未实跑该脚本**（会建临时目录/子进程），故"实跑 FAIL、exit 1"证据不足 | 把"本机已复现失败"改为"本机 4.7.0 默认后端为 cffi，断言要求 `-OO→ctypes`，新鲜安装存在确定红风险（未实跑）" | P1 维持（CI 5 道门之一） |
| P1-30 | `tests/android/run_all.py:96-110` `--apk` 只传 regress、失败仍继续 | **成立** | `:96-99` 只有 regress 带 `--apk`；`:101-108` grid/lifecycle 不带（两者都支持 `--apk`：`test_device_grid_layout.py:141`、`test_device_lifecycle.py:1027-1031`）；`:99-110` 无 early return | 维持 | P1 维持 |
| P1-31 | `test_apk_static.py:158-171` 默认选到 `-wsa` 包 | **成立** | `:162-171` 只过滤 `x86_64`、无 `-wsa` 排除、取 max(mtime)；`cpp/dist` 最新含 x86_64 的是 `JMComic-Qt-1.01-x86_64-nomodels-wsa.apk`（12-14 17:29）；**报告未提**：`run_all.py:31-34` 明确排除 `-wsa` → 两个入口默认选到不同 APK | 维持 + 补两入口选包不一致 | P1 维持 |
| P1-32 | `test_apk_static.py:610-644,41-43` debug 证书可通过、DN 正则不匹配、ABI 写死 | **成立**（本次已实证） | 实跑 `apksigner verify --print-certs` → 输出 `V3.0 Signer: certificate DN: C=US, O=Android, CN=Android Debug`；`:626` 正则 `Signer #1 certificate DN:` 不匹配 → `cert=unknown`；`:628 signature_ok = rc==0 and v23_ok` → 证书 DN 不参与判定，debug 证书必然通过；`:42-43 EXPECTED_ABIS/NATIVE_CODE = {"x86_64"}`，无 `--abi` 参数 | 维持；报告关于 apksigner 输出格式的主张本次已实证（原报告该子项此前属"未复核"） | P1 维持 |
| P1-33 | `test_device_lifecycle.py` 旋转/PSS 弱断言、非 regress 污染 | **部分成立** | 旋转：`:911-920` 确为 put+sleep+alive，但 `RotationGuard.put():735-754` 还校验 `settings put` rc 与 `settings get` 回读 → 准确表述是"未断言实际屏幕方向 / Activity 重建"；PSS：`:645-662` 只判 `>0` 与 `<=PSS_LIMIT_KB`，无首末增量；非 regress：`:396-400` `am start` 无 `jm.args`，走真实网络与真实配置目录 | 旋转子项表述修正；其余维持 | P1 维持 |
| P1-34 | `test_device_network_stress.py:70-76` 广播返回值被忽略 | **成立** | `:71` 返回值未赋值未判 rc；`:72-76` 只 pidof + `topResumedActivity` 子串 | 维持 | P1 维持 |
| P1-35 | 12 个 UI host test 缺 PySide6 直接 `exit(0)` | **成立**（12 个文件与行号全部核对无误） | `app_state:28-30`、`download_card:30-32`、`input_focus:47-49`、`proxy_dropdowns:31-33`、`proxy_list_layout:32-34`、`search_popup:43-45`、`spin_focus:43-45`、`sr_layout:26-28`、`sr_model_list:32-34`、`table_touch:43-45`、`tap_gate:45-47`、`widget_guard_audit:33-35`；捕获 `Exception`（非 `ImportError`）；均不在 `android.yml` | 维持；补"当前不在 CI，接入即假绿" | P1 维持 |
| P1-36 | 26 个 host test 多数无 runner；`wsl_run_host_test.sh:24` 只跑 sr_qnn；`check_pybundle_align.py` 全仓无调用 | **部分成立**（含 1 条不成立子结论） | `android.yml:65-79` 5 道门成立；`wsl_run_host_test.sh` 只有 22 行，执行行是 `:21`（报告写 `:24` 越界），且 `:22` 只 echo 不 `exit $?` → **恒 0**；**"check_pybundle_align 全仓无调用"不成立**：`cpp/tools/c1_w7_regression.sh:317` 有调用（`\|\| true`）；**报告漏报**：`python/android/tools/wsl_run_smoke.sh:71-100` 是本地 runner，覆盖 smoke + check_interfaces + 12 个 host test 并聚合退出码 | 删除"全仓无调用"；`wsl_run_host_test.sh:24`→`:21` 并指出恒 0；"多数无 runner"改为"无 CI runner，本地有 wsl_run_smoke.sh 覆盖 12 个" | P1 维持 |

---

## 3. P2 复核表（原报告 §4.3，39 条）

| 结论ID | 原结论 | 复核判断 | 依据 | 建议修正 | 建议级别 |
|---|---|---|---|---|---|
| P2-01 | `test_sr_vulkan.cpp:217-228,390-391` 条件性假通过 | **部分成立** | `:217-228` 成立（缺模型 → `Skip` → `return g_fail?1:0`）；**`:390-391` 与主张无关**（那是 VK-09 断言），相关行应为 `:220-221`、`:226-227`；"全 SKIP"不准：`:159-215` 的 VK-00..04 已真实执行，汇总行含 SKIP 计数；补充：`:219`/`:225` 的 Skip 标签写 `VK-05..VK-09`，实际还跳过 VK-10/VK-11/VK-E01/VK-E02 | 行号改 `:220-221`/`:226-227`；表述改"VK-05 起被跳过、退出码 0（汇总有 SKIP 计数）" | P2 维持 |
| P2-02 | `run_host_tests.sh` 整体仍缺多个 CMake 目标 | **成立** | `CMakeLists.txt` 共 19 个 `add_executable`（与 build-win 19 个 exe 一致）；脚本 `:60-67` 只覆盖 10 个；**差集 9 个**：`host_test_api_parity`、`host_test_config_lock`、`test_category_api_parse`、`test_login_request`、`test_local_favorites`、`test_qml_viewmodels`、`test_reader_vm`、`test_batch_sr`、`test_sr_vulkan` | 补差集名单；指出 `host_test_api_parity` 是唯一离线覆盖 P0-1 重试预算的目标 | P2 维持（若 P0-01 修好应升 P1） |
| P2-03 | `host_tests/CMakeLists.txt:558-559,620-621,655-656,689-690` 硬编码 Qt 6.12.0 私有头 | **成立** | 四处行号全部命中；`test_qml_viewmodels.cpp:70` 用 `qzipwriter_p.h`；补充：`:10 find_package(Qt6 6.5 REQUIRED ...)` 声明最低 6.5 却硬编码 6.12.0 → 换任何非 6.12.0 即构建失败 | 维持 + 补版本矛盾 | P2 维持 |
| P2-04 | `host_test_net_client.cpp:242-253,264-268` 脆弱（`.invalid` 期望 DnsError / TLS 接受 TimeOut） | **成立** | `:242-253` 单一 DnsError 期望；`:255-268` TLS 三选一（含 TimeOut）；补充：`:142` 已 `setApplicationProxy(NoProxy)` 排除系统代理 | 补"代理干扰已排除，剩余脆弱点是 DNS 环境" | P2 维持 |
| P2-05 | `test_qml_viewmodels.cpp:342-350,501-542,2337` 弱/恒真/名实不符 | **成立** | `:342-350` 第二次 `loadTree()` 断言无法区分"被守卫挡住"与"又发一次"；`:501-516`/`:533-542` 标题与实际断言不符（自承"清空 categories_ 做不到"）；`:2337 CHECK(s.cacheFiles() >= 0)` 恒真（`vm_settings.cpp:196-199` 返回非负计数）；补充：`:381-383` 的 `treeLoaded_` 守卫已被真验证 | 维持 + 补"在飞中"这一支未验证 | P2 维持 |
| P2-06 | `test_sr_nas.cpp:188-193` 的 `alsoBundled` 语义已 `Q_UNUSED` | **部分成立** | 文件名应为 `host_test_sr_nas.cpp`（报告写 `test_sr_nas.cpp` 不存在）；`Q_UNUSED(alsoBundled)` 在 `sr_plugin.cpp:635`（报告写 `:634`）；alsoBundled 维度确无价值，但同文件 `:149-169` 的 traversal 用例与"受管目录外不删"仍有安全回归价值 | 文件名/行号修正；表述改"alsoBundled 维度无价值，路径约束维度仍有价值" | **P3** |
| P2-07 | `host_test_sr_nas.cpp` 未测 `ParseManifest` 异常 / Install sha / NasStore 畸形 XML | **成立** | 只调 `ParseManifest` 两次（`:127`、`:141`）且 baseUrl 入参均为 `nullptr`；host_tests 全目录无 `SrPlugin::Install` 调用；`NasStore` 只喂良构 XML（`:100-112`、`:197-232`），`ui/nas_store.cpp:598` 的 `xr.hasError()` 分支未覆盖 | 维持 | P2 维持 |
| P2-08 | `host_test_update.cpp` 中 `ParseConfig/IsNewer/VersionWeight/Check/RotateBase` 零覆盖、`DownloadPackage` 拒绝分支未测 | **成立**（范围更大） | 对整个 host_tests 目录 grep `VersionWeight/IsNewer/ParseConfig/ParseVersionText/UpdateChecker::Check/FetchConfig` 零命中；`update_checker.cpp:466-491` 五个入参守卫分支未触发；**补充（正向）**：`/badsha`（`:323-328`）、`/trunc`（`:340-344`）、`/status0`（`:356-360`）、`/cancel`（`:372-384`）已覆盖 → 缺口仅在入参守卫 | 零覆盖范围从单文件扩大到整个 host_tests；注明网络期失败分支已覆盖 | P2 维持 |
| P2-09 | `host_test_account.cpp` 缺换域名重试 / 无 toastr 2xx / 500/404 / 转义引号 | **成立** | `:389 SetBases({server.BaseUrl()})` 只有一个 base → `jm_account.cpp:231` 的 `tried+1 < bases_.size()` 永不成立；服务端 POST 全回 200+toastr；`Toastr()` 直接拼接引号且 message 均无引号 | 维持 | P2 维持 |
| P2-10 | `host_test_net_client.cpp` 只测 QNAM 直连 HTTP，NodeHttp/QUIC/代理/重定向/HTTPS/截断未测 | **部分成立**（含 1 条不成立子结论） | 成立：host_tests 无 `connectIp` 赋值、无本地 HTTPS 成功用例、无重定向用例、代理只校验字段；**"截断未测"不成立**：`:187-197` 就是 `maxBytes 截断` 用例（`req.maxBytes=128` → `r.truncated && bodyLen==128`）；**"只测 QNAM 直连 HTTP"需限定**：`host_test_account.cpp:389`、`host_test_update.cpp`、`host_test_sr_nas.cpp:266-270` 都真实驱动 `node_http.cpp` 明文 TCP 分支；`host_test_api_parity.cpp:230-231` 主动关 H3 | 删除"截断未测"；把"NodeHttp 未测"限定为单文件层面 | P2 维持 |
| P2-11 | `Regression.qml:596-644,726-746` 帧时序脆弱 | **成立** | `:618` 采样 `durationFast*0.4`；Toast：toast-2 到期 T0+750、断言在 T0+720 → 30ms 余量；toast-1 退出兜底 T0+680 vs 断言 T0+620 → 40ms 余量；`:72-78 busyProbe` 在 x/y=-1000 | 维持 | P2 维持 |
| P2-12 | `TestReaderGif.qml:174-185,269-287` 160ms 帧号 + 硬编码 Qt 文案 | **成立** | `:182-184` 断言 `frameA !== frameB`、`:185 wait=160`；夹具 `:121` 帧间隔 100ms → 仅 60ms 余量；硬编码文案另见 `:95-107`（报告未列） | 维持 + 补第三处硬编码 | P2 维持 |
| P2-13 | `TestReaderFullscreen.qml` 真实窗口 visibility / FS-11 精确相等 / FS-10b 无条件 skip | **成立** | 多处读写 `ctx.host.visibility`；`:290-294` 精确相等；`TestDetailExtras.qml:81-84` 容差 `<=32`；`:265-276` FS-10b 在 `:271-273` 无条件 `Regress.skip`；`:61-71` Android/夹具缺失整套 SKIP | 维持 | P2 维持 |
| P2-14 | `Regression.qml:476-495` 重写产品列数公式 + 600 阈值 | **成立**（行号偏移） | `:476-478` 复刻公式；阈值实际在 `ComicGrid.qml:28`（报告写 `:30-33` 是 columns/cellWidth）；`RegressionGrid.qml:25-30,88-103` 确用真实 ComicGrid → 属"镜像断言" | 行号修正；补"产品与测试一起漂移则漏检" | P2 维持 |
| P2-15 | `TestReaderAutoScroll.qml:129-131,222-237` 脆弱夹具 | **成立**（首个行号错误） | 正确锚点是 `:222-237`（`:229-233` 断言 `unitSize===2 && unitCount===2`）；`:129-131` 属 AS-02（`contentY > 0`），与该结论无关；`regression.cpp:283-288` 4 级 cdUp、`:304-310` 取前 3 张、`:300-301` 内嵌兜底恰 3 张 | 行号修正为 `:222-237` | P2 维持 |
| P2-16 | `Regression.qml:1381-1415,1311-1327` 空白输入只查 query / expireSession 直发信号 / 未测 401 与 session.ini | **部分成立** | 成立：`:1387` 只断言 `Search.query` 未变，`takeApiLogs()`/`apiIdle()` 在 QML 侧 0 调用；`:1311-1327` 用 `Regress.fakeSession`（`regression.cpp:196-204` 直写 UserSession）；全仓无 session.ini 断言；**不成立部分**：`:1405-1415` 确实断言了 401 分支（loggedIn=false、avs 保留、`expiredReason==="401"`） | 改为"未测**真实 HTTP 401 → SessionExpired 的映射**"，而非"未测 401 分支" | P2 维持 |
| P2-17 | `Regression.qml:1173-1227` 自建 ConfirmDialog + 自增计数器 | **成立** | `:109-116`（`:115 onConfirmed: root.confirmedCount += 1`）、`:1209-1219` 断言自增；真实对话框只在 `:836-870` 开关查焦点，从未点确认 | 维持 + 补"产品 onConfirmed→业务动作链路无覆盖" | P2 维持 |
| P2-18 | `main.cpp:261` 用 `regressOpt`，`--regress-suite/--gridcheck` 仍开自动降级 | **部分成立**（缺陷真实但默认不可触发） | `:261 SetAutoDegradeEnabled(!parser.isSet(regressOpt))`，而 `regressMode`（`:199-200`）含 suite/gridcheck；但 `:209-215` 强制 `QT_QUICK_BACKEND=software` → `:256-260 lowPerf=true` → `Main.qml:133` perfProbe 不启动 → 默认门禁配置下降级路径不可达 | 建议改 `!regressMode`；**降级**（仅在显式覆盖 `QT_QUICK_BACKEND/QSG_RENDER_LOOP` 时可触发） | **P3** |
| P2-19 | `TestApiParityUi.qml:18-56` 弱断言 | **成立** | 只 `open*ForTest` + 无警告 + `Detail.liked === false`（`vm_detail.cpp:230-234 open()` 的复位默认值） | 维持 | P2 维持 |
| P2-20 | `test_desktop_upgrade.ps1:12-13,480-481` 文档与夹具不符 | **成立** | 头部称验证 themeMode/fontScale/recent；夹具 `:480` 仅 theme/apiLine/http3；`recent` 全脚本只出现在注释；`themeMode/fontScale` 仅在 case4 夹具 `:577` 且无断言 | 维持 | P2 维持 |
| P2-21 | `test_desktop_window_events.ps1:12-16,19-22` 假测试/脆弱 | **成立** | `:12-14` else 分支里 `$h` 必为 Zero → `PostMessage` 无效；`:19-20 Chk 'multi-monitor available' $true` 恒真；`:22` sleep 恒 SKIP；`:16` 只判 `WaitForExit` | 维持 | P2 维持 |
| P2-22 | `test_desktop_multimonitor.ps1:4,6,15-20` 假测试 | **成立** | `:4` `<2` 屏 SKIP exit 0；`:6` 硬编码用户路径；`:15-19` 只判 `SetWindowPos` 返回 + 存活，无 `GetWindowRect`/`MonitorFromWindow` | 维持 | P2 维持 |
| P2-23 | `test_desktop_disk_quota.ps1:4-8,33-35` 从未运行/弱 | **成立** | `:4-6` 管理员门 exit 2；`:7`/`:10` 硬编码个人路径；`:12` 固定 `X:`；`:33-35` 两个 Chk 之间无任何 `Start-Sleep` | 维持 | P2 维持 |
| P2-24 | `test_hyperv_sleep_wake.ps1` 无用测试 | **成立** | 全文件 62 行无 exe/JMComic 引用；`:15-16`、`:29-32` SKIP exit 0；`:57-60` `-SkipHeartbeat` 时 `$okHb=$true` | 维持 | P2 维持 |
| P2-25 | `test_desktop_packaging.py:33,39,46-51` 脆弱/低价值 | **成立** | `:33-34` 默认 exe 相对 CWD；`:39` 硬编码 `C:\Qt\6.12.0`；`:46-51` 签名只 print 不进 checks；全脚本不涉及 `dist/` | 维持 | P2 维持 |
| P2-26 | `test_startup_wiring.py:59-61,88-98` 弱静态 | **成立** | `:60-61` 任一行含 `initialItem:` 即过；`:34-39` 只读 `AppShell.qml`；`:88-98`、`:110-117` 是对其它测试文件的子串自证 | 维持；补"`:102-118 check_windowed_tests_do_not_mask` 与 anim:217 同属自证模式" | P2 维持 |
| P2-27 | `test_anim_scene_coverage.py` 与 `test_desktop_motion_a11y.py` 约 50 项重复 | **成立**（数字需更正） | 实跑 `checks=84` 与 `checks=73` 全 PASS；逐项映射：motion 73 项中 **68 项（93%）** 在 anim 有对应，仅 5 项为 motion 独有，23 项断言完全相同；`anim:217-218` 确为"检查另一测试文件存在"的自证 | "约 50 项"改为"68/73（93%），仅 5 项独有" | P2 维持 |
| P2-28 | `test_desktop_accessibility_i18n.py:12-41` 静态冒充行为 | **成立**（数字可复现） | 只读统计：70 个 qml 拼接后 `qsTr(` = 839；`jmcomic_en_US.ts` 的 `<message>` = 411、`<translation` = 411、`unfinished` = 0；测试只有 `qs>=50`、`acc>0`（恒真）、`unfinished==0`，无覆盖率断言；实跑 11/11 | 维持 + 补"`:15 acc>0` 为恒真断言" | P2 维持 |
| P2-29 | 桌面/qml/tool 脚本硬编码 Qt 路径 | **成立**（文件名需更正） | `lifecycle:45-46`、`upgrade:47-48`、`startup_idle:18-19`、`regress_matrix:17`（有 QTDIR 回退）`:21`（无回退）、`run-sr-vulkan-test.ps1:30-31` 全部命中；**`test_desktop_comic_grid.ps1` 不存在**，实际为 `test_comic_grid_layout.ps1:9`；另 `window_events:2`、`multimonitor:5`、`disk_quota:9`、`concurrent_instances:2` 也硬编码 | 文件名修正 + 补 4 处未列位置 | P2 维持 |
| P2-30 | `test_device_permissions.py:6,48-70` 待真机复核/脆弱 | **部分成立** | 代码事实全部成立（`:48-50` 无可撤销权限返回 2、`:53-54` 硬编码 QtActivity、`:60` 全文子串、全文仅 `:62 logcat -d` 无 `-c`）；"当前 APK 声明 READ/WRITE""安卓 14 权限模型"属真机结论 → **证据不足** | 维持代码级判断，真机子项标"待验证" | P2 维持 |
| P2-31 | `test_device_lifecycle.py:1097-1104` / `test_device_grid_layout.py:56-70,184` 环境归类与魔法数 | **成立** | 包未安装走 `resolve_launcher()` 失败 → `main:1099-1101` 记 aborted → `:1142-1144 return 1`（非 2）；grid `:65-69` 把 timeout/非 0 都归 PreconditionError → exit 2；`:184 len(grid_ok) < 28`，实际 `[GRID]` 断言 = 7 宽度 × 5 = **35** | 维持；补"28 比实际低 7 → 允许静默丢失 7 条断言" | P2 维持 |
| P2-32 | `test_device_regress.py:58-62,698-714` 无用正则/弱 | **部分成立** | `"QML error"` 全仓无产出点（恒真）成立；`AndroidRuntime.*FATAL` 与 `FATAL EXCEPTION` 同行冗余但非完全覆盖；**两正则都漏 native `Fatal signal 11`**；`:706 sleep(0.5)` 成立；**报告未提**：`:773-778` finally 重抓的 logcat 只落盘，`checks` 已在 `:729-736` 用旧文本算完 | 补"漏 native crash/ANR"与"收尾崩溃不判定" | P2 维持 |
| P2-33 | `test_shared_net_faults.py:17-33` 孤立 + 脆弱 | **部分成立**（含 1 条不成立子结论） | 无调用方（全仓 grep 仅 docs 命中）、`:33` 只判 returncode 成立；**"Windows 编译器路径无 `os.name` 判断"不成立**：`:16 if os.name == "nt":` 已守卫 `:17-19`，真正无守卫的是 `:20-24` 的 cfg（`CMAKE_PREFIX_PATH/CMAKE_C_COMPILER/CMAKE_MAKE_PROGRAM` 硬编码） | 改为"cfg 跨平台化"而非"os.name 缺失" | P2 维持 |
| P2-34 | `cpp/tools/account_mock_server.py:43-52,68-69,94` 恒 200/单线程/不校验 Content-Type/无引用 | **成立**（行号偏移 1） | `:46 send_response(200)` 恒 200；`:67-69` 只读 Content-Length；`HTTPServer` 在 `:95`（报告写 `:94` 是 port 解析）；全仓 grep 仅自身 docstring 与 docs | `:94`→`:95` | P2 维持 |
| P2-35 | `cpp/tools/update_mock_server.py:28-35` 仅 3 路径 200/404 | **成立** | `:28/:30/:32` 三条 200、`:34-35` else 404；全文件 49 行无故障注入/延迟/截断/状态码参数 | 维持 | P2 维持 |
| P2-36 | `Prepare-TestData.ps1:5` / `gen_testdata.py:31-63` / `.gitignore:232` | **成立** | `:5` 默认路径为作者本机；`:60-63` 静默生成 12 页；`.gitignore:232 tools/e2e/testdata/` 命中；**补充**：`:54-59` 真实目录时复制**全部**页（无 26 上限），与 `Run-Plan.ps1:116,231` 硬编码 `pages=26` 无契约 | 补"生成器与 A2/B11e 的 pages=26 无契约" | P2 维持 |
| P2-37 | `smoke_test_android.py:300-306,888-906` 清单单向子集 + 真实时钟 | **成立** | `:302-305` 只查"清单 ⊆ 常量"；实测 `models.txt` 非注释 44 条、`ModelNames` 49 条、缺 5 个 `WAIFU2X_PHOTO_*` 仍 PASS；`:888-906` 用 `time.time()` | 维持；补"建议加常量 ⊆ 清单反向断言" | P2 维持 |
| P2-38 | `host_test_download_card.py:71-78,222,298` 不隔离 | **成立** | `:72-73` 真 `DownloadView`；`python/src/view/download/download_db.py:15` 走 `Setting.GetStatePath()` 真实 `download.db`；`:222 RemoveRecord`；`:298` 写 `python/android/build_logs/` PNG | 维持 | P2 维持 |
| P2-39 | `test_device_network_stress.py:36-37,78-79` `adb emu` 无守卫 / 被 kill 不恢复 | **部分成立** | `:36-37` 确用 `adb emu`，tests/android 下无 `ro.kernel.qemu` 守卫；`:77-79` finally 不覆盖 SIGKILL；**补充**：真机时 `adb emu` 失败被忽略 → `:38-40` 首条 check 必 FAIL → **exit 1**（与 docstring 的"2 环境"归类不符） | 补"真机归类错误" | P2 维持 |

---

## 4. P3 复核表（原报告 §4.4，23 条）

| 结论ID | 原结论 | 复核判断 | 依据 | 建议修正 | 建议级别 |
|---|---|---|---|---|---|
| P3-01 | `run_api_parity.py:68-141` 其余 20 条静态与 C++ 行为断言重复 | **部分成立**（重复量被夸大 + 行号错） | 逐项对照 `host_test_api_parity.cpp`：行为级重复约 **9-10 项**（kAppVersion、retries=0×2、图片头常量、NormalizeId、BOM、打卡文案、liked/series_id、allow_redirect 等），不重复约 8 项，部分 2 项；**与空白格式绑定的是 `:76-77`**（`count("512 * 1024, true,\n                0);")`，16 空格缩进写死），不是报告写的 `:87-92`；`'liked' in vm_detail.h` 注释即可满足成立（`vm_detail.h:29`）；**补充**：`:93-94` 的 `"Accept-Language" in jm_crypto_h` 唯一命中是 `jm_crypto.h:39` 注释行 | 行号改 `:76-77`；"20 条重复"改为"约 9-10 条行为级重复" | P3 维持 |
| P3-02 | `run_api_parity.py:37-40,57-65` 可移植性 | **成立** | `:37-40` 四个硬编码 Qt/MinGW 路径；`:51-52` `read()` 无 try 直接抛；补充 `:52 errors="replace"` 会静默吞编码错误 | 维持 | P3 维持 |
| P3-03 | `tests/android/run_all.py:7,67-73` 文档/健壮性 | **成立** | `:7` docstring 提 `--require-device`，`add_argument` 仅 `:68-72` 五个参数；`run_script():48-57` 无 `TimeoutExpired` 捕获 | 维持 | P3 维持 |
| P3-04 | `test_device_permissions.py:27` `--timeout` 未使用 | **成立** | `:27` 定义后全文无 `a.timeout` 使用 | 维持 | P3 维持 |
| P3-05 | `test_device_regress.py:60` 重复正则 | **成立**（表述微调） | `:59`/`:60` 两条在 logcat brief 格式下同命中，实践中冗余 | 表述改"同行冗余" | P3 维持 |
| P3-06 | 多份 `docs/*_report_*.md` 过期 | **成立**（全部核实） | `docs/cpp_ui_qml_migration.md:109` 写 `PASS 108 / FAIL 0 / SKIP 4`（实测日志 `PASS 625 / FAIL 0 / SKIP 5`）；`docs/api_parity_test_report_2026-12-14.md:194` 写 `静态门禁 23/23`（实测 22/23）；`docs/desktop_test_report_2026-12-11.md:15` 写 suite PASS（实测 security scan FAIL）；`docs/test_coverage_gap_2026-12-11.md:51` 称 `--parse-*` 已接入 `run_host_tests.sh`（`:67` 四项被 `\n` 破坏） | 维持 | P3 维持 |
| P3-07 | `test_login_request.cpp:75,86` 重复 | **成立** | `:74-75` 与 `:85-86` 表达式逐字相同 `Result(true,false,200)` | 维持 | P3 维持 |
| P3-08 | `host_test_jm_crypto.cpp:161` 空图→空图恒真 | **成立** | `:161` 断言 `Descramble(QImage(),4).isNull()`；`jm_crypto.cpp:231-234` 守卫复述，且即使删守卫 `:239-240`/`:255-257` 仍返回空图 → 断言无法失败 | 维持 | P3 维持 |
| P3-09 | `smoke_test_android.py:371` 恒真 | **成立** | `:371 assert sess.curl_options is not None or True` | 维持 | P3 维持 |
| P3-10 | `host_test_spin_focus.py:291` 恒真 | **成立** | `:291 ... hasSelectedText() or True` | 维持 | P3 维持 |
| P3-11 | `host_test_file_dialog.py:388` 弱断言 | **部分成立** | `:388 isVisible() or text()` 确为弱断言，但 `:390-391` 紧接着断言了内容 → 实为冗余而非漏判 | 降为"冗余断言（`:390` 已覆盖内容）" | P3（清理项） |
| P3-12 | `host_test_crypto_android.py:93,143,161` 弱断言/无超时 | **成立** | `:93` 只查 `find_library is not None`；`:143-144`、`:161-162` 两次 `subprocess.run` 均无 timeout | 维持；`:161` 所在函数是 `android.yml` 已定义的 5 道门之一（本阶段 CI 未开启，恢复后立即生效） | **P2（升级理由：属既定 CI 门禁项，且无 `subprocess` timeout → 挂死风险）** |
| P3-13 | `check_interfaces.py:61-92` 无"解析数>0"守卫 | **成立** | `Main():61-92` 正则全失配时三个循环不产生 errors → `:84-85` 打印"已检查: C 声明 0 个" → `:91` 打印通过 → `return 0`；`:73-78` 只比参数个数 | 维持；这是 `android.yml` 的第 1 道门，解析 0 个也绿 | **P2（升级理由：既定 CI 首道门，解析 0 个也绿）** |
| P3-14 | `host_test_cache_dir.py:122` 平台脆弱 | **成立** | `:122` 断言 `NormalizeLocalPath("  /tmp/x/../y  ") == os.path.normpath("/tmp/y")`；`platform_mobile.py:244-259` 对非绝对路径返回 `""`，Windows 下 `normpath` 把 `/` 转 `\` → 必失败；`:127 IsInternalDataPath` 同样失败 | 维持 + 补 `:127` | P3 维持 |
| P3-15 | `host_test_sr_proc.py:12` 脆弱 | **成立** | `:12 SRC = os.environ.get("SRC", "/root/jmcomic-build/src")` | 维持 | P3 维持 |
| P3-16 | `host_test_home_grid.py:59-69` 重复/脆弱 | **成立**（表述微调） | `:62/:65` 用 `visualItemRect`；`smoke_test_android.py:695-697` 注释判其不可靠；覆盖与 smoke `:647-708` 重叠 | "重复"改为"覆盖重叠" | P3 维持 |
| P3-17 | `host_test_gpu_layer.py:60-66,114-121` 低价值 | **成立**（需微调） | `:62-66`、`:116-121` 为源码字符串禁令；`:86-111` 常量算术；补充：`:51-57`、`:69` 确有运行期探测（shader 列表 / `GpuAvailable()`），但无真实 GPU 渲染结果断言 | "无真 GPU"改为"无真实 GPU 渲染结果断言" | P3 维持 |
| P3-18 | `cpp/tools/onnx_*.py`（4 个）非测试资产 | **成立** | `onnx_dump_model.py`(50 行)、`onnx_ops_inventory.py`(134)、`onnx_ref_numpy.py`(363)、`onnx_shape_infer.py`(147)；四者 `assert`/`raise AssertionError`/`golden` 命中均为 0 | 维持 | P3 维持 |
| P3-19 | `cpp/tools/apk_repack.py:177-206` 重复弱检查 | **成立** | `:186-188` 只遍历 `lib/**.so`，空包 `bad` 为空 → `:206 return 0`；与 `check_ui_apk_16kb.py:31,67-73,102,132,145` 逻辑重复 | 维持 | P3 维持 |
| P3-20 | `tools/run-opencode.ps1:14-15,21-22,74-88` 非测试/执行链 | **成立**（路径错误） | 实际路径为 `tools/e2e/run-opencode.ps1`；`:14`/`:15`/`:21` 固定路径；`:22` 杀光所有 opencode；`:74-78` 计算 TIMEOUT/QUOTA 但全文件 88 行无任何 `exit` → 一律 0 | 路径改 `tools/e2e/run-opencode.ps1` | P3 维持 |
| P3-21 | `regression.cpp:35-37` 注释 180s vs `kWatchdogMs=600000`；`regress_matrix.ps1:72` 无外部超时 | **成立** | `:35-37` 注释"放宽到 180s"、常量 600000；`regress_matrix.ps1:72-73` `Start-Process -Wait` 无超时，9 次运行最坏 9×600s | 维持 | P3 维持 |
| P3-22 | `Regression.qml:510-525,441-447` gridcheck/suite 不验隔离、`expectDark` 自证 | **成立** | `:510-515` gridOnly 的 blockNetwork 步骤 verify 为 null；`:517-526` suite 只验 `apiDomain`；`:441-447` 用 `Theme.dark` 断言 `Theme.dark` | 维持；补"隔离本身仍由 `main.cpp:219-220 UseIsolatedConfig()` 强制，只是无断言保护" | P3 维持 |
| P3-23 | `regression.h` 死代码（`simulateAlbumFailedForTest`/`lastQueryForTest`/`TestProxyType.qml:20,58 toastCount`） | **部分成立**（归属文件错） | `simulateAlbumFailedForTest` 在 `vm_detail.h:67`/`vm_detail.cpp:174-179`（QML 0 调用）；`lastQueryForTest` 在 `vm_search.h:66`/`vm_search.cpp:145`（0 调用）；`TestProxyType.qml:20/:24/:58` 声明并置 0 但从不读取；**`regression.h` 里真正的死代码是 `emitSearchReady`（`:66-67`）与 `apiIdle`（`:113`）** | 归属修正；补两个真正的 regression.h 死符号 | P3 维持 |

---

## 5. 报告级结论复核

### 5.1 §1 资产盘点与 §2 总体结论

| 结论ID | 原结论 | 复核判断 | 依据 | 建议修正 | 建议级别 |
|---|---|---|---|---|---|
| G-01 | C++ 宿主测试 19 个二进制 | **成立** | `host_tests/CMakeLists.txt` 19 个 `add_executable`；`build-win` 实有 19 个 exe | — | — |
| G-02 | 默认 `--regress` 只调 15/17 套件 | **成立** | 见 P0-11 | — | — |
| G-03 | `tests/desktop/run_all.ps1` 只调 6/17 | **成立** | 见 P1-23（18 个文件含 run_all，差集 11） | — | — |
| G-04 | `tests/android` 8 + `api_parity` 1 个脚本 | **成立** | `tests/android` 实有 8 个 `.py`（含 run_all）；`run_all.py` 只调 4 个，差集 3 个（network_stress / permissions / shared_net_faults） | — | — |
| G-05 | "CI 仅 `android.yml` 在本分支运行" | **需修正**（并降级） | `android.yml:14-19` 仅 main 分支 push/PR → 当前分支 push 不触发；且 `origin` 非 `tonquer/JMComic-qt`，`CI.yml`/`release.yml` 全部 job 跳过 → 本仓库当前**确实零 CI**；但项目已明确"完工前不开启 CI"，故这是阶段状态 | 改为"本仓库当前零 CI，属完工前既定状态；完工后需恢复触发条件" | **P3** |
| G-06 | `host_test_api_parity` 离线实测 `PASS 64 / FAIL 0` | **成立**（本机复跑） | 实跑 `host_test_api_parity.exe` → `ALL PASS`、`PASS 64 / FAIL 0`、exit 0 | — | — |
| G-07 | `--regress-suite api-parity-ui` 15 条 / `reader-sr` 28 条通过 | **证据一致（未复跑）** | 静态计数自洽：`TestApiParityUi.qml` 14 处 `Regress.check` + 阻断断言 1 = 15；`TestReaderSr.qml` 27 处 + 1 = 28；本次未启动 GUI 复跑 | 标注为"与静态计数自洽，未复跑" | — |
| G-08 | `test_desktop_concurrent_instances.ps1` 实测通过且有效（§2.1、§5.2 注、§9.1） | **不成立**（本次实跑失败） | 实跑该脚本 → `FAIL instance2: alive=False window=False`、`EXIT=1`；最小复现（隔离配置 + 两实例 `--page home`）：第二实例 stderr 输出 `single-instance: 已有实例在运行，已请求显示主窗口` 后立即退出；根因 `main.cpp:228-234` + `single_instance.cpp:15-20`（server name 由 ConfigDir 决定，两实例同名）；单实例由 `1cbeb12`（2026-12-13）引入，exe 构建于 2026-12-14 22:34（字节中可检出 `SingleInstance`/`TryActivateExisting`/`StartServer` 符号）；**且该测试已变成竞态**：若第二实例在第一实例 `main.cpp:345 StartServer` 之前完成启动则可并存（本次探针 1 存活、探针 2 退出）；脚本 `:37` 的 NOTE"single-instance is NOT implemented"已失真 | 删除"实测通过/有效"表述，改为"当前 HEAD 必然失败或竞态通过"；建议改用不同 config 目录或 `--regress` 绕过单实例 | **P0（报告级误报）** |
| G-09 | `test_desktop_upgrade.ps1` 证据质量较高 | **部分成立** | 迁移/备份/回滚黑盒部分确实有效；但 stderr 从不扫描（P1-18）、`Stop-JmApp` 不判失败、case5 隔离/备份只 INFO | 改为"迁移/备份路径证据较强，崩溃与隔离断言缺失" | P2 |
| G-10 | `run_host_tests.sh:64/67` 形成假绿 | **需限定** | 脚本整体因 MISSING 置 `FAILED=1` 而**必然 exit 1（恒红）**；假绿发生在 `host_test_jm_api` 单二进制层（真网搜索返回 `ALL PASS`/exit 0） | 区分"runner 恒红"与"单二进制假绿" | P0 |
| G-11 | `run_api_parity.py` 静态门禁 `22/23` | **成立**（本机复跑 23 项 1 失败） | 见 P0-05 | — | — |
| G-12 | 文档漂移 4 条 | **成立**（全部核实） | 见 P3-06 | — | — |
| G-13 | §3.3 穷尽性假设（未做逐函数分支审计、未真机实跑） | **成立且必要** | 本次复核同样受此限制；矩阵"部分"不等于未列分支已测 | 建议在报告中显式标注"矩阵为下界" | — |
| G-14 | §5.1 假测试清单 / §5.2 无用清单 | **部分成立** | 绝大部分条目可复现；需删除/修正 3 条：§5.2 中 `concurrent_instances` 的"不属于无用或过时测试"（见 G-08）、§5.1/§4.3 中"截断未测"（见 P2-10）、§5.2 中 `check_pybundle_align.py` 孤立（见 P1-36） | 按条修正 | — |
| G-15 | §6 建议新增场景、§7 删除/合并/参数化、§8 有效性建设 | **成立（方向正确，需 3 处修正）** | 方向与本次复核一致；需修正：①§6-P0-1 应补"9 个 CMake 目标差集"与"`wsl_run_smoke.sh` 已覆盖 12 个 host test"；②"缺失返回 2"与 `main.cpp:384-393` 的 exit 2 语义冲突（见 P0-06）；③§7 建议删除的 `test_sr_nas alsoBundled` 只需改断言而非删除（见 P2-06） | 按条修正 | — |
| G-16 | §9.1 复核记录 | **大部分可复现，1 条需更正** | 已复现：security scan（FAIL 8 hits）、api_parity 静态（22/23）、api_parity C++（PASS 64）、batch_sr（SKIP→PASS 37/exit 0）、回归日志（PASS 625/0/5）；**需更正**：`test_desktop_concurrent_instances.ps1` 的 PASS 记录（本次为 FAIL）；未复跑：`test_sr_vulkan`、`reader-sr`/`api-parity-ui` GUI 套件、`host_test_crypto_android` 实跑 | 更正 concurrent_instances 记录；其余标注复现状态 | — |

### 5.2 §3.2 场景—测试覆盖矩阵（18 行）复核

| 结论ID | 原结论（覆盖状态） | 复核判断 | 依据（要点） | 建议修正 | 建议级别 |
|---|---|---|---|---|---|
| M-01 | 登录/会话：假通过/弱 | **成立** | `TestApiParityUi` 合成信号（P1-12）；无 401→Unwrap→`session.ini` 落盘；`appcontext.cpp:56-64` 的 1200ms 探测在套件中从未触发；账号切换零测试 | 维持 | 高风险维持 |
| M-02 | 非幂等写：部分/仅静态 | **部分成立** | `host_test_api_parity` 的 `RunRetryBudget` 是真行为断言（复跑 PASS 64，含 `POST /favorite attempts == 1`）；"仅静态"对 `run_api_parity.py` 成立；回滚行为确无本地双响应测试 | 区分"C++ 行为断言有效"与"Python 静态串无效" | 维持 |
| M-03 | API 解析契约：失效（runner） | **成立** | `--parse-login`（`:66`）可执行；`:67` 四项被 `\n` 破坏；空 images 换域名与 `Unwrap` 401/坏密文确无行为测试 | 维持 | 维持 |
| M-04 | 网络传输：部分 | **成立** | 见 P2-04 / P2-10；NodeHttp 在套件层面已被 account/update/sr_nas 驱动 | 修正"只测 QNAM 直连"的表述 | 维持 |
| M-05 | 下载：部分 | **成立** | 见 P1-05；续传仅判 >1KB、页 404/坏图/取消/上限/meta 损坏未测 | 维持 | 维持 |
| M-06 | 配置迁移：真覆盖 | **成立** | `host_test_data_migrator`（5 场景 32 断言）、`host_test_config_lock`（54 断言）、`test_desktop_upgrade.ps1`（32 项）；补充：`config_lock` 无 runner（差集 9 个目标之一）；多个 host test 的 `QTemporaryDir` 建在仓库 build 目录 | 维持 + 补两点 | 维持 |
| M-07 | 账号表单：真覆盖但未运行 | **成立** | 见 P2-09 | 维持 | 维持 |
| M-08 | 更新包：真覆盖但未运行 | **成立** | 见 P2-08 | 维持 | 维持 |
| M-09 | 阅读器：部分 | **成立** | 见 P1-07（RDR-E16 恒真）、P2-13（FS-10b 无条件 skip）、P2-15；`TestReaderSr` 默认不跑但静态计数 28 条自洽 | 维持 | 维持 |
| M-10 | 超分：条件/部分 | **成立**（本机复跑 batch_sr） | 缺 ORT → SKIP → exit 0 已复现；`test_sr_vulkan` 缺模型路径为条件性；QNN→Vulkan→CPU 回退、manifest 路径穿越、`persist=false` 未断言 | 维持 | 维持 |
| M-11 | 搜索/分类/详情：部分 | **成立** | 见 P1-06、P2-05、P2-16 | 维持 | 维持 |
| M-12 | 书架/收藏/本地库：部分 | **成立** | 见 P1-08；云端写操作缺失；`vm_library.cpp:663-684` 删除路径被 security scan 命中 | 维持 | 维持 |
| M-13 | 设置/偏好/多语言：仅静态/弱 | **成立** | 见 P2-28（qsTr 839 / ts 411）、P1-21、P1-22 | 维持 | 维持 |
| M-14 | Android：弱/部分 | **成立**（无设备，未实机） | 见 P1-30~P1-34、P2-30~P2-33、P2-39 | 维持；真机子项标"待验证" | 维持 |
| M-15 | 桌面：部分 | **部分成立** | 需删除"concurrent_instances 实测通过"的表述（见 G-08）；`security_scan` 当前红（本机复跑）；`disk_quota/multimonitor` 基本 SKIP；11 个脚本不入 runner | 修正 concurrent_instances 条目 | 维持 |
| M-16 | 安全基线：当前 FAIL/弱 | **成立**（本机复跑 + apksigner 实证） | security scan FAIL 8 hits；默认 APK `CN=Android Debug` 仍可通过（`:628` 不判 DN）；`:626` 正则与实测输出不匹配；不查 `exported`/`allowBackup` | 维持 | 维持 |
| M-17 | 历史缺陷回归：部分 | **成立** | 分散在 `host_test_jm_crypto`/`data_migrator`/`test_sr_vulkan`；无"缺陷→用例"追溯清单 | 维持 | 维持 |
| M-18 | 离线/隔离保证：部分 | **成立且更严重** | 见 P0-12：DoH/ECH 默认开、blockNetwork 时机偏晚、死端口应用代理被进程级工厂覆盖、系统 DNS 兜底；本次实跑已观测真实 H3+ECH 握手成功 | 补"代理工厂覆盖兜底"与实测流量证据 | **升级为 P0** |

---

## 6. 误报与需实质修正清单（复核确认不成立的子结论）

| # | 报告位置 | 原表述 | 复核结论 | 证据 |
|---|---|---|---|---|
| 1 | §2.1 / §5.2 注 / §9.1 | `test_desktop_concurrent_instances.ps1` 实测通过、隔离完整、不属于无用或过时测试 | **不成立** | 本次实跑 `EXIT=1`、`FAIL instance2`；最小复现第二实例打印 `single-instance: 已有实例在运行` 后退出；单实例由 `1cbeb12`(12-13) 引入，exe(12-14) 含 `SingleInstance` 符号 |
| 2 | §4.3 P2（`host_test_net_client` 未覆盖路径） | "截断未测" | **不成立** | `host_test_net_client.cpp:187-197` 即 `maxBytes 截断` 用例（`req.maxBytes=128` → `r.truncated && r.bodyLen==128`） |
| 3 | §4.2 末行 / §5.2 | `check_pybundle_align.py` 全仓无调用（孤立） | **不成立** | `cpp/tools/c1_w7_regression.sh:317` 调用（`\|\| true`） |
| 4 | §4.2（lifecycle 崩溃检测） | "`:345` 进程早退仍 PASS" | **不成立** | `:343`/`:344` 会先 FAIL；`:345` 是永不单独失败的空断言 |
| 5 | §4.3（`test_shared_net_faults.py`） | "Windows 编译器路径无 `os.name` 判断" | **不成立** | `:16 if os.name == "nt":` 已守卫 `:17-19`；真正无守卫的是 `:20-24` 的 cfg |
| 6 | §4.2（lifecycle 只存活） | "`Stop-Process` 无 `-Force`"、"resize 只 Write-Info" | **部分不成立** | `:200` 有 `-Force` 升级、`:181` 本就带 `-Force`；resize 断言了 `SetWindowPos` 返回/存活/句柄，未断言的是客户区尺寸 |
| 7 | §2.2 / §4.1 | `run_host_tests.sh` 形成"假绿" | **需限定** | 脚本整体必然 exit 1（MISSING→`FAILED=1`）；假绿仅在 `host_test_jm_api` 单二进制层 |
| 8 | §4.1（tools/e2e） | "exe 指向已删 `jmcomic_ui.exe`"、"脚本依赖旧 165 个 flag" | **需修正** | 构建目标已删但僵尸 exe 仍在盘（`.gitignore:194`）；165 是已删 `main_desktop.cpp` 的 `addOption` 数，脚本实际 29 个 app flag |
| 9 | §4.3（anim/motion） | "约 50 项重复" | **数字错误** | 实测 motion 73 项中 68 项（93%）在 anim 有对应，仅 5 项独有 |
| 10 | §4.4（api_parity 其余 20 条） | "20 条静态与 C++ 行为断言重复"、空白绑定在 `:87-92` | **夸大 + 行号错** | 行为级重复约 9-10 项；空白/缩进绑定在 `:76-77` |
| 11 | §4.3（`test_sr_vulkan`） | 行号 `:390-391`、"全 SKIP" | **行号/表述错** | 相关行为 `:220-221`/`:226-227`；VK-00..04 已执行，汇总含 SKIP 计数 |
| 12 | §4.2（`c1_w7_*`） | `cpp/shell/ui/reader.cpp`、`cpp/shell/c1shell/main.cpp:253`、`reader.cpp:1317` | **路径/行号错** | 现为 `cpp/shell/reader.cpp`；`RunSelfTest` 断点在 `cpp/shell/main.cpp:253`（`reader.h:186-191` 无该方法）；`read-mode` 在 `reader.cpp:1311` |
| 13 | §4.2 / §4.3 / §4.4 多处 | `cpp/shell/download_manager.cpp`、`cpp/shell/app_paths.cpp`、`host_tests/test_sr_nas.cpp`、`tests/desktop/test_desktop_comic_grid.ps1`、`tools/run-opencode.ps1`、`sr_plugin.cpp:634`、`account_mock_server.py:94`、`ComicGrid.qml:30-33`、`TestReaderAutoScroll.qml:129-131` | **路径/行号错** | 实际：`cpp/shell/ui/download_manager.cpp:195-196`、`cpp/shell/ui/app_paths.cpp:127-146`、`host_test_sr_nas.cpp:188-193`、`test_comic_grid_layout.ps1:9`、`tools/e2e/run-opencode.ps1`、`sr_plugin.cpp:635`、`account_mock_server.py:95`、`ComicGrid.qml:28`、`TestReaderAutoScroll.qml:222-237` |

---

## 7. 漏报清单（报告未提及、复核确认成立）

| # | 严重度 | 问题 | 证据 |
|---|---|---|---|
| 1 | **P0** | 回归门禁的"死端口应用代理兜底"被进程级代理工厂覆盖而失效 | `appcontext.cpp:43→73 ApplyNetworkProxy()`（`main.cpp:278`）早于 `main.cpp:283 blockNetwork`；`proxy_config.cpp:1118-1129 setApplicationProxyFactory`；mode=None 时 `queryProxy:1070-1072` 返回 `NoProxy`；`regression.cpp:156-158` 的 `setApplicationProxy(dead)` 不生效 |
| 2 | **P0** | 单实例守卫使 `test_desktop_concurrent_instances.ps1` 在当前 HEAD 必然失败/竞态，且脚本自述已失真 | 见 G-08；`test_desktop_concurrent_instances.ps1:37`、`test_desktop_lifecycle.ps1:19-22,470` 均称"single-instance is NOT implemented" |
| 3 | **P3**（原判 P1，按"完工前不开 CI"降级） | `android.yml` 只在 `main` 分支触发，当前分支 push 完全无 CI | `android.yml:14-19`；属完工前既定状态，完工后需一并恢复 |
| 4 | **P1** | `run_api_parity.py:208` 把 Regression 加载失败/驱动创建失败的 exit 2 归为"环境不足"，真实失败被伪装成环境问题 | `qmlui/main.cpp:384-393 return 2` |
| 5 | **P1** | `check_interfaces.py` 解析 0 个声明也 `return 0`（`android.yml` 既定首道门） | `check_interfaces.py:61-92`（见 P3-13） |
| 6 | **P1** | `security_scan` 存在模式级（非逐字）放行：任何含 `session restored user=` 的行自动放行 | `test_desktop_security_scan.py:254-256` |
| 7 | **P1** | `security_scan` 的 `EXCLUDED_DIR_NAMES` 不含 `host_tests`，测试代码被纳入扫描（报告只说"扫描包含测试代码"未定位） | `test_desktop_security_scan.py:29` |
| 8 | **P1** | lifecycle case5 的隔离根在 `%TEMP%`，按项目自己的文档会被 `ProbeWritable` 拒绝 → 隔离可能失效并回退真实配置 | `test_desktop_lifecycle.ps1:285` + `docs/desktop_test_report_2026-12-11.md:25` + `app_paths.cpp:46-58,127-132` |
| 9 | **P1** | `test_apk_static.py` 与 `run_all.py` 选包实现不一致（后者排除 `-wsa`），同一仓库两个入口默认选到不同 APK | `test_apk_static.py:162-171` vs `run_all.py:31-34` |
| 10 | **P1** | `test_device_regress.py` 收尾重抓的 logcat 只落盘不参与判定；崩溃正则漏 native `Fatal signal` 与 ANR | `test_device_regress.py:773-778`、`:58-62`（`test_device_lifecycle.py:921-928` 同样漏 `Fatal signal`） |
| 11 | **P1** | `test_qml_viewmodels` 不是"可能"而是**必然**真实出网（`qunsetenv("JM_WEB_BASE")` + 账号默认真实域名 + 300ms 事件循环） | `test_qml_viewmodels.cpp:325,1074-1229,2087-2089` + `jm_account.cpp:17-23,39` |
| 12 | **P1** | `wsl_run_host_test.sh` 执行后不 `exit $?`，sr_qnn 失败也返回 0 | `python/android/tools/wsl_run_host_test.sh:21-22` |
| 13 | **P2** | `--regress-suite` 帮助文本只列 16 个 id，漏 `api-parity-ui` | `qmlui/main.cpp:156-163` vs `Regression.qml:357` |
| 14 | **P2** | `fakeExpiredSession` / `emitFavoriteFolderReadyForTest` 各仅 1 处调用且都在 `api-parity-ui`（不在默认门禁）→ 默认门禁下这两个支撑是死路径 | `regression.cpp:206-227` + P0-11 |
| 15 | **P2** | `regression.h` 真正的死代码是 `emitSearchReady`（`:66-67`）与 `apiIdle`（`:113`），而非报告所列的两个 `vm_*` 符号 | `regression.h` / `regression.cpp:241-245,566-570` |
| 16 | **P2** | 多个 host test 的 `QTemporaryDir` 建在 `applicationDirPath()`（仓库内 build 目录），测试产物落在仓库树内 | `test_qml_viewmodels.cpp:313`、`test_local_favorites.cpp:139,566`、`host_test_sr_nas.cpp:151,173,285`、`host_test_update.cpp:276` |
| 17 | **P2** | `test_desktop_network_advanced.py:4` docstring 自称 "never treats 'file exists' as sufficient"，但 `:157-166` 就是 `is_file()+size>0`，且证据串恒为 `f"{rel}:1"`（伪造行号） | 同左 |
| 18 | **P2** | `test_startup_wiring.py:102-118` 与 `anim:217` 同属"检查另一测试文件存在/含子串"的自证模式 | 同左 |
| 19 | **P2** | `test_desktop_packaging.py:47-50` 依赖外部 PowerShell 调 `Get-AuthenticodeSignature`，结果只 print 不影响退出码 | 同左 |
| 20 | **P2** | `run_all.ps1` 无单步超时，且在 security scan 已失败后仍继续拉起整套 GUI | `tests/desktop/run_all.ps1:6-21` |
| 21 | **P3** | `host_test_net_client.cpp:4-6` 声称"不打外网"，但 `:242-253` 对 `.invalid` 发起真实 DNS 查询；`test_sr_vulkan.cpp:219/:225` 的 Skip 标签与实际跳过范围不符（漏 VK-11）；`TestApiParityUi.qml:82/:85` 的 APU-05 断言名沿用 "APU-03" | 同左 |

---

## 8. 严重级别不合理清单

| 结论ID | 原级别 | 建议级别 | 理由 |
|---|---|---|---|
| P0-03 | P0 | **P3** | 项目未彻底完工前不开启 CI（既定决策）→ "无 CI 消费"不是缺陷；事实保留，整改后移到完工阶段，届时再升回 P0 |
| P0-12 | P0 | **P0（并升级描述）** | 死端口兜底被代理工厂覆盖 + DoH/ECH 默认开 + 已实测真实 H3/ECH 流量 |
| P0-08 | P0 | **P1** | `test_device_regress.py` 无 CI、无设备，当前不会被消费；危害在"接入即假绿" |
| P1-01 / P1-02 | P1 | **P2** | 两个目标都不在任何 runner/CI（9 个差集目标之一），跳过为文件头显式设计 |
| P1-04 | P1 | **P2（单独看）** | 设计意图明确且已被脚本排除；真实风险由 P0-02 承载 |
| P1-05 | P1 | **P2** | 缺口在 API 层且文件头已声明边界；下载器本体覆盖良好 |
| P1-06 | P1 | **P2** | 仅两处断言测缝，同块其余断言走生产代码 |
| P1-07 / P1-08 | P1 | **P2** | 死分支成立但危害是"少一条断言"而非假绿；`local_favorites` 已开 Qt test mode 不污染真实数据 |
| P2-06 | P2 | **P3** | `alsoBundled` 维度无价值，但同文件路径约束用例仍有安全回归价值 |
| P2-18 | P2 | **P3** | 默认门禁强制 software 后端 → `lowPerf=true` → perfProbe 不启动，缺陷默认不可触发 |
| P3-12 | P3 | **P2** | 属 `android.yml` 既定门禁项，`:161` 无 `subprocess` timeout（恢复 CI 后会挂死） |
| P3-13 | P3 | **P2** | `android.yml` 既定首道门，解析 0 个声明也 `return 0` |
| P1-36 | P1 | P1 维持（子项修正） | 执行链缺口成立，但"全仓无调用"子项不成立、且漏报本地 runner `wsl_run_smoke.sh` |

---

## 9. 本次实机验证记录

### 9.1 已执行（隔离/只读）

| 验证 | 结果 | 对应结论 |
|---|---|---|
| `python tests/desktop/test_desktop_security_scan.py` | `RESULT: FAIL (files=183, hits=8, allowed=4)`、exit 1，命中行号与报告完全一致 | P0-04、M-16 |
| `run_api_parity.static_checks()`（只读导入调用） | 23 项 1 失败（`P0-2 QML 启动调用 FetchSetting()`）、返回 1 | P0-05、G-11 |
| `host_test_api_parity.exe`（离线） | `ALL PASS`、`PASS 64 / FAIL 0`、exit 0 | G-06、M-02 |
| `test_batch_sr.exe` | `SKIP: 超分不可用` 后 `PASS 37 / FAIL 0`、**exit 0** | P1-01、M-10 |
| `run_host_tests.sh` 分词（Git Bash，临时脚本） | `:64` → 1 次调用 `argc=5`、首参 `host_test_qml_corenrun_one`；`:67` → `argv[1]=--parse-albumnrun_one` | P0-01、P0-02 |
| `tests/desktop/test_desktop_concurrent_instances.ps1` | **EXIT=1**、`FAIL instance2: alive=False window=False`；同时观测到真实 `api GET https://www.cdnhjk.net/promote/` 与 `h3 handshake ok ... ech=...` | G-08、P0-12、M-18 |
| 单实例最小复现（隔离配置，两实例 `--page home`） | 延迟 3s 启动第二实例 → 第二实例 stderr `single-instance: 已有实例在运行，已请求显示主窗口` 后立即退出；无延迟启动则可并存（竞态） | G-08 |
| `apksigner verify --print-certs`（默认选中的 `-wsa` APK） | `V3.0 Signer: certificate DN: C=US, O=Android, CN=Android Debug` → `:626` 正则不匹配、`:628` 不判 DN | P1-32、M-16 |
| `jmcomic_qml.exe` 字节符号探测 | 检出 `SingleInstance`/`TryActivateExisting`/`StartServer`/`single-instance`（构建于 2026-12-14 22:34） | G-08 |
| `build_logs/regress_latest.log`（12-14 17:13） | 末行 `PASS 625 / FAIL 0 / SKIP 5`，无 `APU-*`/`SR-*` | P0-11、G-12 |
| 文档漂移核对 | `cpp_ui_qml_migration.md:109` PASS 108；`api_parity_test_report_2026-12-14.md:194` 23/23；`test_coverage_gap_2026-12-11.md:51` 称已接入 | P3-06、G-12 |
| 只读统计 | qsTr 839 / ts `<message>` 411 / `unfinished` 0；anim 84 项、motion 73 项；models.txt 44 vs ModelNames 49 | P2-27、P2-28、P2-37 |

### 9.2 未执行 / 证据不足

| 事项 | 原因 | 建议验证方式 |
|---|---|---|
| `host_test_jm_api --parse-*` 五组离线模式 | 报告已记录通过；本次未复跑（避免误触真网分支） | 单跑 `--parse-login/album/favorites/items/comments` 并断言输出含离线标记 |
| `host_test_jm_api` 坏参数的真网行为 | 会向真实站点发请求，本次仅做静态确证（`:386-397` 无匹配 → `:426` 真网分支） | 在断网/死代理环境跑一次，确认它仍以 exit 0 结束 |
| `--regress-suite api-parity-ui` / `reader-sr` | 需启动 GUI；静态计数（15/28）与报告自洽 | 无人值守环境各跑一次 |
| `test_sr_vulkan.exe` | 依赖模型目录与 GPU，本次未跑 | 有模型环境跑一次，确认 VK-02~04 失败原因 |
| `test_qml_viewmodels.exe` | 涉及账号注册/找回写操作，报告亦未运行 | 隔离 + 本地账号 mock 后运行 |
| `host_test_crypto_android.py` 实跑 | 会建临时目录/子进程；仅只读确认 pycryptodome 4.7.0 默认后端为 cffi | 单独跑一次确认 exit 1 |
| Android 设备类（旋转/PSS/权限/网络压测/grid） | 本机无 adb 设备 | 真机复跑；权限模型需 API 34 实机 |
| QML 回归期间 DoH/ECH 实际流量量化 | 未抓包 | 回归模式下统计出站连接或拦截 QNAM |
| c1shell 可重建性 | 未尝试完整构建 | 构建一次确认 `RunSelfTest` 链接失败 |
| 桌面 lifecycle/upgrade 整套 GUI | 未启动整套 GUI（避免污染真实配置与长时间占用） | 统一隔离参数后整套跑 |

### 9.3 H 批复测结果（2026-12-16 回填；对应 §9.2 未执行项）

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

## 10. 总体复核意见

1. **报告可信度高，可作为整改依据**。110 条结论中 91 条完全成立、19 条部分成立，**没有整条不成立**；P0 层 12 条中 11 条成立、1 条部分成立。按项目"完工前不开启 CI"的决策，P0-03（CI）已降为 P3 记录项，**当前阶段真正需要处置的 P0 为 11 条**，其中 2 条（P0-01/P0-02 执行链、P0-12 回归隔离）经本次实机复现确认可复现。报告"测试有效性分层严重、不能用通过数量替代有效性"的总判断成立，本次复跑（`test_batch_sr` 缺依赖仍 exit 0、`run_api_parity` 静态 22/23、`security_scan` 8 处命中、`--regress` 默认缺 2 个套件）逐条印证。

2. **最需要更正的一条是 `test_desktop_concurrent_instances.ps1`**。报告在三处（§2.1、§5.2 注、§9.1）把它列为"实测通过的有效测试"，但当前 HEAD 复跑为 **FAIL（exit 1）**：2026-12-13 引入的单实例守卫（`main.cpp:228-234` + `single_instance.cpp:15-20`，server name 由 ConfigDir 决定）会让共享同一隔离配置的第二个实例立即退出；且由于 `StartServer` 在 `engine.loadFromModule` 之后（`main.cpp:345`），该脚本已退化为**竞态测试**（探针 1 并存、探针 2 退出）。这条同时说明报告的"实测"记录存在**时间基线漂移**风险——建议后续报告对每条实测标注"执行时的 commit + 被测二进制构建时间"。

3. **报告对"回归门禁不触网"的判断方向正确但估计不足**。除报告已指出的 DoH/ECH 调用链外，还有两点被漏掉：`regression.cpp:156-158` 的死端口应用代理被 `proxy_config.cpp:1118-1129` 安装的进程级代理工厂覆盖（mode=None 返回 `NoProxy`），且 `Regression::UseIsolatedConfig()` 不写任何 ini，DoH/ECH/H3 全部取默认 true。本次实跑非 regress 启动已直接观测到真实 `https://www.cdnhjk.net/promote/` 请求与 H3+ECH 握手成功，佐证这条链路是"活的"。建议把"regress 期间出站请求计数 = 0"做成硬门禁，而不是依赖死域名。

4. **行号/路径类错误约 14 处，集中在"实现文件路径"上**（`cpp/shell/ui/*` vs `cpp/shell/*`、`c1shell` 已不存在、`test_sr_nas` vs `host_test_sr_nas`、`test_desktop_comic_grid` vs `test_comic_grid_layout`、`tools/` vs `tools/e2e/`）。这些不影响结论方向，但会直接误导修复者，建议在整改前统一按本复核表刷新一次引用。

5. **5 条子结论与代码不符需删除或改写**：`host_test_net_client` "截断未测"（实有 `maxBytes` 用例）、`check_pybundle_align` "全仓无调用"（`c1_w7_regression.sh:317` 有）、lifecycle "`:345` 早退仍 PASS"（`:343/:344` 会先 FAIL）、`test_shared_net_faults` "无 `os.name` 判断"（`:16` 有守卫）、`run_host_tests.sh` "假绿"（脚本整体恒红，假绿在单二进制层）。

6. **严重级别整体偏保守地合理，但有 11 处需要降级、3 处需要升级**（见 §8）。降级集中在"目标不在任何 runner/CI"、"缺陷默认不可触发"与"完工前不开 CI"三类；升级集中在"CI 首道门/门禁内无超时"和"回归隔离"。其中 P0-03（CI 执行链）**由 P0 降为 P3**：项目未彻底完工前不开启 CI 是既定安排，本阶段只需把相关事实记录下来，等完工后再恢复触发条件并纳入流水线。

7. **整改优先级建议（复核后）**：
   - 先修执行链（`run_host_tests.sh` 两行 `\n` + 9 个目标差集 + `host_test_jm_api` 的 `--live` 守卫 + `run_all.ps1`/`run_all.py` 覆盖率 + `--regress` 默认纳入 `reader-sr`/`api-parity-ui`），否则后续新增用例不会被执行；**本阶段没有 CI 兜底，这些脚本必须人工全量执行**；
   - 再修"假绿通道"的语义（SKIP/缺依赖/缺 exe 不得 exit 0；`run_api_parity` 的退出码 2 语义冲突；`check_interfaces` 解析 0 个；`regress_matrix` 解析汇总行）；
   - 然后处理 `security_scan` 的 8 处命中与扫描范围（排除 `host_tests`）、`test_apk_static` 的证书指纹门禁与选包统一；
   - 最后补报告 §6 列出的行为级场景（API 双域名 401/空章节/回滚、会话 401→`session.ini`、下载经真实 `FetchChapter`、更新包 sha/截断、回归期出站请求计数）；
   - **CI 不列入本阶段整改**：待项目彻底完工后再做（恢复 `CI.yml`/`release.yml` 的仓库条件、给 `android.yml` 补分支、接入全量宿主/回归/桌面/Android 门禁），届时把 P0-03 升回 P0 并作为上线前置条件。

8. **本复核自身的局限**：未做逐函数分支审计；未启动 QML GUI 套件与桌面整套 GUI；未使用 adb 设备；未抓包量化回归期流量；`host_test_qml_viewmodels` 因涉及账号写操作未运行（仅静态确证必然出网）。所有未执行项已在 §9.2 列出最小验证方式。
