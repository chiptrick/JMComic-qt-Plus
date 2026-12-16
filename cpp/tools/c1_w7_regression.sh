#!/usr/bin/env bash
# c1_w7_regression.sh - 已退役（RETIRED，2026-12-15，B-09 / P1-28）。
#
# 退役原因：
#   1. 目标 c1shell 在当前源码不可构建：cpp/shell/main.cpp:253 调用
#      reader_->RunSelfTest()，但 cpp/shell/reader.h 没有 RunSelfTest 声明/定义（H-09），
#      原 android/c1_shell 工程目录也已不存在；
#   2. 脚本依赖的 selftest 日志协议（"selftest done pages="）已从源码删除；
#   3. 原实现把 APK 门禁用 `|| true` 吞掉、安装失败/性能项不计入退出码（P1-28）。
# 依据任务清单 B-09："c1_w7 修正字符串或随 c1shell 退役"。
#
# 替代入口：
#   * QML 回归门禁：tools/regress_matrix.ps1（jmcomic_qml.exe --regress）
#   * 桌面行为/生命周期/升级：tests/desktop/run_all.ps1
# 原脚本完整实现保留在 git 历史：git show 40d1adc:cpp/tools/c1_w7_regression.sh
#
# 退出码：2（ENV / 已退役，未执行任何真机回归）；--help 返回 0 仅打印说明。
set -euo pipefail

if [ "${1:-}" = "-h" ] || [ "${1:-}" = "--help" ]; then
  echo "c1_w7_regression.sh 已退役：目标 c1shell 不可构建且 selftest 日志协议已移除。"
  echo "请使用 tools/regress_matrix.ps1 或 tests/desktop/run_all.ps1；原实现见 git 历史。"
  exit 0
fi

echo "[RETIRED] c1_w7_regression.sh 已退役（目标 c1shell 当前不可构建，且 selftest 日志协议已移除）。" >&2
echo "[RETIRED] 本脚本不再执行真机取证；请使用 tools/regress_matrix.ps1 / tests/desktop/run_all.ps1。" >&2
echo "[RETIRED] 原实现保留在 git 历史：git show 40d1adc:cpp/tools/c1_w7_regression.sh" >&2
exit 2
