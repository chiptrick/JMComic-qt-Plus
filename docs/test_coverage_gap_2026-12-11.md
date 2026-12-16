# 测试场景覆盖缺口分析（2026-12-11）

> **历史快照（2026-12-15 标注）**：本文数字为当时一次性手写记录，已过时；当前测试状态以 runner 输出生成的最新报告为准（见 [test_status_2026-12-15.md](test_status_2026-12-15.md) / `tools/gen_test_report.py`）。

已有：QML `--regress` + 六视口、6 个宿主测试（net_client 含故障注入）、桌面生命周期/升级/并发、Android APK 静态/设备回归/生命周期/网络压测、data_migrator、model_store。

结论：**UI 外壳与进程级质量门禁较完整，但核心业务链路仍有大块空白**。

## P0（核心业务，建议优先补）

| 场景 | 现状 | 缺失脚本 |
|---|---|---|
| 下载全链路 | 仅 Regression 的假任务状态断言，无真实 HTTP/文件 | `test_download_e2e`：mock `/chapter` + 图床，暂停/继续/重试/重复入队/半截页/meta 损坏/并发队列 |
| JM API 契约 | 仅离线 login/album/chapter 解析 | `test_jm_api_contract`：search/favorite/folder/watchlist/comments/serialization/promote/latest/daily 的字段、分页、401 |
| 登录/会话 | 仅假会话 logout 断言 | `test_session_flow`：登录成功/失败、401 过期、重启恢复、退出清 AVS |
| 更新包 | 仅代码修复，无端到端 | `test_update_e2e`：复用 `cpp/tools/update_mock_server.py`，sha 缺失/错误/截断/status 0/取消/超时 |
| 账号网页流程 | `account_mock_server.py` 未被使用 | `test_account_mock`：/signup /lost /confirm /captcha、toastr 错误、验证码图片 |
| 阅读器 | 仅打开空页 | `test_reader_local`：真实图片目录、翻页/缩放/双页/RTL/损坏图片/预取缓存 |
| SR 模型/后端 | 仅 model_store 自检 | `test_sr_plugin`：安装/卸载/路径穿越/alsoBundled、runtime 安装、onnx/vk 推理 |

## P1

| 场景 | 现状 | 缺失 |
|---|---|---|
| NAS WebDAV | 仅代码修复 | PROPFIND/GET、同源过滤、认证失败、下载原子性 |
| 网络高级 | host net 基础故障 | QUIC/H3/ECH/DoH、节点测速、TLS 证书过期、代理回退 |
| 桌面发布包 | 仅 APK 静态 | exe 签名、DLL 依赖/架构、便携包/安装包完整性 |
| 可访问性/i18n | 无 | 键盘焦点顺序、屏幕阅读器标签、翻译缺失、RTL、字号 150%+ |
| 安全 | 零散 | session.ini 权限/明文、日志脱敏、路径穿越单测、更新包签名 |
| 桌面交互 | 分辨率/DPI/并发已有 | 多显示器、睡眠唤醒、最小化、下载中关闭窗口 |
| Android 真机 | x86_64 模拟器 | arm64 真机、QNN/NPU、SAF/文件选择、Doze/后台杀、分屏/折叠屏 |
| 磁盘满 | 桌面脚本需管理员 VHD；Android 仅低存储广播 | 真正写满磁盘下的下载/配置降级 |
| 单实例 | 产品无锁 | 需产品先实现，否则只能测多实例共存 |

## P2

- 长稳/性能红线：冷启动 SLO、导航 1 小时 RSS 趋势、UI p95、下载峰值内存。
- CI：当前测试未接入 CI，PR 不跑 C++/QML/桌面/Android。
- 遗留 Python：`test_sr_model_table_a3a.py` / `test_a3a_download_e2e.py` 未运行（缺 PySide6）。

## 可复用资产

- `cpp/tools/account_mock_server.py`、`update_mock_server.py`
- `cpp/shell/host_tests/host_test_jm_api.cpp` 的解析 fixture
- `docs/testdata/http/*.png`、`tools/e2e/testdata/pages_standard`
- `host_test_data_migrator`、`host_test_net_client` 的本地服务端骨架

## 2026-12-11 进展

已完成并实测：
- 会话 401/过期/恢复/退出：Regression 新增 11 条断言（桌面 PASS 193 / FAIL 0 / SKIP 4）。
- 阅读器本地图片：真实 PNG 3 张、Reader.total/pages/current/loading/error 断言通过。
- JM API 离线契约：`--parse-favorites` 8 条、`--parse-items` 21 条、`--parse-comments` 35 条，全部 ALL PASS；已接入 `run_host_tests.sh`。
- 桌面发布包：PE x86-64 / DLL 依赖解析 PASS；签名未签 SKIP。

> **勘误（2026-12-15）**：上面「`--parse-favorites` / `--parse-items` / `--parse-comments` … 已接入 `run_host_tests.sh`」在复核时并不成立：脚本 `:67` 的四项被字面 `\n` 连成一次调用（首参 `host_test_qml_corenrun_one`），`--parse-*` 实际没有执行。A-01/A-02 已修掉 `run_host_tests.sh` 的字面 `\n`，`host_test_jm_api` 现由 `--parse-all` 单入口离线执行（无 `--live` 时绝不发真网请求，输出 `[offline]` 标记与 `PASS n / FAIL m / SKIP 0` 汇总行），由 `run_host_tests.sh` 汇总行与生成报告校验。

仍未完成：下载 E2E、更新包 E2E、账号 mock、SR 插件/NAS、QUIC/H3/ECH/DoH、可访问性/i18n、安全日志脱敏、桌面多显示器/睡眠、Android 真机（按要求延后）。
