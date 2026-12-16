# 桌面生命周期 / 升级回滚测试报告（2026-12-11）

> **历史快照（2026-12-15 标注）**：本文数字为当时一次性手写记录，已过时；当前测试状态以 runner 输出生成的最新报告为准（见 [test_status_2026-12-15.md](test_status_2026-12-15.md) / `tools/gen_test_report.py`）。

## 脚本

- `tests/desktop/test_desktop_lifecycle.ps1`
- `tests/desktop/test_desktop_upgrade.ps1`
- `tests/desktop/run_all.ps1`

## 实测结果

| 脚本 | 命令 | 结果 |
|---|---|---|
| lifecycle | `powershell -NoProfile -ExecutionPolicy Bypass -File tests\desktop\test_desktop_lifecycle.ps1` | **PASS 92/92** |
| upgrade | `powershell ... -File tests\desktop\test_desktop_upgrade.ps1` | **PASS 32/32** |
| suite | `powershell ... -File tests\desktop\run_all.ps1` | **PASS，exit 0** |

> **勘误（2026-12-15）**：上表 `suite PASS` 是 2026-12-11 的当时记录，不能代表全绿：复核时 `tests/desktop/test_desktop_security_scan.py` 实测为 `RESULT: FAIL (files=183, hits=8, allowed=4)`（exit 1）。C-03 整改（`host_tests/` 排除、行级精确白名单与删除路径审计）后已实跑 `RESULT: PASS (files=164, hits=0, allowed=9)`；当前 suite / security scan 等桌面门禁状态以生成报告为准，不在此处手写更新。

### lifecycle 覆盖
冷启动、5 轮强杀/重启、崩溃标记扫描、WorkingSet/PrivateMemory/HandleCount 采样与上限、3 实例并发启动（未断言单实例，产品无锁）、运行中 resize 800×600/1280×800、QT_SCALE_FACTOR=1.5。

### upgrade 覆盖
v1 配置真实迁移到 schema 2、backup/v1 原始字节、幂等（backup 大小/哈希/mtime 不变）、回滚后再次迁移、只读缓存目录启动、损坏 ui.ini 隔离并启动。

## 关键修复

初版 upgrade 脚本全部失败，根因不是 DataMigrator，而是测试目录放在 `%TEMP%`：Qt 进程完整性级别低于 Temp 目录，`AppPaths::ProbeWritable` 拒绝该目录，导致 `JM_UI_CONFIG` 不生效、应用回退到真实配置。测试根目录改到 `%USERPROFILE%\AppData\LocalLow\jmcomic-upgrade-*` 后 32/32 通过。

## 未覆盖

- 低磁盘配额目录（需要独立 VHD/配额环境）。
- 单实例：产品未实现，脚本只验证多实例共存，不声称单实例通过。

## 追加：并发实例与低磁盘（2026-12-11）

| 脚本 | 状态 |
|---|---|
| `tests/desktop/test_desktop_concurrent_instances.ps1` | **已运行通过**：2 实例同配置并发存活、无 `.corrupt-*`、`ui.ini` 仍含 `themeMode=dark`；产品无单实例锁，不声称单实例通过 |
| `tests/desktop/test_desktop_disk_quota.ps1` | **未运行（exit 2）**：需要管理员创建/挂载 64MB VHD；当前会话非管理员 |

低磁盘脚本包含完整的 diskpart 创建/挂载/格式化、填充至 <8MB、启动断言、finally 卸载清理；未执行，风险未验证。
