#!/usr/bin/env bash
# C1 网络层桌面闭环：编译并运行 host_test_net_client（链接真实 net_client.cpp）。
#
# 用法：
#   bash cpp/shell/host_tests/run_host_tests.sh
#   QT_PREFIX=/opt/Qt/6.12.0/gcc_64 bash .../run_host_tests.sh
#
# 退出码 0 = 全 PASS。
set -euo pipefail

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
BUILD_DIR=${BUILD_DIR:-$HERE/build}

QT_PREFIX=${QT_PREFIX:-}
if [ -z "$QT_PREFIX" ]; then
  for cand in "${QTDIR:-}" "$HOME/Qt/6.12.0/gcc_64" "/c/Qt/6.12.0/mingw_64" \
              "C:/Qt/6.12.0/mingw_64" "/opt/Qt/6.12.0/gcc_64"; do
    if [ -n "$cand" ] && [ -f "$cand/lib/cmake/Qt6/Qt6Config.cmake" ]; then
      QT_PREFIX=$cand
      break
    fi
  done
fi
[ -n "$QT_PREFIX" ] || {
  echo "[fail] 找不到宿主 Qt6（含 Qt6Config.cmake）；请用 QT_PREFIX=... 指定"
  exit 1
}

# Ninja / 编译器若不在 PATH，尝试 Qt 自带的那份（Windows 安装器常见布局）
CMAKE_EXTRA=()
if ! command -v ninja >/dev/null 2>&1 && [ -x "/c/Qt/Tools/Ninja/ninja.exe" ]; then
  CMAKE_EXTRA+=(-G Ninja -DCMAKE_MAKE_PROGRAM=C:/Qt/Tools/Ninja/ninja.exe)
fi
if [ -x "/c/Qt/Tools/mingw1310_64/bin/g++.exe" ] && [ ! -x /usr/bin/g++ ]; then
  CMAKE_EXTRA+=(-DCMAKE_CXX_COMPILER=C:/Qt/Tools/mingw1310_64/bin/g++.exe)
fi

cmake -S "$HERE" -B "$BUILD_DIR" -DCMAKE_PREFIX_PATH="$QT_PREFIX" ${CMAKE_EXTRA[@]+"${CMAKE_EXTRA[@]}"}
cmake --build "$BUILD_DIR"

export PATH="$QT_PREFIX/bin:$PATH"
export LD_LIBRARY_PATH="$QT_PREFIX/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"

# 跑全部宿主二进制。任何一项失败都让脚本以非 0 退出（旧版只跑了 net_client，
# 其余 4 个编译出来却从不执行——接线缺失）。
FAILED=0
run_one() {
  local name=$1; shift
  local exe="$BUILD_DIR/$name"
  [ -x "$exe" ] || exe="$exe.exe"
  if [ ! -x "$exe" ]; then
    echo "== $name == MISSING ($exe)"
    FAILED=1
    return
  fi
  echo "== $name $* =="
  "$exe" "$@" || FAILED=1
}

run_one host_test_net_client
run_one host_test_jm_crypto
run_one host_test_jm_webp
run_one host_test_data_migrator
run_one host_test_qml_core\nrun_one host_test_update\nrun_one host_test_account\nrun_one host_test_sr_nas\nrun_one host_test_download
# jm_api 默认模式会打真网（仅手动）；CI/本地门禁只跑离线解析契约。
run_one host_test_jm_api --parse-login
run_one host_test_jm_api --parse-album\nrun_one host_test_jm_api --parse-favorites\nrun_one host_test_jm_api --parse-items\nrun_one host_test_jm_api --parse-comments

if [ "$FAILED" -eq 0 ]; then
  echo "[ok] host tests: ALL PASS"
else
  echo "[fail] host tests: 有失败项（见上）"
fi
exit "$FAILED"