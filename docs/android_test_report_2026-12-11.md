# Android 移动端测试报告（C++/QML 页面层）

- 日期：2026-12-11
- 目标：`cpp/shell/qmlui` Android APK（包名 `org.jmcomic.ui`）
- 测试环境：Windows + Android SDK 36/37 + ADB；Pixel_8a AVD（Android 36.1, x86_64, 16 KB page image）
- 被测 APK：`cpp/dist/JMComic-Qt-1.02-x86_64-nomodels.apk`（2026-12-11 17:30 构建，130,074,100 B）
- 约束：不连接生产环境；不 mock 核心业务；测试数据/日志全部落 `tests/android/_artifacts/`，结束强制 `force-stop`

## 1. 测试策略与风险清单

### 1.1 分层

| 层 | 脚本 | 真实依赖 | 说明 |
|---|---|---|---|
| 静态 APK | `test_apk_static.py` | zipfile + aapt2 + apksigner + 现有 16KB 门禁 | 不需要设备，验证包结构/签名/ABI/权限/页对齐 |
| 设备回归 | `test_device_regress.py` | 真实 adb + 模拟器/真机 + 已构建 APK | 通过 intent extra `jm.args=--regress` 跑进程内 QML 门禁，解析 logcat 汇总行 |
| 设备生命周期/稳定性 | `test_device_lifecycle.py` | 真实 adb + 模拟器/真机 | 冷启动、HOME/重启循环、强杀恢复、旋转、PSS/FD 上限、崩溃/ANR 扫描 |
| 套件入口 | `run_all.py` | 上述三者 | 单脚本可独立运行；整套运行失败返回非 0 |

### 1.2 极端场景映射

| 场景 | 真实触发 | 断言 | 状态 |
|---|---|---|---|
| 空/非法输入 | `Regression.qml`：空搜索、纯空白、非法 pageId、非法主题值、非法 bool | 不改变状态/不落盘/回落 home | 已运行通过（设备） |
| 重复/去重/容量 | 搜索历史大小写重复、容量 10、删除单条 | MRU 顺序与容量 | 已运行通过（宿主 + 设备） |
| 损坏数据 | 手工写入非 JSON `history.json` | 隔离为 `.corrupt-*`，后续写入不删除现场 | 已运行通过（宿主） |
| 状态恢复/强杀 | `force-stop` → 重启；HOME 循环 | PID 变化、进程存活、RESUMED、无 FATAL/ANR | 已运行通过（设备） |
| 旋转/配置变更 | `settings put user_rotation` 0/1/0，恢复原值 | 进程存活 + RESUMED | 已运行通过（设备） |
| 资源上限 | `dumpsys meminfo` PSS 采样 | PSS>0 且 ≤2048MB；FD<4096（可得时） | PSS 已通过；FD 因 SELinux 为 SKIP |
| 网络不可用 | `--regress` 内建 blockNetwork（死端口） | 回归 PASS/FAIL 汇总；无 QML 错误 | 已运行通过（设备） |
| 权限/签名 | 静态解析 uses-permission、apksigner v3 | 必需权限存在；签名通过；非 debuggable | 已运行通过 |
| Zip 路径穿越/重复条目 | 静态遍历所有 zip 条目 | 无 `..`/绝对路径/重复 | 已运行通过 |
| 16KB 页对齐 | zip offset + ELF PT_LOAD | 89/89 通过 | 已运行通过 |
| UI 文本注入/XSS/Unicode 输入 | Regression 定位真实 TextField，直接写入载荷并提交 | 文本原样进入 Search.query、无崩溃 | 已运行通过（桌面 182 / 设备 181） |
| 丢包/高延迟/DNS/TLS 故障 | 需要可控网络（root/代理） | 未实现 | **未覆盖** |
| 磁盘满/慢消费者/背压/大文件 | 需要破坏性资源注入 | 未实现 | **未覆盖** |
| 权限拒绝/越权 | `test_device_permissions.py` 撤销存储权限 | API 36 镜像 `pm revoke` 后仍为 granted，无法验证拒绝路径 | **未覆盖（脚本 exit 2）** |
| arm64 真机 | 需要 arm64 设备 | 未执行 | **未覆盖** |

### 1.3 Mock 边界

- 核心业务逻辑**未 mock**：回归跑在真实 APK、真实 QML、真实 `JmApi/DownloadManager` 上；静态测试用真实 `aapt2/apksigner`。
- 唯一替身是**测试 APK 与模拟器**：APK 由仓库代码构建、dev keystore 签名；模拟器是隔离环境，不是生产设备。
- `--regress` 的网络阻断是应用内真实配置（域名指向 `127.0.0.1:1`），不是网络层 mock。

## 2. 脚本清单

| 文件 | 目的 | 前置条件 | 极端触发 | 关键断言 | 清理 | 运行命令 | 预期失败模式 |
|---|---|---|---|---|---|---|---|
| `tests/android/test_apk_static.py` | 静态 APK 门禁 | Python 3；SDK build-tools（aapt2/apksigner）；NDK llvm-readelf | 重复 zip 条目、`../` 路径、0 个 .so、跨 ABI、debuggable、v2/v3 缺失 | 19 条（见 §4） | 仅临时目录 | `python tests/android/test_apk_static.py --apk <apk>` | exit 1 断言失败；2 环境缺失 |
| `tests/android/test_device_regress.py` | 设备离线回归 | adb 设备在线；APK 可安装 | 回归内的非法输入/配置/状态用例 | 汇总行存在、FAIL=0、PASS>0、无 FATAL/QML error | force-stop；默认不卸载；日志按参数保留 | `python tests/android/test_device_regress.py --serial <s> --apk <apk>` | 1 回归/超时；2 环境/安装 |
| `tests/android/test_device_lifecycle.py` | 生命周期/稳定性 | 已安装应用或 `--apk` | 10 次 HOME/启动、强杀、旋转、PSS/FD | 冷启动 ok、PID 变化、RESUMED、无 FATAL/ANR、PSS 上限 | 恢复旋转设置；force-stop；不卸载 | `python tests/android/test_device_lifecycle.py --serial <s> --cycles 5` | 1 断言；2 环境 |
| `tests/android/test_shared_net_faults.py` | 与 Android 共用的 net_client 故障注入 | 已构建 host_tests；本地回环 | 慢速滴灌、DNS 失败、TLS 握手失败、32 并发 | 12/12 断言 | 仅临时 QTcpServer | `python tests/android/test_shared_net_faults.py` | 1 断言失败；2 构建失败 |
| `tests/android/test_device_network_stress.py` | 网络降级/并发启动/低存储广播 | 模拟器；已安装应用 | `adb emu network delay/speed`、8 并发 am start、DEVICE_STORAGE_LOW | 回归汇总 PASS/FAIL、进程/RESUMED、无 FATAL | 恢复网络与存储广播；force-stop | `python tests/android/test_device_network_stress.py --serial <s>` | 1 断言/超时；2 环境 |
| `tests/android/test_device_permissions.py` | 权限拒绝启动门禁 | 已安装包；可撤销的存储权限 | 撤销后启动 | 进程/RESUMED/无 FATAL；撤销失败则 exit 2 | 恢复原授权；force-stop | `python tests/android/test_device_permissions.py --serial <s>` | 2 权限不可撤销（本轮实测） |
| `tests/android/run_all.py` | 整套运行 | 同上 | — | 任一脚本非 0 即失败 | 由子脚本负责 | `python tests/android/run_all.py --serial <s> --apk <apk>` | 1 子脚本失败；2 无设备/APK |

> 完整文件内容已落盘（825/818/1150/116 行），未在报告里重复粘贴以免失真；路径与运行命令即上述文件。

## 3. 实际运行与输出摘要

### 3.1 静态 APK（已运行通过）

```powershell
python tests/android/test_apk_static.py --apk cpp/dist/JMComic-Qt-1.02-x86_64-nomodels.apk
```

摘要：`SUMMARY: PASS (19/19)`，exit 0。关键值：包名 `org.jmcomic.ui`；minSdk 34 / targetSdk 34；ABI 只有 `x86_64`；89 个 `.so` 全部 STORED 且 16 KB 对齐；签名 v3=true；非 debuggable。

### 3.2 设备回归（已运行通过）

```powershell
python tests/android/test_device_regress.py --serial emulator-5554 --no-install --timeout 240
```

摘要：`找到汇总行：PASS 181 / FAIL 0 / SKIP 5`；`FAIL=0`；无 FATAL/QML error；exit 0。

说明：桌面同版本回归为 PASS 182 / SKIP 4；Android 多 1 个 SKIP、少 1 个 PASS，是“活动任务重复 resume”用例在模拟器时序下未进入 Fetching/Running 分支，按设计 SKIP，不冒充通过。新增 5 条搜索框极端输入断言（Unicode/RTL/组合字符、HTML/SQL/路径注入、4096 字符、空白输入）已在两端通过。

### 3.3 设备生命周期（已运行通过）

```powershell
python tests/android/test_device_lifecycle.py --serial emulator-5554 --cycles 5 --timeout 180
```

摘要：`RESULT: PASS | checks=75`，`checks_fail=0 checks_skip=1`，exit 0。SKIP 项为 FD/句柄数：非 debuggable 包在 SELinux 下不能读 `/proc/<pid>/fd`，`dumpsys meminfo` 也不提供 Objects；PSS 断言已通过。

### 3.4 整套运行（已运行通过）

```powershell
python tests/android/run_all.py --serial emulator-5554 --apk cpp/dist/JMComic-Qt-1.02-x86_64-nomodels.apk --cycles 3 --device-timeout 180
```

摘要：

```text
static-apk           PASS  exit=0  12.1s
device-regress       PASS  exit=0  32.7s
device-lifecycle     PASS  exit=0  27.4s
```

exit 0。

## 4. 覆盖矩阵（场景-脚本-断言-状态）

| 场景 | 脚本 | 断言 | 状态 |
|---|---|---|---|
| APK 存在/非空/ZIP CRC | static | `apk_exists_nonempty`、`zip_integrity` | 已运行通过 |
| 重复条目/路径穿越 | static | `zip_duplicate_entries`、`zip_entry_paths` | 已运行通过 |
| 包名/入口/ABI/minSdk/targetSdk | static | 5 条 aapt2 断言 | 已运行通过 |
| 三项权限 | static | `permission:*` | 已运行通过 |
| 原生库存在/STORED/16KB | static | `native_libs_x86_64_present`、`zip_stored_aligned`、`elf_16kb_pt_load` | 已运行通过 |
| 签名 v2/v3、非 debuggable | static | `apksigner_verify_v2_or_v3`、`not_application_debuggable` | 已运行通过 |
| 单 ABI 布局 | static | `native_abi_layout_x86_64_only` | 已运行通过 |
| QML 全页回归 | device-regress | `PASS 176 / FAIL 0` | 已运行通过 |
| 冷启动/HOME 循环/强杀恢复 | lifecycle | 进程/ACTIVITY/PID/无 FATAL | 已运行通过 |
| 旋转与设置恢复 | lifecycle | 0/1/0 + RESUMED + 恢复原值 | 已运行通过 |
| PSS 上限 | lifecycle | >0 且 ≤2048MB | 已运行通过 |
| FD 上限 | lifecycle | <4096 | **SKIP（SELinux 限制）** |
| 文本注入/Unicode 输入 | — | — | **未覆盖** |
| 网络丢包/DNS/TLS | — | — | **未覆盖** |
| 磁盘满/背压/并发 | — | — | **未覆盖** |
| 网络延迟/低速 + 并发启动 + 低存储广播 | network_stress | 降级网络下 PASS 181 / FAIL 0；8 并发后 RESUMED；低存储广播后存活 | 已运行通过 |
| 慢消费者/背压 | shared_net_faults | 滴灌响应 700ms 超时；32 并发只接受 1 个 | 已运行通过（12/12） |
| DNS/TLS 失败 | shared_net_faults | `.invalid` → DnsError；https→明文服务端握手失败 | 已运行通过（12/12） |
| 实际磁盘写满 | — | 需要独立配额/可丢弃镜像 | **未覆盖（仅模拟低存储广播）** |
| 权限拒绝/越权 | permissions | API 36 无法撤销 → 未验证 | **未覆盖（exit 2）** |
| arm64 真机 | — | — | **未覆盖** |

## 5. 阻塞问题 / 假设 / 未验证风险

1. **UI 文本输入已改为真实 TextField 驱动**：Regression 在搜索页对象树里定位 `TextField`，直接写入载荷并触发 `accepted()`，不依赖坐标/uiautomator；Unicode、注入载荷、4096 字符、空白输入均已在桌面与模拟器通过。
2. **网络故障注入未实现**：模拟器上切换 Wi-Fi/移动数据/飞行模式需要系统权限且会污染设备状态；没有受控代理/延迟注入环境。当前只覆盖 `--regress` 的应用内断网路径。
3. **资源类破坏性用例未实现**：磁盘满、慢消费者、队列满、并发下载需要独立可丢弃的模拟器/容器和配额，当前未做，避免污染宿主。
4. **FD 上限 SKIP**：非 debuggable 包在 SELinux 下读不到 `/proc/<pid>/fd`；未用 root/run-as 绕过。
5. **只验证 x86_64 模拟器**：arm64 真机/16KB arm64 APK 未在本轮运行。
6. **测试支撑改动**：Android 上 `Regression::Out` 增加 `qInfo("regress: ...")`，否则 stdout 不进 logcat，设备脚本无法读取汇总行。该改动只影响回归日志，不改变业务逻辑；APK 已用 dev keystore 重新构建。
7. 模拟器测试前因旧包签名不同，执行过一次 `adb uninstall org.jmcomic.ui`；后续用同一 dev keystore 覆盖安装。设备脚本默认不卸载应用。

## 6. 复现环境

- AVD：`Pixel_8a`（`system-images;android-36.1;google_apis_ps16k;x86_64`）
- 启动：`emulator -avd Pixel_8a -no-window -no-audio -no-boot-anim -gpu swiftshader_indirect -no-snapshot-load -no-snapshot-save`
- 设备：`emulator-5554`，`sys.boot_completed=1`
- 构建：`powershell -File cpp/shell/qmlui/build_android.ps1 -Abi x86_64 -VersionName 1.02 -NoModels`
- 产物：`cpp/dist/JMComic-Qt-1.02-x86_64-nomodels.apk`

## 7. 追加：网络降级与并发压测（2026-12-11 晚）

`python tests/android/test_device_network_stress.py --serial emulator-5554 --timeout 300` → **PASS checks=10**：

- `adb emu network delay gprs`（min latency 35ms / max 200ms）下运行回归：**PASS 181 / FAIL 0 / SKIP 5**
- 8 个并发 `am start`：进程存活、Activity RESUMED、无 FATAL
- `DEVICE_STORAGE_LOW` 广播：进程存活、RESUMED
- finally 已恢复 `network delay none` / `speed full` / `DEVICE_STORAGE_OK`

边界：**实际写满磁盘未做**（只发低存储广播，不填满 /data）；慢消费者/背压/大规模并发下载仍需独立可丢弃环境。


## 8. 追加：net_client 故障注入（2026-12-11 晚）

`python tests/android/test_shared_net_faults.py` → **12 passed, 0 failed**：

- 慢速滴灌（声明 1000B、每 50ms 发 10B）→ `TimeOut`（背压）
- `jmcomic-regress.invalid` → `DnsError`（宿主代理已关闭）
- `https://` 打本地明文端口 → TLS 握手失败（非成功）
- 32 个并发 `Get` → 仅 1 个被接受，31 个被单通道背压拒绝

说明：该测试链接的是与 Android 相同的 `net_client.cpp`，属于共享网络层；设备端网络降级另由 `test_device_network_stress.py` 覆盖（PASS checks=10）。**实际写满磁盘仍未实现**。
