# JMComic-qt 测试资产重写与实测报告

- 日期：2026-12-10
- 分支：`feat/qml-ui-rewrite`
- 依据：`docs/test_audit_2026-12-10.md`
- 约束：**只改测试资产，不改产品逻辑**；测试中发现的产品缺陷只记录、不修复。

---

## 0. 结论摘要

1. 按审计报告落地了第一批可执行测试：新增纯逻辑宿主测试 `host_test_qml_core`，重写 `run_host_tests.sh`（6 个二进制全跑），新增 `tools/regress_matrix.ps1`（6 个视口），并加强 `--regress` 的确认框断言（`activeFocus` + 真实页面对话框枚举）。
2. **全部宿主测试通过**；`--regress` 在 1280×800 下 **PASS 178 / FAIL 0 / SKIP 4**。
3. 多视口矩阵发现 **1 个新的真实布局缺陷**：360×640 与 400×800 下首页骨架 `Row` 右溢出（`right=516 > page=360/400`）。**2026-12-11 已修复**（固定 `Row` 改为自适应换行的 `Flow`），6 个视口全部 PASS 168 / FAIL 0。
4. 16 KB 页对齐门禁在真实 APK 上 **89/89 通过**；同时补上了 `total==0` 空通过漏洞（空 APK 现在明确 FAIL）。
5. 修复了审计报告自身两处不可用的测试写法：搜索历史顺序期望错误、`GetBool` 现状描述与实际相反；并在报告中记录差异。
6. `tools/e2e` 已加退役守卫，避免继续驱动僵尸 `jmcomic_ui.exe` 改写用户真实配置；本套件未纳入运行。
7. **2026-12-11 已修 D8**：新增 `JM_DATA_DIR` 覆盖，`--regress` 的配置、数据、缓存全部落在 `jmcomic-qml-regress/` 下；并新增 `dataIsIsolated()` 断言（PASS 数 167→168）。

---

## 1. 运行环境

| 项 | 值 |
|---|---|
| OS | Windows（zh-CN） |
| Qt | `C:\Qt\6.12.0\mingw_64` |
| 编译器 | MinGW 13.1.0（`C:\Qt\Tools\mingw1310_64`） |
| 构建 | CMake 3.22+ / Ninja |
| Shell | Windows PowerShell 5.1；Git Bash（仅用于 `run_host_tests.sh`） |
| Python | 3.15.2（legacy PySide6 未安装） |

> 沙箱提示：MinGW 编译器子进程在受限沙箱内会挂起，所有构建/运行均在沙箱外执行。

---

## 2. 测试资产变更

### 2.1 新增

| 文件 | 说明 |
|---|---|
| `cpp/shell/host_tests/host_test_qml_core.cpp` | SearchHistory / HistoryStore / UiPrefs 纯逻辑；`JM_UI_CONFIG` + `QStandardPaths` test mode 双重隔离 |
| `tools/regress_matrix.ps1` | 360×640 / 400×800 / 899×700 / 900×700 / 1280×800 / 1920×1080 六视口 `--regress` |

### 2.2 重写 / 加强

| 文件 | 变更 |
|---|---|
| `cpp/shell/host_tests/CMakeLists.txt` | 修复 `host_test_net_client` / `host_test_jm_api` 的链接依赖（NodeHttp / ProxyConfig / ECH-TLS / RegionCode / DataMigrator / Session）；新增 `host_test_qml_core` 目标 |
| `cpp/shell/host_tests/run_host_tests.sh` | 从“只跑 net_client”改为跑全部 6 个二进制；`jm_api` 只跑离线 `--parse-login/--parse-album` |
| `cpp/shell/host_tests/host_test_jm_crypto.cpp` | 自证断言换成独立 md5 向量 `68afe23a…` |
| `cpp/shell/qmlui/qml/Regression.qml` | 确认框焦点从静态 `focus` 改为 `activeFocus`；枚举页面真实 `ConfirmDialog` 并打开设置页危险框验证；收紧下载“继续”状态断言 |
| `cpp/tools/check_ui_apk_16kb.py` | `total==0` 判 FAIL；新增 `(p_offset - p_vaddr) % 16384 == 0` 同余检查 |
| `cpp/tools/c1_w7_manual_check.py` | 删除 F6 中覆盖前一条判据的矛盾分支 |
| `cpp/tools/c1_w7_regression.sh` | 退出码纳入 SE/SS/NET/CA/SRQ 任一 MISS（修假绿） |
| `python/script/test_model_store.py` | 补 `doc3/mp3` 定义，修复必然 `NameError` |
| `tools/e2e/E2eCommon.ps1` | 加退役守卫：默认拒绝驱动已删除 widget 层的僵尸 exe |
| `README.md` | 回归工具层指向新入口 |

### 2.3 删除（审计第 10 节）

`c1_ui_desktop_suite.py`、`c1_ui_settings_layout.py`、`c1_ui_android_smoke.py`、`c1_ui_android_h3.py`、`host_test_soft_buttons.py`、`_test_sorted_zip.py`、`check_theme_sync.py`、`quiet_runner.py`、`vk_matrix.sh`、`vk_matrix2.sh`、`vk_matrix3.sh`。

---

## 3. 实测结果

### 3.1 C++ 宿主测试（`run_host_tests.sh`，Git Bash）

| 二进制 | 结果 |
|---|---|
| `host_test_net_client` | 9 passed, 0 failed |
| `host_test_jm_crypto` | ALL PASS（含独立 md5 向量） |
| `host_test_jm_webp` | ALL PASS（逐像素） |
| `host_test_data_migrator` | ALL PASS |
| `host_test_qml_core` | ALL PASS（数据目录由 `JM_DATA_DIR` 指向 exe 旁临时目录（并断言等于该目录），跑完由 `QTemporaryDir` 清理） |
| `host_test_jm_api --parse-login` | ALL PASS |
| `host_test_jm_api --parse-album` | ALL PASS |

脚本收尾输出：`[ok] host tests: ALL PASS`，退出码 0。

### 3.2 QML 离线门禁（单视口）

命令：`jmcomic_qml.exe --regress --size 1280x800`

结果：**PASS 178 / FAIL 0 / SKIP 4**，退出码 0。

新增断言全部通过：

- 设置页 3 个、关于页 1 个、书架页 2 个真实 `ConfirmDialog`；各页面合计 ≥10 个。
- 设置页真实危险确认框可打开，`activeFocus` 落在「取消」。
- 驱动自建确认框：取消 `activeFocus=true`，确认 `activeFocus=false`。
- 下载“继续”后状态不在 Paused/Failed，`active` 与状态一致。

### 3.3 多视口矩阵

命令：`powershell -File tools\regress_matrix.ps1`

| 尺寸 | 结果 |
|---|---|
| 360×640 | PASS 178 / FAIL 0 / SKIP 4（修复前：home 右溢出 `right=516 > page=360`） |
| 400×800 | PASS 178 / FAIL 0 / SKIP 4（修复前：home 右溢出 `right=516 > page=400`） |
| 899×700 | PASS 178 / FAIL 0 / SKIP 4 |
| 900×700 | PASS 178 / FAIL 0 / SKIP 4 |
| 1280×800 | PASS 178 / FAIL 0 / SKIP 4 |
| 1920×1080 | PASS 178 / FAIL 0 / SKIP 4 |

矩阵脚本退出码 0（修复前 360/400 为 1，正是门禁应有的行为）。

### 3.4 APK 16 KB 门禁

命令：`python cpp/tools/check_ui_apk_16kb.py cpp/dist/JMComic-Qt-1.01-qml-x86_64.apk`

结果：**89/89 个 .so 的 zip 偏移与 ELF PT_LOAD（含 offset/vaddr 同余）全部通过**，退出码 0。

负例验证：构造无 `lib/*.so` 的 APK → 脚本输出 `FAIL: APK 内没有 lib/**/*.so…`，退出码 1（旧版会空通过）。

### 3.5 Python / 脚本静态检查

| 项 | 结果 |
|---|---|
| `python/script/test_model_store.py` | 全过（第 1–8 节，含 ncnn 双文件注册） |
| `test_sr_model_table_a3a.py` / `test_a3a_download_e2e.py` | **未运行**：需要 PySide6（未安装），且属遗留 Python 产品 |
| 全部 `cpp/tools/*.py`、`python/script/test_*.py` | `py_compile` 通过 |
| `c1_w7_regression.sh` | `bash -n` 通过；真机脚本未运行（无设备） |
| `tools/**/*.ps1` | PowerShell 解析 0 错误 |
| `Regression.qml` | 经 Qt 构建 `qmlcachegen` 编译通过 |

---

## 4. 本次实测发现

| # | 发现 | 证据 | 处理 |
|---|---|---|---|
| F1 | **首页窄屏右溢出**：骨架占位 `Row` 固定 3×160px，360/400 宽必然溢出 | `PageHome.qml:79-91`；矩阵日志 `right=516 > page=360/400` | **已修复**：`Row` → `Flow { width: parent.width }`，窄屏自动换行；6 视口全绿 |
| F2 | **D8 数据目录未隔离**：`--regress` 期间日志出现真实 `AppData\LocalLow\JMComic\JMComic\cache`；`configIsIsolated()` 只校验 ConfigDir | `regress-matrix.log` 中 `cache-path: set …` | **已修复**：新增 `JM_DATA_DIR`；`UseIsolatedConfig` 一并设置，新增 `dataIsIsolated()` 断言 |
| F3 | 审计 D17 描述与实机不符：`GetBool("not-a-bool", false)` 返回 **true**（Qt 把任意非空非 "false"/"0" 字符串 toBool 成 true），不是“返回 false” | `host_test_qml_core` 首次 FAIL 的实测 | 测试改为钉住真实行为，并在此记录审计偏差 |
| F4 | 审计第六节示例代码本身有错误：`Add(a),Add(b),Add(c)` 后应为 `{c,b,a}`，示例期望 `{a,b,c}`；随后 `Add("A")` 应为 `{A,c,b}` | 首次运行 2 处 FAIL | 已修正测试期望（非产品缺陷） |
| F5 | `host_test_net_client` 目标早已链接失败（net_client 新增 NodeHttp/ProxyConfig/ECH-TLS 依赖），说明“只跑 1 个二进制”导致链接腐烂无人发现 | CMake 首次构建 undefined reference | 已补齐依赖 |
| F6 | PowerShell 5.1 读取 **UTF-8 无 BOM** 的脚本时会吞掉中文注释后的换行，导致 `$sizes = @(...)` 被并入注释（与审计中 e2e 乱码吞代码同类） | 矩阵脚本首次 `sizes=0` | `.ps1` 统一写 UTF-8 with BOM |
| F7 | `tools/e2e` 仍指向已删除的 `jmcomic_ui.exe`，且会改真实字体/节点/目录 | 审计 §2.4 | 加退役守卫，默认拒绝运行 |

### 运行环境侧（非产品缺陷）

- 把 `Qt6Core.dll` 复制到测试 exe 同目录会让 Qt 以 exe 目录为 prefix，找不到 `platforms/qwindows.dll`，表现为 `0xC0000409` 静默崩溃。移除本地 Qt DLL、由 PATH 提供即可。该问题只影响手工调试方式。

---

## 5. 审计缺陷的运行时验证状态

| 缺陷 | 状态 |
|---|---|
| D7（窄屏零门禁） | **已由矩阵证实并抓到 F1，已修复**；6 视口全绿 |
| D8（数据目录未隔离） | **已证实并修复**（F2）：`JM_DATA_DIR` + `dataIsIsolated()` |
| D17（非法 bool 回退） | 实测行为与审计描述相反（F3） |
| D6（GridView 卡片溢出盲区） | 仍未覆盖：需要数据注入/测试支撑钩子 |
| D1–D5、D9–D16、D18–D20 | 未运行时复现：属审计第二批，需要 `regression.{h,cpp}` 测试支撑或独立宿主目标；本轮遵守“不改产品代码”未落地 |

---

## 6. 残留风险 / 下一步

1. ~~P0：修首页骨架窄屏溢出~~ **已完成**（2026-12-11，矩阵 6/6 全绿）。
2. ~~P0：给 `--regress` 增加数据目录隔离~~ **已完成**（`JM_DATA_DIR`，PASS 168）。
3. ~~P1：第二批测试需要批准修改测试支撑代码~~ **已完成**（见 §9）。
4. **P1**：`tools/e2e` 建议正式退役；若保留，只能作为历史取证工具（需显式 `JM_E2E_ALLOW_ZOMBIE=1`）。
5. **P2**：`python/script` 两个 PySide6 测试需先确认 Python 版是否仍发布，再决定补依赖还是删除。

---

## 7. 复现命令

```bash
# 1) 宿主测试（Git Bash；需要 Qt + MinGW 在 PATH）
BUILD_DIR=cpp/shell/host_tests/build-win bash cpp/shell/host_tests/run_host_tests.sh

# 2) 单视口离线门禁
cpp/shell/qmlui/build/jmcomic_qml.exe --regress --size 1280x800

# 3) 多视口矩阵（Windows PowerShell 5.1）
powershell -ExecutionPolicy Bypass -File tools/regress_matrix.ps1

# 4) 16 KB 门禁
python cpp/tools/check_ui_apk_16kb.py cpp/dist/JMComic-Qt-1.01-qml-x86_64.apk

# 5) model_store 自检
python python/script/test_model_store.py
```

日志：`cpp/shell/qmlui/build/regress-1280.log`、`cpp/shell/qmlui/build/regress-matrix.log`（构建产物目录，未入库）。

---

## 8. 修复记录（2026-12-11）

| 问题 | 修复 | 验证 |
|---|---|---|
| F1 首页骨架窄屏右溢出 | `PageHome.qml` 的骨架 `Row` 改为 `Flow`（`width: parent.width`），3 张固定 160px 卡片按可用宽度换行 | `regress_matrix.ps1`：360×640 / 400×800 由 FAIL 1 转为 PASS 168 |
| F2 / D8 数据目录未隔离 | `AppPaths::DataDir()` 新增 `JM_DATA_DIR` 最高优先级覆盖（实测可写才采用）；`Regression::UseIsolatedConfig()` 同步设置 `<隔离根>/data`；新增 `dataIsIsolated()` / `dataDir()` 与回归断言 | 日志：`隔离数据目录：…/jmcomic-qml-regress/data`；`cache-path` 全部落在隔离根；`host_test_qml_core` 断言 `DataDir == JM_DATA_DIR`；PASS 167→168 |
| 回归重跑 | 重新构建 `jmcomic_qml`；宿主测试重新编译并全跑 | 6 个宿主二进制全 PASS；6 个视口全 PASS 168 / FAIL 0 / SKIP 4 |

修复未触碰任何页面业务逻辑，仅调整骨架占位布局与路径隔离入口。


---

## 9. 全量缺陷修复记录（2026-12-11，第二批）

本轮按审计报告 D1–D20 一次性完成修复，仍遵循“先测试、后改码”；回归从 PASS 168 增至 **PASS 178 / FAIL 0 / SKIP 4**，六视口全绿。

| # | 缺陷 | 修复 | 自动验证 |
|---|---|---|---|
| D1 | 搜索迟到响应覆盖 | `JmApi::Search/SearchReady` 增加 token；`SearchVm` 只接受当前 generation，迟到响应连 loading 都不动 | `Regression.qml`：旧 token 不生效 / 当前 token 生效 |
| D2 | 删除历史导致 MRU 反转 | 新增 `SearchHistory::Remove()`（保序删除），`removeHistory` 不再 Clear+Add | 宿主测试 + QML：`[c,b,a]` 删 b 得 `[c,a]` |
| D3 | 退出登录不清进程内凭证 | 新增 `JmApi::ClearSession()`；`AppVm::logout()` 先清 API 再清 SessionStore | QML：注入假会话 → logout → `avs='' loggedIn=false` |
| D4 | 非法主题值永久落盘 | `Theme::setMode/setAccentName/Init/applyThemeName` 全部校验 mode/accent | QML：非法值不改令牌、不写 ui.ini |
| D5 | 缓存目录不校验可写 | `CachePath::SetRoot` 用 `AppPaths::IsWritable` 实测；`SettingsVm::setCacheDir` 检查返回值并提示 | QML：以普通文件当目录 → 返回 false 且目录不变 |
| D6 | 越界检查跳过 GridView/ListView | 停止整棵跳过：额外检查委托宽度 > 视图宽度 | 代码级（需要注入列表数据才能产生用例，仍待数据 fixture） |
| D7 | 窄屏零门禁 | `tools/regress_matrix.ps1` 6 视口 | 6/6 PASS |
| D8 | 数据目录未隔离 | `JM_DATA_DIR` + `dataIsIsolated()` | QML + 宿主测试断言 |
| D9 | 非法 pageId 回落但保留请求值 | `AppShell.normalizeTarget()` 统一校正为 home | QML：未知 page → `page=home item.pageId=home` |
| D10 | 活动任务 Resume/Retry 改成 Queued | `DownloadManager::Resume` 对 `Active()` 直接返回（Retry 委托同一路径） | QML：Fetching/Running 重复 resume 状态不变 |
| D11 | QueuePages 不清队列导致重复 `/chapter` | 重取页表前清空 `queue_/running_/results_/settled_` 并递增 `generation_` | 代码级 |
| D12 | meta 非原子写、不检查写入 | 改 `QSaveFile`，检查 write/commit | 代码级 |
| D13 | 半截页图被当完成 | 页图先写 `.part` 再原子改名；失败清理 `.part` | 代码级 |
| D14 | 更新包 sha 可缺省、status==0 放行、无上限 | 强制合法 sha256、强制 2xx、2 GiB 上限、落盘大小一致 | 代码级 |
| D15 | sr_plugin 清单 file / Uninstall 路径穿越 | 纯文件名校验 + 受管目录前缀校验；`alsoBundled` 只删 PluginsDir 内精确同名文件 | 代码级 |
| D16 | PROPFIND 跨主机 href 泄露 Basic 凭据 | `SameOrigin`（scheme/host/port）过滤跨源条目 | 代码级 |
| D17 | 非法 bool 被当成 true | `UiPrefs::GetBool` 只接受 true/false/1/0，其余回退默认值 | 宿主测试 |
| D18 | 损坏 history.json 静默清空后覆盖 | 损坏文件改名 `.corrupt-<ms>` 保留现场；`save()` 改 `QSaveFile` | 宿主测试：隔离文件存在且后续写入不删除 |
| D19 | `GetText` lambda 自持有 shared_ptr 泄漏 | 改 `weak_ptr` 捕获，网络回调持强引用到请求结束 | 代码级 |
| D20 | 后端落位 rename/copy 不检查 | 检查 mkpath/remove/rename/copy，失败清理临时目录并报 error | 代码级 |

### 修复后的验证汇总

| 项 | 结果 |
|---|---|
| `--regress 1280×800` | **PASS 178 / FAIL 0 / SKIP 4** |
| 六视口矩阵 | 6/6 **PASS 178 / FAIL 0 / SKIP 4**，退出码 0 |
| 宿主测试（6 个二进制/7 次调用） | 全部 PASS |
| `test_model_store.py` | 全过 |
| 16 KB 门禁 | 89/89 OK |
| Python/PS/Bash 静态检查 | 全过 |
| `jmcomic_qml.exe` 构建 | 成功（Qt 6.12 / MinGW 13.1） |

### 本轮遗留风险（已如实记录）

- D6：检查器已能查委托宽度，但要验证“有数据时卡片溢出”仍需给列表注入 fixture；当前离线门禁无数据，未产生该用例。
- D11–D16、D19–D20：已完成代码修复并通过编译/现有回归，但没有独立的故障注入宿主测试（下载/更新/NAS/插件需要 mock server 或独立宿主目标）。
- D15 的路径校验是词法 `cleanPath`，不解析 symlink/junction；受管目录内若存在指向外部的符号链接，仍属残余风险。
- 更新包现在强制要求服务端下发 sha256；旧配置/旧服务端若不提供摘要，会从“可下载”变为“明确拒绝”。
