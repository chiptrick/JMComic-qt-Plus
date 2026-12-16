# tools/e2e 归档说明（2026-12-15，B-09 / P0-09 / P0-10 / P1-24 / P1-25 / P1-26 / P2-36）

本目录是旧版桌面 E2E 测试台的**退役归档**，仅作历史参考，**禁止作为测试资产运行**。

## 为什么退役

- `E2eCommon.ps1` 驱动的是已删除构建目标遗留的僵尸二进制
  `cpp/shell/ui/build/jmcomic_ui.exe`（`cpp/shell/ui` 已在 `fe75526` 删除，构建目标不存在），
  且脚本仍使用旧 Widgets 入口的 flag，对当前 QML 版 `jmcomic_qml.exe` 零覆盖。
- 原 `tools/e2e` 全目录没有 `JM_UI_CONFIG` / `JM_DATA_DIR` / `JM_CACHE_DIR` 隔离，运行会改写
  用户真实配置；`_p1b_*` 快照还绕过了退役守卫（P0-10），已直接删除。
- 替代入口：
  - QML 回归：`jmcomic_qml.exe --regress` + `tools/regress_matrix.ps1`
  - 桌面行为/生命周期/升级测试：`tests/desktop/run_all.ps1`
  - Android/设备：`tests/android/run_all.py`

## 文件处置

| 文件 | 处置 |
|---|---|
| `E2eCommon.ps1` | 从 `tools/e2e/` 移入归档。修复两处编码损坏吞行（P1-24）：`FindWindowForProcess` 的 `if (IsWindowVisible(h) && found == IntPtr.Zero) found = h;` 与 `$warmSec = $UiWarmupMs / 1000.0`，以 `_p1b_E2eCommon.ps1:44-46,489-490` 为未损坏基线恢复。保留原 `JM_E2E_ALLOW_ZOMBIE` 退役守卫。 |
| `Run-Plan.ps1` | 从 `tools/e2e/` 移入归档。E-10：去掉 `pages=26` 硬编码，改为读取 `testdata/manifest.json` 的 `pages_standard`（由 `tools/e2e/gen_testdata.py` 生成）。 |
| `Invoke-Case.ps1` | 从 `tools/e2e/` 移入归档，仅加归档头。 |
| `Prepare-TestData.ps1` | 从 `tools/e2e/` 移入归档。去掉作者本机绝对路径（原 P2-36 / E-03），改为转发到 `tools/e2e/gen_testdata.py`。 |
| `_p1b_Run-Plan.ps1`、`_p1b_E2eCommon.ps1` | **已删除**（P0-10：无退役守卫、无隔离）。 |
| `run-opencode.ps1` | 非测试资产（P3-20）：移出测试目录到 `tools/run-opencode.ps1`，并补齐退出码（TIMEOUT=124 / QUOTA=75 / 其它未产出=1）。 |
| `gen_testdata.py` | **留在 `tools/e2e/gen_testdata.py`**，作为唯一维护的夹具生成器（E-10）。 |

## 夹具契约（E-10）

- `tools/e2e/gen_testdata.py`：`STANDARD_PAGES = 26`、`HUGE_PAGES = 3`、`STRIP_PAGES = 2`、
  `LONG_PAGES = 600`；`--real-pages` 存在时按文件名排序取前 26 页（多于截断、少于 26 报错），
  否则生成确定性合成页；生成结束写 `<out>/manifest.json`（页数 / 尺寸 / 字节数 / 逐文件 sha256）。
- 仓库内提交的确定性契约快照：`tools/e2e/testdata_manifest.json`
  （`gen_testdata.py --contract-only` 生成）。`testdata/` 本身仍由 `.gitignore` 忽略、不入库。

## 已知未修的残留问题（仅记录，归档不再维护）

- P1-25：`E2eCommon.ps1` 的 `uiP95=-1` 哨兵在无样本时恒不超阈；`hwnd=Zero` 时整条 UI 门禁失效；
  并行 SR 4 进程全部非 0 且日志均含 `sr-upscale: FAIL` 仍记 PASS；不校验 `out_$i.png`。
- P1-26：`Run-Plan.ps1` A9 四后端共用日志前缀不看产物/后端名；B11a-c 只验存活；
  `pass=\d+` 允许 `pass=0`。
- 无配置/数据隔离（本归档未补 `JM_UI_CONFIG` / `JM_DATA_DIR` / `JM_CACHE_DIR`）。
- `E2eCommon.ps1` 仍有少量乱码注释（如 `:543` 附近），仅注释、不再吞代码；归档版未逐一重编码。
