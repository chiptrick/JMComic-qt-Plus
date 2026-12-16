# 历史缺陷 → 回归用例追溯清单（D-12，2026-12-15）

- 任务来源：`docs/test_architecture_task_list_2026-12-15.md` D-12（P2）；复核结论 `docs/test_architecture_audit_review_2026-12-15.md` M-17（"历史缺陷回归：部分；无缺陷→用例追溯清单"）。
- 基线：分支 `feat/qml-ui-rewrite`，HEAD `40d1adc` + 本次 A–F 批整改工作区。
- 用途：把修过的历史缺陷映射到**可失败的回归断言**，防止重构后静默回退。本文所有用例名/行号均按当前工作区源码与测试逐条 grep 核对；行号漂移时按"用例名"定位。
- 口径：
  - 覆盖层级：**宿主（C++）** = `cpp/shell/host_tests/*`；**宿主（Python）** = `python/android/tools/host_test_*.py` / `smoke_test_android.py`；**QML** = `--regress` 套件；**桌面** = `tests/desktop/*`；**设备** = `tests/android/test_device_*.py`（真机/模拟器，H 批）。
  - 状态：**已覆盖**（存在能失败的专门断言）/ **部分**（只有间接或条件断言，缺关键路径）/ **缺口（待补）** / **待真机（H 批）**。

---

## 1. 任务点名的历史缺陷（5 项必查）

| # | 缺陷简介 | 历史位置（file:line 若可考） | 回归用例（file :: 用例名 / 断言） | 覆盖层级 | 状态 |
|---|---|---|---|---|---|
| a | 分块数误用带扩展名致图片错位：`00005.webp` 整串喂 `SegmentationNum` 算出 6 条，服务端按 12 条切，页面横条错位 | `CHANGELOG:444-449`（cpp-ui 0.91 修复记录）；根因函数 `cpp/shell/jm_crypto.cpp:195`（`ScrambleStem`）与 `:212`（`SegmentationNum`）；契约注释 `cpp/shell/jm_crypto.h:71-72`；现调用点 `cpp/shell/ui/page_loader.cpp:359`、`cpp/shell/ui/download_manager.cpp:785`、`cpp/shell/browse_page.cpp:306` | `cpp/shell/host_tests/host_test_jm_crypto.cpp:449-456` :: `stem: 剥扩展名` / `stem: 整条 URL` / `stem: 带查询串` / `stem: 本来就没有扩展名`<br>`:459-466` :: `分块数按主干算 -> 12`、`带扩展名必须算出不同的分块数（入参门槛）`<br>`:470-577` :: `SegmentationNum 与官方公式逐值一致（含 268850/421926 边界）`、`SegmentationNum 值域/奇偶属性（200 组随机 eps）`、`ScrambleStem(带扩展名) 恒等于主干（50 组）`、`带扩展名与主干的分块数不能恒等（%1/50 组碰撞）`<br>`:580-599` :: `12 条横带可逐像素还原（rem=11 的余数分块）`、`错用 6 条还原必须失败（防止入参再退回带扩展名）`<br>`:601-643` :: `Descramble 往返属性（%1 组：5 种格式 × 1..97 行 × 含余数/边界 num）`<br>缓存换代：`cpp/shell/host_tests/test_reader_vm.cpp:2424` :: `OL-E09 缓存 schema 失效：旧 .scramble-v / 无标记缓存作废重下并覆盖` | 宿主（C++） | **已覆盖** |
| b | 页缓存旧结果复用：用错分块数还原出的旧图"文件名正常、大小正常、内容错位"，只判存在且 >1KB 会一直复用 | `CHANGELOG:449-450`（页缓存换代 v2 + `.scramble-v`）；`cpp/shell/ui/page_loader.cpp:28-32`（`kCacheSchema = 2` 及注释）、`:120-134`（`v2/` 目录说明）、`:156-178`（`InvalidateStaleCache()` 清 `*.jpg` 并写标记）；`:44-47`（缓存命中页必须可解码） | `cpp/shell/host_tests/test_reader_vm.cpp:2424-2474` :: `OL-E09 缓存 schema 失效：旧 .scramble-v / 无标记缓存作废重下并覆盖`：旧标记 `"1"` + 64×64 旧图 → `srv.ChapterCount(cid) == chBefore + 1`、每页 `Count(...) == 1`、新图 160×120、`.scramble-v` 写入 `"2"`；无标记目录同样重下<br>`:2477-2536` :: `OL-E10 损坏图片占位摘除：坏缓存被摘掉重下，不把坏图当成功`：坏缓存（>1KB 垃圾）被摘掉重下、有效页不重下、坏缓存+404 最终 `Finished(false)` 不冒充成功<br>`:1852-1897` :: `OL-N02 缓存命中不重下，done 不超 total（缓存页不重复计数）`（合法缓存不重下对照）<br>`:2018` :: `OL-N05 大页（pages_huge 语义 3 页 1600x2400）：解码/落盘/缓存复用` | 宿主（C++） | **已覆盖** |
| c | DeviceLost / Vulkan 回退：`VK_ERROR_DEVICE_LOST` 后旧句柄失效，需重建会话或回退 CPU；反复丢失需进程内熔断 | `docs/cpp_vulkan_sr_backend.md:49-53,190-200`（DEVICE_LOST 生命周期与回退策略）；实现 `cpp/shell/vk/vk_device.cpp:31-33`（`g_deviceLost`/`g_lostTimes`/`g_deviceBroken`）、`:64-70`（`Check()` 捕获 `VK_ERROR_DEVICE_LOST`）、`:774-812`（`lost()`/`broken()`/`Recover()`：`g_lostTimes >= 2` 熔断，否则 `Shutdown()` 后同设备号重建并 `++generation_`）；`cpp/shell/vk/sr_vk.cpp:249-279`（`Session::run` → `Recover()` + 重新 load/prepare/run 一次）、`:297-302`（流水中途不恢复）；`cpp/shell/sr_engine.cpp:2477-2494`（`RecoverToCpu()`，note `Vulkan 运行期失败，已回退 CPU（ONNX Runtime）`）、`:3675-3692`（流式失败后 `RecoverToCpu()` 整图重跑） | `cpp/shell/host_tests/test_sr_vulkan.cpp:586-651` :: `VK-13 缺模型 / 后端回退 note`：Vulkan 总开关关闭 + 强制 vulkan → `BackendName()=="cpu"`、`BackendDetail().contains("Vulkan 已在设置里关闭")`；强制 QNN 但不可用 → CPU + note<br>`cpp/shell/host_tests/test_sr_vulkan.cpp:656-672` :: `VK-14 引擎取消`：cancel → `r.image.isNull()`、`r.error == "已取消"`<br>`cpp/shell/host_tests/test_sr_vulkan.cpp:500-536` :: `VK-11 重建`：Shutdown 后重新 Ensure 仍能推理（**正常重建，不是 DEVICE_LOST**）<br>`cpp/shell/host_tests/test_sr_vulkan.cpp` :: `VK-15 DeviceLost：单次丢失 Recover 重建 + generation 递增/真实推理输出；连续两次丢失 broken 熔断；引擎层回退 CPU 且 note 含“熔断/回退 CPU”；结束后 Reset 恢复`（`vk::Device::SimulateDeviceLostForTest/ResetDeviceLostForTest` 最小故障注入钩子；设备层断言真实重建并跑 SrVk::Session load→ensureTile→run，引擎层经公开 UpscaleEx 走 broken→CPU 集成路径） | 宿主（C++，故障注入状态机；真实驱动 VK_ERROR_DEVICE_LOST 仍待 H 批真机 GPU watchdog 复核） | **已覆盖**（真实驱动触发待真机复核） |
| d | QNN 缺库假报 NPU：QNN 运行库/EP 缺失或会话被 CPU 兜底时仍显示 NPU（QNN-CPU 伪装成 NPU） | `CHANGELOG:175-177`（0.96.6 后端不再谎报：先跑探针 + cmd=4 取 htp 标志）、`:239-243`（0.96.3 Android 禁用 App 内 ORT QNN，避免 QNN-CPU 伪装 NPU；NPU 档校验 backend 含 Hexagon）、`:250-251`（0.96.2 缺库如实标注）；`NPU不可用修复报告_2026-11-21.md:125-135`；现实现 `cpp/shell/sr_engine.cpp:1976-2035`（`QnnUsable()`：`:2004` `APK 未包含 libsr_qnn_proc.so（QNN 后端不可用）`、`:2022-2023` `onnxruntime 未包含 QNN EP` / `缺少 QNN 运行库（libQnnHtp.so / QnnHtp.dll）`）、`:2428-2431`（强制 QNN 不可用 → `强制 QNN 但不可用（…），已回退 CPU`）、`:2440-2443`（auto 无 QNN → `未发现 QNN 运行库，使用 CPU`）、`:3128-3134`（`RunPerfProbe` NPU 档 note 取 `qnnNote`） | `cpp/shell/host_tests/test_sr_vulkan.cpp:631-647` :: `VK-13` QNN 分支：`BackendReport().contains("qnn=ready")` 为假时强制 `qnn` → `BackendName()=="cpu"`、`BackendDetail().contains("强制 QNN 但不可用")` 且含 `"已回退 CPU"`；为真时 `Skip("VK-13-qnn", ...)`（ENV）<br>`python/android/tools/host_test_sr_qnn.py:161-169` :: `LoadEngine`（detail 打印 `htp={}` / `backend={}`）、`模型常量(默认看图模型)`、`模型表数量`；`:301-306` :: `缺失模型自动回退仍可用`；需 `JM_SR_QNN_LIB` 指向 Linux 宿主构建的 `libsr_qnn.so`（Windows 本机不可跑，SKIP）<br>`python/android/tools/smoke_test_android.py:75-77` :: `sr_qnn 缺失时优雅降级`；`:268-295` :: `sr_qnn 模型常量与界面一致` / `models.txt` 对账 | 宿主（C++ 桌面分支）+ 宿主（Python/Linux）+ 设备（H 批真机 `htp=1` / `backend=Qualcomm Hexagon NPU (QNN HTP)`） | **部分 / 待真机（H 批）** |
| e | 导入失败抹 `session.ini`：旧 `ImportData` 先 `remove(dst)` 再 `copy(src,dst)`，copy 失败时目标已被删且不恢复 | `登录丢失根因分析与修复_2026-11-20.md:41-56`（根因 C；真机实测 `session.ini exists=0`）；任务清单基线 `cpp/shell/ui/data_migrator.cpp:264-268`（旧实现）；现实现 `cpp/shell/ui/data_migrator.cpp:494-570`（`:511-516` 注释"绝不能先删目标再拷贝"、`:518-520` 来源不可读跳过、`:525-540` BOM 解码/空/不可解析拒绝、`:542-546` ConfigLock、`:548-552` RollingBackup + QSaveFile 原子提交） | `cpp/shell/host_tests/host_test_data_migrator.cpp:553-562` :: **9d 历史缺陷回归**（场景 9）：来源 `session.ini` 为同名目录（不可读）→ `!DataMigrator::ImportData(...).isEmpty()`、`QFileInfo::exists(sessionIni)`、`ReadBytes(sessionIni) == sessionImportBefore`、`.bak` 与 `ui.ini` 逐字节不变<br>同场景：`:522-551`（9a/9b/9c 空目录/坏源/空源拒绝且逐字节不变）、`:564-587`（9e 只提供 session 部分成功；9f 合法 ui + 坏 session 不碰目标）、`:589-604`（9g UTF-16 来源规范化并保留旧现场进 `.bak`） | 宿主（C++） | **已覆盖**（有专门断言） |

### 1.1 逐项核对备注

- **a**：分块数公式与 stem 规则在纯函数层直接断言；端到端用 1367 行、每行颜色唯一的图断言"12 条横带可逐像素还原"，并断言"错用 6 条还原必须失败"，能直接抓回带扩展名入参的回归。`PageLoader` 缓存换代由 `OL-E09` 断言；下载器/浏览页只验证共用 `ScrambleStem` 接线，无独立端到端还原断言。
- **b**：`OL-E09` 覆盖"旧 schema / 无标记缓存整体作废重下并覆盖"；`OL-E10` 覆盖"当前 schema 下损坏缓存被摘除重下，且坏缓存 + 下载失败不冒充成功"；`OL-N02` 是正常缓存命中的对照用例。
- **c**：`VK-13/VK-14` 之外已补 `VK-15`：最小故障注入（`Device::SimulateDeviceLostForTest`）覆盖单次 `lost → Recover()`（重建后 generation 递增且真实推理输出尺寸/数值有效）、连续两次 `lost → broken()` 熔断、以及引擎层 broken 后回退 CPU 的整图推理与 note；结束后 `ResetDeviceLostForTest()` 恢复进程状态。真实驱动触发 `VK_ERROR_DEVICE_LOST`（GPU watchdog）仍由 H 批真机复核。
- **d**：桌面分支已有"缺 QNN 库/EP 时强制 QNN 必须回退 CPU 且 note 写明原因"的断言（VK-13）。Android 端 `QnnUsable()` 的 `APK 未包含 libsr_qnn_proc.so` 提示、QNN 子进程 `cmd=4` 校验 backend 含 Hexagon、`HasHtp()` / `GetBackendInfo()` 在真机上的取值，目前没有宿主可跑的否定断言（`host_test_sr_qnn.py` 只检查 `LoadEngine` 成功并打印 `htp/backend`，未对 `htp=0` 时不得显示 NPU 做断言），需 H 批真机 + `--qnn-debug` 复核。
- **e**：9d 就是任务点名的"导入失败抹 `session.ini`"专门回归断言（来源不可读 → 目标 `session.ini` 原字节完整、`.bak`/`ui.ini` 不变），满足 D-12 验收句的导入失败保护部分。

---

## 2. 补充：其他重要历史缺陷（本次/近期修复项）

| 缺陷简介 | 历史位置（file:line 若可考） | 回归用例（file :: 用例名 / 断言） | 覆盖层级 | 状态 |
|---|---|---|---|---|
| 升级/换包后登录丢失：401 误 `Clear()` 清掉 AVS；`.bak` 回退与重启恢复探测 | `登录丢失根因分析与修复_2026-11-20.md:14-39`；`cpp/shell/ui/session.cpp:195-232`（`MarkExpired` 保留 AVS/uid，只置 `loggedIn=false` 并写 `expiredReason/expiredAt`）、`:78-97`（`Load()` 读回失效标记）、`:42-53`（`.bak` 回退） | `cpp/shell/host_tests/host_test_api_parity.cpp:1668` `TestSession401MarkExpired` :: `D-02 401 MarkExpired：session.ini loggedIn=false 且保留 avs/uid`、`D-02 401 MarkExpired：落盘 expiredReason/expiredAt(ISO)`、`D-02 401 重启后按未登录启动但读回 avs/expiredReason/expiredAt/uid`、`D-02 401 重启后保留展示字段与本地偏好`<br>`:1741` `TestSessionBakFallback` :: `D-02 主会话文件缺失时回退 .bak 恢复登录态`<br>`:1769` `TestLogoutClearsAvsAndDailyQuota` :: `D-02 logout 落盘清空 avs/uid/loggedIn/signedToday`、`D-02 logout 后 session.ini 与 .bak 无旧 AVS 残留`<br>`:1921` `TestAccountSwitchCredentials` :: `D-02 账号切换后请求只携带新 AVS（不串旧凭证）`<br>`:2033` `TestSessionRestartProbe` :: `D-02 重启探测成功：FavoriteFolderListReady(ok=true)…`、`D-02 探测失败(401)：SessionExpired 且 FavoriteFolderListReady(false)`<br>`tests/desktop/test_desktop_security_scan.py` rule2：`session.cpp/models.h` 不得出现 password/passwd | 宿主（C++，JmApi + SessionStore 层） | **已覆盖**（宿主层；`host_test_api_parity.cpp:1641-1646` 注释说明未链接 `vm_app/appcontext`，QML/端到端启动探测另由 QML 回归与桌面启动用例承担） |
| UTF-16/32 BOM 配置迁移：旧配置/登录态读不出、写回编码错乱 | `cpp/shell/ui/data_migrator.cpp:23-27`（QSettings 不识别 UTF-16/32 BOM）、`:70-103`（`DecodeIniBytes` / 奇数长度截断判坏）、`:204-221`（BOM 规范化）；`docs/data_persistence_upgrade_fix_2026-11-09.md` | `cpp/shell/host_tests/host_test_data_migrator.cpp:303-433` 场景 7 :: `HasUtf16Bom(uiU16Raw/sessionU16Raw)`、`backup/v1/ui.ini`/`session.ini` 原始 UTF-16 字节相等、`!HasUtf16Bom(uiUtf8)`、`sessionUtf8.contains("avs=utf16avs")`、`UserSession::Ref().avs == "utf16avs"`、`!HasUtf16Bom(sessionSaved)`、UTF-16BE 分支、`DataMigrator::SchemaVersion() == 2`（本身也要能读 UTF-16）、v2 只做编码规范化（`backup/v2/ui.ini` 原字节）<br>`:486-506` 8c :: 半截 UTF-16（奇数长度）主文件按损坏隔离并从 `.bak` 恢复<br>`:589-604` 9g :: UTF-16 BOM 来源导入规范化 | 宿主（C++） | **已覆盖** |
| ConfigLock 写锁竞争/公平性：并发写丢键、被立即重抢的线程饿死、写锁超时后破坏原文件 | 历史基线 `cpp/shell/ui/config_lock.cpp:31-48`（现实现内联至 `cpp/shell/ui/config_lock.h`）：`:36` `kLockTimeoutMs = 1000`、`:41-48` 同进程"带超时的公平（FIFO）互斥"注释（记录 Qt `tryLock(timeout)` 丢唤醒/被插队问题）、`:50-103` `ThreadLock` 票号排队、`:105-...` `ProcessLock()`、`:133-134` 超时 warning；`config_lock.h:1-14` 约定 | `cpp/shell/host_tests/host_test_config_lock.cpp:374-400` `== 两线程 x 100 次 ==` :: `ta.errors == 0`、`tb.errors == 0`、`ta.ok + tb.ok == 2 * kWrites`（公平排队不饿死）、`threadBad == 0`、`threadGood == threadTotal`、无坏 sibling<br>`:404-460` `== 两进程 x 100 次 ==` :: `ra.lockedOut + rb.lockedOut >= 1`、`ra.errors == 0 && rb.errors == 0`、每个成功写恰好一个键、锁文件释放<br>`:463-477` `== 崩溃遗留锁 ==` :: `_Exit` 未解锁的锁按 PID 判陈旧并回收<br>`:485-660` `== 跨进程持锁超时丢弃写入 ==` :: `UiPrefs/SearchHistory/CachePath/ImportData/Run` 等满约 1s 超时后丢弃写入、原文件与 `.bak` 逐字节不变、命中 `config-lock: 写入锁被占用（等待…` 警告；解锁后迁移/写入/导入恢复 | 宿主（C++） | **已覆盖** |
| 续传损坏页：`>1KB` 但内容损坏的页被当成已完成页信任，续传/重启后永不重下 | `cpp/shell/ui/download_manager.cpp:119-138`（`IsCompletePageFile`：不仅 >1024B，还必须可解码 / JmWebp 可解）、`:440-452`（`LoadPersisted` 以磁盘可解码页为准，缺/坏页标"已下载页缺失或损坏"） | `cpp/shell/host_tests/host_test_download.cpp:1380-1430` 第 10 节 :: `构造 >1KB 损坏页 + meta`、`损坏页不进入 done 计数`、`损坏页任务恢复为 Interrupted 且不可见 Done`、`续传重下损坏页并完成`、`损坏页对应的页被重新请求`、`损坏页被完整重下覆盖（字节一致）`<br>`:1131-1180` 第 5 节 :: `半截图不进入 done 计数`、`半截图不会被恢复成 Done`、`续传重下截断页并完成`、`半截图被完整页覆盖（>1024B 且字节一致）`<br>`:1021-1124` 第 4 节 :: `损坏/截断/缺 chapterId/非对象 meta 被跳过`、`meta 标 Done 但磁盘缺页 -> 降级 Interrupted 且 done=0` | 宿主（C++） | **已覆盖** |
| Descramble 调色板/stride 与边界：索引色图颜色全丢、行尾对齐填充导致列错位、`num>height`/超大 num 越界或 OOM | `cpp/shell/jm_crypto.cpp:231-282`（`Descramble`：`num<=1`/空图守卫、`copyHeight<=0` 返回原图、索引色复制 `colorTable()`、按 `bytesPerLine()` 拷贝） | `cpp/shell/host_tests/host_test_jm_crypto.cpp:363-410`（4b 边界，替换原恒真空图断言 P3-08） :: `num>height（6/7/11/100/1000000）原样返回不越界`、`num=INT_MAX 等超大值原样返回（不 OOM/不崩）`、`num<=1（1/0/-1/-100/INT_MIN）原样返回`<br>`:412-446` :: `灰度图逐像素一致`、`索引色图 Descramble 保留调色板`、`索引色图（stride 5→8）混淆/还原整行字节一致`<br>`:601-643` :: `Descramble 往返属性（%1 组：5 种格式 × 1..97 行 × 含余数/边界 num）` | 宿主（C++） | **已覆盖** |
| 首页网格"一行 1 个"：封面宽按错误视口冻结、隐藏分区/切页后不重排（原 `host_test_home_grid.py` 已删除） | `python/android/README.md` 对应小节（已改为指向 smoke 回归）；`python/android/tools/smoke_test_android.py:715-762`（③.5）、`:765-861`（③.6）、`:863-1011`（③.7）、`:1012-...`（③.8）；旧 `host_test_home_grid.py` 按 B-09 删除（与 smoke ③.5–③.7 重叠） | `python/android/tools/smoke_test_android.py:715-762` ③.5 :: `_gridAvail <= page + 2`、`firstStale.picLabel.width() == frozen`、`overBefore >= 8`（复现一行 1 个）、去抖后 `overAfter <= 0`、`GridCoverWidth` 重算且已建 item 跟随<br>`:765-861` ③.6 :: 隐藏标签页 `_gridAvail == 0`、切分区后 `over <= 0` 且栅格放得进视口<br>`:863-1011` ③.7 / `:1012-...` ③.8 :: 首页分区与 QScroller 重制后各滚动区域可手指滑动 | 宿主（Python/PySide6 offscreen）+ 设备（真机 `GridStatsLines` 统计） | **已覆盖**（需 PySide6；本清单未实跑，属 A-11 矩阵覆盖范围） |

---

## 3. D-12 验收核对与缺口

任务 D-12 验收句：**"建立'缺陷 → 用例'映射表；DeviceLost 与导入失败保护有专门断言"**。

| 验收点 | 结论 | 证据 / 缺口 |
|---|---|---|
| 建立缺陷 → 用例映射表 | **满足** | 本文 §1、§2 |
| 导入失败保护有专门断言 | **满足** | `cpp/shell/host_tests/host_test_data_migrator.cpp:553-562`（场景 9d：来源不可读时目标 `session.ini` 原字节完整、`.bak`/`ui.ini` 不变） |
| DeviceLost 有专门断言 | **满足（补测后）** | `cpp/shell/host_tests/test_sr_vulkan.cpp` :: `VK-15`（`vk::Device::SimulateDeviceLostForTest(1)` → `lost()==true, broken()==false` → `Recover()` 返回 true、`generation()` 递增且重建后真实推理有效；`SimulateDeviceLostForTest(2)` → `Recover()` 返回 false、`broken()==true`、错误含熔断/回退 CPU；引擎层 broken → `BackendName()=="cpu"` + note 含熔断/回退 CPU、输出尺寸正确；`ResetDeviceLostForTest()` 收尾恢复并幂等）。真实驱动 `VK_ERROR_DEVICE_LOST` 的端到端仍属 H 批真机核实 |

### 3.1 DeviceLost 补测结果（已落地）

- **可测性缝**：`cpp/shell/vk/vk_device.h/.cpp` 新增仅测试用 `SimulateDeviceLostForTest(int lostTimes)` / `ResetDeviceLostForTest()`（默认无副作用，不改 `generation()`/不销毁设备）。
- **宿主断言**：`test_sr_vulkan.cpp` 新增 `VK-15`（排在所有 Vulkan 用例之后、`SrEngine::Shutdown()` 之前）：
  1. 前置 `valid() && !lost() && !broken()`；注入 1 次 lost → `Recover()` 成功、`lost()==false`、`generation()` 递增，随后以重建后设备实际 `load → ensureTile → run` 并断言输出尺寸与无 NaN；
  2. 注入 2 次 lost → `Recover()` 返回 false、`broken()==true`、错误含“熔断”“回退 CPU”、`SrVk::Available(&why)==false` 且 `why` 含熔断；
  3. 引擎层：broken 后 `UpscaleEx` 回退 CPU、输出尺寸 `32*scale`、`BackendName()=="cpu"`、`BackendDetail()` 含熔断/回退 CPU（无 ORT 时该子项 SKIP）；
  4. 收尾 `ResetDeviceLostForTest()` 并断言 `!lost() && !broken() && valid()`、`SrVk::Available()` 恢复。
- **真机核实（H 批）**：Adreno 830 连续跑 4x / 大模型触发真实 `VK_ERROR_DEVICE_LOST`（`docs/cpp_vulkan_sr_backend.md:175-179`），确认真机熔断后落到 CPU、状态行可见原因。

### 3.2 其他未验证项（H 批 / 环境）

- **QNN 身份与"假报 NPU"**（§1-d）：桌面 VK-13 已覆盖"缺库强制 QNN → CPU + note"；Android 真机 `htp=1`、`backend=Qualcomm Hexagon NPU (QNN HTP, fp16)`、QNN-CPU 伪装 NPU 的拒绝逻辑需真机（`--qnn-debug` / `cmd=4` 校验）复核。
- **`test_sr_vulkan` 本身**：VK-13/VK-14 依赖 ORT 与模型目录；缺环境时该目标按 SKIP 返回 ENV（`run_host_tests.sh` 对 `test_sr_vulkan` 的基线为 5、MAX_SKIP=7（缺环境时 rc=3/ENV，完整环境 126 PASS））。
- **`host_test_sr_qnn.py`**：需要 `JM_SR_QNN_LIB` 指向 Linux 宿主构建的 `libsr_qnn.so`，Windows 本机跑不了；`host_test_home_grid.py` 已删，网格回归看 `smoke_test_android.py` ③.5–③.8。

---

## 4. 维护约定

- 新增历史缺陷修复时，在本表补一行，并写明**能失败的具体断言名**（不要只写文件）。
- 删除/重命名测试时同步更新本表；行号漂移以用例名 grep 重新定位。
- 当前测试状态数字以 `tools/gen_test_report.py` 生成的 `docs/test_status_2026-12-15.md` 为准，不在本清单手写通过数。
