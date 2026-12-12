# 移动端已覆盖 / 桌面端未覆盖场景检查（2026-12-11）

范围：`tests/android/` 当前套件 vs 桌面端 `cpp/shell/host_tests/`、`jmcomic_qml --regress`、`tools/regress_matrix.ps1`、`cpp/tools/`。
`tools/e2e/` 已退役并加了僵尸目标守卫，不计入有效桌面覆盖。

## 1. 结论

存在明显缺口。移动端套件里有 10 类场景在桌面端没有对等测试，其中 5 类属于**应移植的通用质量门禁**，5 类属于 **Android 平台专属**（不需要桌面照搬，但桌面应有对应形态）。

## 2. 移动端有、桌面端无（通用缺口，建议移植）

| # | 场景 | 移动端证据 | 桌面端现状 | 严重度 |
|---|---|---|---|---|
| G1 | 冷启动 + HOME/后台 10 次循环 + 强杀恢复 | `test_device_lifecycle.py`：`am start -W`、KEYCODE_HOME、force-stop、PID 变化 | 无；`regress_matrix.ps1` 只跑同进程 `--regress` | P0 |
| G2 | 运行期崩溃/ANR 扫描（FATAL/AndroidRuntime/进程死亡） | `test_device_lifecycle.py` 崩溃扫描 | 无有效桌面实现；`tools/e2e` 有 crash scan 但驱动已删除的 exe | P0 |
| G3 | 内存 PSS / FD 句柄泄漏采样与上限 | `test_device_lifecycle.py` PSS 每轮采样、FD<4096（SELinux 时 SKIP） | 无；桌面无 RSS/handle 采样 | P0 |
| G4 | 安装覆盖升级（`adb install -r`）后的启动与回归 | `test_device_regress.py` 安装并回归 | 无桌面安装/升级/回滚测试 | P0 |
| G5 | 并发启动（8 个 `am start`）后的进程/Activity 稳定 | `test_device_network_stress.py` | 无桌面并发启动/单实例测试 | P1 |
| G6 | OS 级网络降级（延迟 35–200ms、低速）下启动与回归 | `test_device_network_stress.py` | 无桌面网络整形；只有共享 `net_client` 故障注入 | P1 |
| G7 | 低存储系统信号（`DEVICE_STORAGE_LOW`）下存活 | `test_device_network_stress.py` | 无桌面低磁盘/只读目录注入 | P1 |

## 3. 移动端有、桌面端无（平台专属，但桌面应有对应形态）

| # | Android 场景 | 桌面端对应缺口 | 建议 |
|---|---|---|---|
| A1 | APK zip CRC/重复条目/路径穿越 | 无 exe/安装包完整性门禁 | 增加桌面发布包 zip/安装目录检查（重复文件、路径穿越、缺失 DLL） |
| A2 | 包名/权限/ABI/minSdk/targetSdk/debuggable | 无 PE 元数据/签名/依赖检查 | 增加 `jmcomic_qml.exe` 签名、导入 DLL 白名单、架构检查 |
| A3 | apksigner v2/v3 | 无 Authenticode/签名校验 | 增加桌面签名验证（若发布签名） |
| A4 | 16KB 页对齐（APK 专属） | 不适用 | 不移植；桌面改为 DLL 依赖完整性 |
| A5 | 旋转/`user_rotation` | `regress_matrix` 有 6 视口尺寸，但无运行时 resize/旋转/DPI 变化 | 增加运行中 resize、DPI 125%/150%、多显示器移动 |
| A6 | 权限拒绝（存储） | 无 Windows ACL/只读目录拒绝路径 | 增加只读安装目录/无写权限配置目录启动 |
| A7 | 设备 intent extra `jm.args` + logcat 观测 | 桌面直接命令行；无 log 汇总抓取脚本 | 可复用 `--regress` 输出，无需移植 |

## 4. 已对等覆盖（非缺口）

| 场景 | 移动端 | 桌面端 |
|---|---|---|
| QML 全页离线回归 | `test_device_regress.py` | `jmcomic_qml --regress` + `regress_matrix.ps1` |
| 非法输入/配置/搜索历史/损坏 JSON | 设备回归执行 Regression | 同一 `Regression.qml` + `host_test_qml_core` |
| 慢消费者/背压/DNS/TLS/32 并发 | `test_shared_net_faults.py`（共享 net_client） | 同一宿主测试，已 12/12 通过 |
| 静态 16KB/ELF | APK 静态 | `check_ui_apk_16kb.py` 仅 APK；桌面无对应物 |

## 5. 建议优先级

1. **P0**：桌面冷启动/重启/强杀恢复 + 崩溃扫描（G1/G2），可直接复用 `regress_matrix.ps1` 的启动方式与 `tools/e2e` 的 crash regex（重写，不驱动僵尸 exe）。
2. **P0**：桌面 RSS/句柄采样（G3），在 `--regress` 进程外加 `Get-Process`/`GetGuiResources` 采样。
3. **P0**：桌面安装/覆盖升级/回滚（G4），至少验证配置/数据迁移与启动。
4. **P1**：桌面并发启动单实例（G5）、只读目录/ACL（A6）、运行中 resize/DPI（A5）。
5. **P1**：桌面低磁盘/只读缓存目录（G7）；可用临时 VHD/配额目录，避免污染宿主。
6. **P2**：桌面发布包签名/依赖完整性（A1–A3）。

## 6. 明确不移植

- APK 16KB 页对齐、Android 权限、`am start`/`jm.args`、`DEVICE_STORAGE_LOW` 广播、旋转传感器：属于 Android 平台语义；桌面用对应的 resize/DPI/只读目录/低磁盘测试替代。