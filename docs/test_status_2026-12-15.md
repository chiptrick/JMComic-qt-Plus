# JMComic-qt 测试状态报告（2026-12-16）

> **由工具生成，数字不手写**：本报告由 `tools/gen_test_report.py` 生成，每个检查组的数字均来自 runner / 门禁自身的汇总行；提取不到汇总行时明确标注 `NO SUMMARY（按失败处理）` 并按 FAIL 统计。
> - 生成时间：2026-12-16 14:36:44
> - 输入方式：`--from-logs build_logs/remediation_2026-12-15`（解析已有日志，未执行任何测试）
> - 生成器退出码：`1`（0 = 全部 PASS；1 = 存在 FAIL；3 = 无 FAIL 但存在 ENV，未验证不计通过）

## 判定口径

| 判定 | 含义 |
|---|---|
| **PASS** | 进程退出码成功，且汇总行 `FAIL=0`、`SKIP=0`、`PASS>0` |
| **FAIL** | 退出码失败、汇总行 `FAIL>0`，或**提取不到汇总行（NO SUMMARY，按失败处理）** |
| **ENV** | 环境不足 / 汇总行 `SKIP>0` / 显式跳过（如 `--skip-qml`、`--skip-device`）——**未验证，不计入通过** |

## 总览

| 判定 | 数量 |
|---|---:|
| PASS | 3 |
| FAIL | 2 |
| ENV（未验证） | 3 |
| 合计 | 8 |

推荐重跑命令（仓库根目录）：

```bash
python tools/gen_test_report.py --run --out docs/test_status_2026-12-16.md
# 或从已保存的日志快速重放（日志按 <name>.log 命名，见 --list）：
python tools/gen_test_report.py --from-logs build_logs --out docs/test_status_2026-12-16.md
```

## 检查组结果

| 检查组 | 说明 | 判定 | 退出码 | 提取到的汇总行 |
|---|---|---|---|---|
| `host_tests` | C++ 宿主测试（19 目标） | **PASS** | `-` | `host tests: PASS 19 / FAIL 0 / SKIP 0` |
| `api_parity` | API 对齐静态门禁 + 离线 C++（可选 QML 套件） | **PASS** | `-` | `静态检查：11 项，失败 0（通过）（共 3 行，见明细）` |
| `security_scan` | 桌面安全静态门禁（security_scan） | **PASS** | `-` | `RESULT: PASS (files=164, hits=0, allowed=9)` |
| `apk_static` | Android APK 静态门禁（test_apk_static.py） | **FAIL** | `-` | `SUMMARY: FAIL (20 passed, 1 failed: apksigner_verify_v2_or_v3)` |
| `android_run_all` | Android 套件入口（--skip-device） | **FAIL** | `-` | `static-apk           FAIL  exit=1  6.2s（共 4 行，见明细）` |
| `android_host_tests` | python/android/tools host_test_*.py 统一矩阵 | **ENV** | `-` | `PASS 6 / FAIL 0 / SKIP 22` |
| `qml_regress` | QML 离线回归（--regress --size 1280x800） | **ENV** | `-` | `PASS 888 / FAIL 0 / SKIP 6` |
| `regress_matrix` | 多视口 / 动效开关回归矩阵（9 次 --regress，慢） | **ENV** | `-` | `summary: PASS 888 / FAIL 0 / SKIP 6（共 10 行，见明细）` |

## 明细

### `host_tests` — PASS

| 项 | 值 |
|---|---|
| 名称 | C++ 宿主测试（19 目标） |
| 命令 | `BUILD_DIR=C:/Users/WQ159/source/repos/JMComic-qt/cpp/shell/host_tests/build-win bash cpp/shell/host_tests/run_host_tests.sh` |
| 工作目录 | `.` |
| 退出码 | `-` |
| 判定 | **PASS** — PASS=19 个目标，FAIL=0，SKIP=0 |
| 来源 | 日志：build_logs/remediation_2026-12-15/host_tests.log |
| 耗时 | -（未执行，仅解析日志） |
| 备注 | 默认经 BUILD_DIR 复用已有 build-win（增量 cmake/ninja，无改动时秒级）；--host-no-build 不调用 cmake/ninja，直接按 run_host_tests.sh 的目标清单执行已有 exe。 |

提取到的汇总行：

```text
host tests: PASS 19 / FAIL 0 / SKIP 0
```

其他提取行（19 行）：

```text
== host_test_net_client == PASS (PASS=47 FAIL=0 SKIP=0)
== host_test_update == PASS (PASS=250 FAIL=0 SKIP=0)
== host_test_jm_crypto == PASS (PASS=61 FAIL=0 SKIP=0)
== host_test_jm_api == PASS (PASS=89 FAIL=0 SKIP=0)
== host_test_api_parity == PASS (PASS=137 FAIL=0 SKIP=0)
== host_test_jm_webp == PASS (PASS=34 FAIL=0 SKIP=0)
== host_test_data_migrator == PASS (PASS=196 FAIL=0 SKIP=0)
== host_test_qml_core == PASS (PASS=40 FAIL=0 SKIP=0)
== host_test_account == PASS (PASS=115 FAIL=0 SKIP=0)
== host_test_sr_nas == PASS (PASS=145 FAIL=0 SKIP=0)
== host_test_download == PASS (PASS=114 FAIL=0 SKIP=0)
== host_test_config_lock == PASS (PASS=122 FAIL=0 SKIP=0)
== test_category_api_parse == PASS (PASS=116 FAIL=0 SKIP=0)
== test_login_request == PASS (PASS=24 FAIL=0 SKIP=0)
== test_local_favorites == PASS (PASS=297 FAIL=0 SKIP=0)
== test_qml_viewmodels == PASS (PASS=824 FAIL=0 SKIP=0)
== test_reader_vm == PASS (PASS=624 FAIL=0 SKIP=0)
== test_batch_sr == PASS (PASS=131 FAIL=0 SKIP=0)
== test_sr_vulkan == PASS (PASS=126 FAIL=0 SKIP=0)
```

### `api_parity` — PASS

| 项 | 值 |
|---|---|
| 名称 | API 对齐静态门禁 + 离线 C++（可选 QML 套件） |
| 命令 | `python tests/api_parity/run_api_parity.py --no-build --skip-qml` |
| 工作目录 | `.` |
| 退出码 | `-` |
| 判定 | **PASS** — 静态检查 11 项全通过；C++ 测试通过；QML 套件通过 |
| 来源 | 日志：build_logs/remediation_2026-12-15/api_parity.log |
| 耗时 | -（未执行，仅解析日志） |
| 备注 | 默认 --no-build --skip-qml（QML 套件显式跳过时按 ENV 计，未验证）；--api-with-qml 会追加运行 --regress-suite api-parity-ui；--api-build 允许重编 host_test_api_parity。 |

提取到的汇总行：

```text
静态检查：11 项，失败 0（通过）
C++ 测试：通过（退出码 0；PASS 137 / FAIL 0 / SKIP 0）
QML 套件：通过（退出码 0；PASS 30 / FAIL 0 / SKIP 0）
```

其他提取行（1 行）：

```text
host_test_api_parity 汇总行: PASS 30 / FAIL 0 / SKIP 0
```

### `security_scan` — PASS

| 项 | 值 |
|---|---|
| 名称 | 桌面安全静态门禁（security_scan） |
| 命令 | `python tests/desktop/test_desktop_security_scan.py` |
| 工作目录 | `.` |
| 退出码 | `-` |
| 判定 | **PASS** — files=164 hits=0 allowed=9 |
| 来源 | 日志：build_logs/remediation_2026-12-15/security_scan.log |
| 耗时 | -（未执行，仅解析日志） |
| 备注 | C-03 整改后的真实源码扫描：命中白名单为行级精确豁免；提取 `RESULT: PASS/FAIL (...)`。 |

提取到的汇总行：

```text
RESULT: PASS (files=164, hits=0, allowed=9)
```

其他提取行（5 行）：

```text
SCAN_FILES: 164
PASS | rule1 | log calls must not mention avs/password/passwd
PASS | rule2 | session.cpp/models.h must not use password/passwd | files=2
PASS | rule3 | no delete via QDir(...).filePath(variable) outside audited line list
PASS | rule4 | qWarning/qInfo must not pass avs through %s or .arg()
```

### `apk_static` — FAIL

| 项 | 值 |
|---|---|
| 名称 | Android APK 静态门禁（test_apk_static.py） |
| 命令 | `python tests/android/test_apk_static.py` |
| 工作目录 | `.` |
| 退出码 | `-` |
| 判定 | **FAIL** — APK 静态门禁 FAIL（C-04：debug/非白名单证书按设计拒绝，如实记录不掩盖） |
| 来源 | 日志：build_logs/remediation_2026-12-15/apk_static.log |
| 耗时 | -（未执行，仅解析日志） |
| 备注 | C-04：debug / 非白名单签名证书按设计判 FAIL；如需通过发布包校验，设置 `JM_APK_CERT_SHA256` 或 `--cert-sha256`。预期 FAIL 也如实记录，不掩盖。 |

提取到的汇总行：

```text
SUMMARY: FAIL (20 passed, 1 failed: apksigner_verify_v2_or_v3)
```

其他提取行（2 行）：

```text
APK: C:\Users\WQ159\source\repos\JMComic-qt\cpp\dist\JMComic-Qt-1.01-x86_64-nomodels.apk
[FAIL] apksigner_verify_v2_or_v3: exit=0; schemes={v1=false, v2=false, v3=true, v3.1=false, v3.2=false, v4=false}; certs=[CN=JMComic Dev, O=JMComic, C=CN [ecd4f2ec13063093f6fd6d43f871dae57ace0c80fe0460b4c69271efe29100ab]]; debug_cert=true; cert_whitelisted=false (whitelist=0); debug/dev cert DN=CN=JMComic Dev, O=JMComic, C=CN; 证书白名单为空，需通过 --cert-sha256 或 JM_APK_CERT_SHA256 指定
```

输出尾部（最后 15 行，供失败定位）：

```text
V3.0 Signer: certificate SHA-256 digest: ecd4f2ec13063093f6fd6d43f871dae57ace0c80fe0460b4c69271efe29100ab
V3.0 Signer: certificate SHA-1 digest: 98270e0fb1cc7823c1079031438c3da45832e2eb
V3.0 Signer: certificate MD5 digest: a962cb3b41fb353a7f5065e3dd1403bb
V3.0 Signer: key algorithm: RSA
V3.0 Signer: key size (bits): 2048
V3.0 Signer: public key SHA-256 digest: 45cae3143b5450ec4dcb1b60372d03b2fef0cafa78f384a19476e0b04338bdb4
V3.0 Signer: public key SHA-1 digest: 1045d10688073ec30b5c5ce0e2ef3a1b59f8884b
V3.0 Signer: public key MD5 digest: 69e180963b0e30e12242811b8a58a5af
WARNING: A restricted method in java.lang.System has been called
WARNING: java.lang.System::loadLibrary has been called by org.conscrypt.NativeLibraryUtil in an unnamed module (file:/C:/Users/WQ159/AppData/Local/Android/Sdk/build-tools/37.0.0/lib/apksigner.jar)
WARNING: Use --enable-native-access=ALL-UNNAMED to avoid a warning for callers in this module
WARNING: Restricted methods will be blocked in a future release unless native access is enabled
[PASS] not_application_debuggable: application-debuggable 行数=0
[PASS] native_abi_layout_x86_64_only: abis=['x86_64']；非 x86_64=[]；lib 根下文件=0；嵌套路径=0；跨 ABI 重名(不含 libc++_shared)=0
SUMMARY: FAIL (20 passed, 1 failed: apksigner_verify_v2_or_v3)
```

### `android_run_all` — FAIL

| 项 | 值 |
|---|---|
| 名称 | Android 套件入口（--skip-device） |
| 命令 | `python tests/android/run_all.py --skip-device` |
| 工作目录 | `.` |
| 退出码 | `-` |
| 判定 | **FAIL** — static-apk=FAIL |
| 来源 | 日志：build_logs/remediation_2026-12-15/android_run_all.log |
| 耗时 | -（未执行，仅解析日志） |
| 备注 | 只跑静态 APK 门禁；device-regress / grid-layout / lifecycle 未运行（--skip-device），按 ENV（未验证）计。 |

提取到的汇总行：

```text
static-apk           FAIL  exit=1  6.2s
device-regress       未运行（static-apk 失败）
device-grid-layout   未运行（static-apk 失败）
device-lifecycle     未运行（static-apk 失败）
```

其他提取行（2 行）：

```text
[FAIL] apksigner_verify_v2_or_v3: exit=0; schemes={v1=false, v2=false, v3=true, v3.1=false, v3.2=false, v4=false}; certs=[CN=JMComic Dev, O=JMComic, C=CN [ecd4f2ec13063093f6fd6d43f871dae57ace0c80fe0460b4c69271efe29100ab]]; debug_cert=true; cert_whitelisted=false (whitelist=0); debug/dev cert DN=CN=JMComic Dev, O=JMComic, C=CN; 证书白名单为空，需通过 --cert-sha256 或 JM_APK_CERT_SHA256 指定
SUMMARY: FAIL (20 passed, 1 failed: apksigner_verify_v2_or_v3)
```

输出尾部（最后 15 行，供失败定位）：

```text
V3.0 Signer: public key MD5 digest: 69e180963b0e30e12242811b8a58a5af
WARNING: A restricted method in java.lang.System has been called
WARNING: java.lang.System::loadLibrary has been called by org.conscrypt.NativeLibraryUtil in an unnamed module (file:/C:/Users/WQ159/AppData/Local/Android/Sdk/build-tools/37.0.0/lib/apksigner.jar)
WARNING: Use --enable-native-access=ALL-UNNAMED to avoid a warning for callers in this module
WARNING: Restricted methods will be blocked in a future release unless native access is enabled
[PASS] not_application_debuggable: application-debuggable 行数=0
[PASS] native_abi_layout_x86_64_only: abis=['x86_64']；非 x86_64=[]；lib 根下文件=0；嵌套路径=0；跨 ABI 重名(不含 libc++_shared)=0
SUMMARY: FAIL (20 passed, 1 failed: apksigner_verify_v2_or_v3)
[test_apk_static.py] exit=1 elapsed=6.2s
静态门禁失败/超时，停止后续设备测试。
===== 汇总 =====
static-apk           FAIL  exit=1  6.2s
device-regress       未运行（static-apk 失败）
device-grid-layout   未运行（static-apk 失败）
device-lifecycle     未运行（static-apk 失败）
```

### `android_host_tests` — ENV

| 项 | 值 |
|---|---|
| 名称 | python/android/tools host_test_*.py 统一矩阵 |
| 命令 | `python python/android/tools/run_host_tests.py` |
| 工作目录 | `.` |
| 退出码 | `-` |
| 判定 | **ENV** — SKIP=22 个脚本环境不足/跳过（未验证，不计通过） |
| 来源 | 日志：build_logs/remediation_2026-12-15/android_host_tests.log |
| 耗时 | -（未执行，仅解析日志） |
| 备注 | 覆盖 python/android/tools 下全部 host_test_*.py（当前 28 个 + 1 个 runner）；缺 PySide6/原生库的脚本按 SKIP（rc=3）计 ENV。 |

提取到的汇总行：

```text
PASS 6 / FAIL 0 / SKIP 22
```

其他提取行（22 行）：

```text
  SKIP rc=3      0.0s  host_test_anim_cover.py
  SKIP rc=3      0.0s  host_test_app_state.py
  SKIP rc=3      0.3s  host_test_back_reader.py
  SKIP rc=3      1.0s  host_test_crypto_android.py
  SKIP rc=3      0.0s  host_test_download_card.py
  SKIP rc=3      0.1s  host_test_file_dialog.py
  SKIP rc=3      0.0s  host_test_gpu_layer.py
  SKIP rc=3      0.2s  host_test_image_pipeline.py
  SKIP rc=3      0.0s  host_test_input_focus.py
  SKIP rc=3      0.1s  host_test_net_fallback.py
  SKIP rc=3      0.0s  host_test_proxy_dropdowns.py
  SKIP rc=3      0.0s  host_test_proxy_list_layout.py
  SKIP rc=3      0.0s  host_test_search_popup.py
  SKIP rc=3      0.0s  host_test_spin_focus.py
  SKIP rc=3      0.0s  host_test_sr_layout.py
  SKIP rc=3      0.0s  host_test_sr_model_list.py
  SKIP rc=3      0.0s  host_test_sr_proc.py
  SKIP rc=3      0.2s  host_test_sr_qnn.py
  SKIP rc=3      0.1s  host_test_switch_direction.py
  SKIP rc=3      0.1s  host_test_table_touch.py
  SKIP rc=3      0.1s  host_test_tap_gate.py
  SKIP rc=3      0.1s  host_test_widget_guard_audit.py
```

### `qml_regress` — ENV

| 项 | 值 |
|---|---|
| 名称 | QML 离线回归（--regress --size 1280x800） |
| 命令 | `cpp/shell/qmlui/build/jmcomic_qml.exe --regress --size 1280x800` |
| 工作目录 | `.` |
| 退出码 | `-` |
| 判定 | **ENV** — SKIP=6（需要真实会话/外网的用例，未验证，不计通过） |
| 来源 | 日志：build_logs/remediation_2026-12-15/qml_regress.log |
| 耗时 | -（未执行，仅解析日志） |
| 备注 | 解析末行 `PASS n / FAIL m / SKIP k`；固定 SKIP 为需要真实会话/外网的用例，按 ENV（未验证）计。需要 Qt bin 在 PATH（生成器自动探测 QTDIR/QT_BIN 或 C:/Qt）。 |

提取到的汇总行：

```text
PASS 888 / FAIL 0 / SKIP 6
```

其他提取行（7 行）：

```text
  SKIP D09 收藏失败 toast 页面渲染  <产品缺口：ComicActions.toast 未接到任何页面 Toasts（PageDetail/PageHome/PageSearch 只接了 loginRequired）；信号层 danger toast 已断言>
  SKIP D09 收藏回滚 toast 页面渲染  <产品缺口：ComicActions.toast 未接到任何页面 Toasts；信号层含「已自动回滚」的 danger toast 已断言>
  SKIP 首页真实数据（/promote + /latest）  <离线门禁不触网>
  SKIP 登录态云端收藏 / 观看记录 / 我的评论  <需要真实会话>
  SKIP 分流节点测速 / ECH / H3 通道  <需要外网>
  SKIP 更新检查（真实服务）  <需要外网>
SKIP 是「未验证」，不是通过。
```

### `regress_matrix` — ENV

| 项 | 值 |
|---|---|
| 名称 | 多视口 / 动效开关回归矩阵（9 次 --regress，慢） |
| 命令 | `powershell -NoProfile -ExecutionPolicy Bypass -File tools/regress_matrix.ps1` |
| 工作目录 | `.` |
| 退出码 | `-` |
| 判定 | **ENV** — 9 次运行 SKIP 合计 54（未验证，不计通过） |
| 来源 | 日志：build_logs/remediation_2026-12-15/regress_matrix.log |
| 耗时 | -（未执行，仅解析日志） |
| 备注 | 6 视口 + --no-anim + JM_REDUCED_MOTION=1 + JM_LOW_PERF=1，共 9 次运行；每次用 summary 行判定。 |

提取到的汇总行：

```text
summary: PASS 888 / FAIL 0 / SKIP 6
summary: PASS 888 / FAIL 0 / SKIP 6
summary: PASS 888 / FAIL 0 / SKIP 6
summary: PASS 888 / FAIL 0 / SKIP 6
summary: PASS 888 / FAIL 0 / SKIP 6
summary: PASS 888 / FAIL 0 / SKIP 6
summary: PASS 883 / FAIL 0 / SKIP 6
summary: PASS 883 / FAIL 0 / SKIP 6
summary: PASS 888 / FAIL 0 / SKIP 6
OK: 9 �λع飨6 �ӿ� + --no-anim + ���ٶ�Ч + �����ܵ���ȫ�� exit 0�������� FAIL=0 �� PASS>=600
```

---

说明：本报告由 `tools/gen_test_report.py` 生成；旧的手写报告（如 `docs/api_parity_test_report_2026-12-14.md`、`docs/cpp_ui_qml_migration.md`、`docs/desktop_test_report_2026-12-11.md`、`docs/test_coverage_gap_2026-12-11.md`）已标注为历史快照，不再作为当前状态依据。
