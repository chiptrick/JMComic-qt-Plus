#!/usr/bin/env bash
# C1 网络层桌面闭环：编译并运行全部宿主二进制（19/19，与 CMakeLists.txt 的
# add_executable 一一对应）。链接的是真实实现，不是替身。
#
# 用法：
#   bash cpp/shell/host_tests/run_host_tests.sh
#   QT_PREFIX=/opt/Qt/6.12.0/gcc_64 bash .../run_host_tests.sh
#   BUILD_DIR=/c/Users/me/AppData/Local/Temp/jm-host-build bash .../run_host_tests.sh
#   HOST_TEST_TIMEOUT=600 bash .../run_host_tests.sh     # 单个二进制超时秒数（默认 300）
#
# 退出码（A-04 统一四态）：
#   0 = 全部目标 PASS
#   1 = 任一目标 FAIL（断言失败 / 超时 / 缺汇总行 / 0 断言 / PASS 低于基线 / SKIP 超限）
#   3 = 无 FAIL，但有目标因环境不足 SKIP 返回 ENV（未验证，非通过）
set -euo pipefail

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
REPO_ROOT=$(cd "$HERE/../../.." && pwd)
BUILD_DIR=${BUILD_DIR:-$HERE/build}
HOST_TEST_TIMEOUT=${HOST_TEST_TIMEOUT:-300}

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

# 供 test_reader_vm 在仓库树外的独立构建目录里定位 docs/testdata 夹具（RepoFile 回退）。
if command -v cygpath >/dev/null 2>&1; then
  JM_REPO_ROOT=$(cygpath -m "$REPO_ROOT")
else
  JM_REPO_ROOT=$REPO_ROOT
fi
export JM_REPO_ROOT

# SR 运行时资产（qsb 着色器 / sr_models / onnxruntime.dll）默认来自 qmlui 构建产物，
# 与 tools/run-sr-vulkan-test.ps1 同口径。未显式指定时自动探测；都找不到时
# test_reader_vm / test_batch_sr / test_sr_vulkan 会按 SKIP 返回 rc=3（ENV，未验证），
# 不会伪装成通过。要强制"缺依赖"场景，可把 SR_APP_BUILD 指向不存在的目录并清空
# JM_VK_SHADER_DIR / JM_SR_MODEL_DIR / JM_ORT_DIR。
SR_APP_BUILD=${SR_APP_BUILD:-$HERE/../qmlui/build}
to_win_path() {
  if command -v cygpath >/dev/null 2>&1; then cygpath -m "$1"; else printf '%s' "$1"; fi
}
if [ -z "${JM_VK_SHADER_DIR:-}" ] && [ -d "$SR_APP_BUILD/generated/vkshaders" ]; then
  JM_VK_SHADER_DIR=$(to_win_path "$SR_APP_BUILD/generated/vkshaders")
fi
if [ -z "${JM_SR_MODEL_DIR:-}" ] && [ -d "$SR_APP_BUILD/sr_models" ]; then
  JM_SR_MODEL_DIR=$(to_win_path "$SR_APP_BUILD/sr_models")
fi
if [ -z "${JM_ORT_DIR:-}" ] && [ -f "$SR_APP_BUILD/onnxruntime.dll" ]; then
  JM_ORT_DIR=$(to_win_path "$SR_APP_BUILD")
fi
if [ -n "${JM_VK_SHADER_DIR:-}" ]; then export JM_VK_SHADER_DIR; fi
if [ -n "${JM_SR_MODEL_DIR:-}" ]; then export JM_SR_MODEL_DIR; fi
if [ -n "${JM_ORT_DIR:-}" ]; then export JM_ORT_DIR; fi

# ---------------------------------------------------------------------------
# 目标元数据（19 个，顺序与 cpp/shell/host_tests/CMakeLists.txt 的 add_executable 对齐）
#
# BASELINE：PASS 下限（只允许升，不允许降）。数值来源：2026-12-15 在 HEAD 40d1adc
#   的隔离整改分支上，用系统临时目录里的独立构建逐个实跑汇总行得到（不含共享
#   build-win）；test_reader_vm 的 209 含强化后的 RDR-E16 断言，test_sr_vulkan 的
#   基线为 0（无 Vulkan 设备时整组 SKIP，返回 ENV=3，只校验 SKIP 上限）。
# MAX_SKIP：允许的未验证用例上限（缺 ORT/模型/GPU/着色器时的 SKIP 数）。
# LEGACY：二进制只输出 `ALL PASS` / `N FAILURE(S)`、没有数值 PASS 计数，
#   只能校验 rc==0 且输出含 ALL PASS（待对应测试文件补数值汇总行后移出本表）。
# REQUIRE_MARKER：输出必须包含的标记（host_test_jm_api 离线模式必须打印 [offline]）。
# ---------------------------------------------------------------------------
declare -A BASELINE=(
  [host_test_net_client]=47
  [host_test_update]=250
  [host_test_jm_crypto]=61
  [host_test_jm_api]=89
  [host_test_api_parity]=137
  [host_test_jm_webp]=34
  [host_test_data_migrator]=196
  [host_test_qml_core]=40
  [host_test_account]=115
  [host_test_sr_nas]=145
  [host_test_download]=114
  [host_test_config_lock]=122
  [test_category_api_parse]=116
  [test_login_request]=24
  [test_local_favorites]=297
  [test_qml_viewmodels]=824
  [test_reader_vm]=584
  [test_batch_sr]=65
  [test_sr_vulkan]=5
)
declare -A MAX_SKIP=(
  [host_test_jm_api]=0
  [test_reader_vm]=9
  [test_batch_sr]=6
  [test_sr_vulkan]=7
)
declare -A LEGACY=(
)
declare -A REQUIRE_MARKER=(
  [host_test_jm_api]="[offline]"
)

# ---------------------------------------------------------------------------
# 汇总行解析：兼容现有各种格式，取日志里最后一条数值汇总
#   `PASS n / FAIL m / SKIP k`（host_test_jm_api / test_batch_sr / test_reader_vm / 新测试）
#   `PASS n / FAIL m`（host_test_api_parity / test_login_request / 旧式）
#   `SUMMARY: PASS n FAIL m SKIP k`（test_sr_vulkan）
#   `RESULT pass=n fail=m`（host_test_sr_nas）
#   `n passed, m failed` / `account E2E summary: n passed, m failed, k checks`
#   legacy：`ALL PASS` / `N FAILED` / `N FAILURE(S)`
# 输出：`pass fail skip kind`（kind=numeric|legacy）；没有可识别汇总返回 1。
# ---------------------------------------------------------------------------
parse_summary() {
  local log=$1
  local line
  line=$(grep -aE \
      -e 'PASS [0-9]+ / FAIL [0-9]+ / SKIP [0-9]+' \
      -e 'PASS [0-9]+ / FAIL [0-9]+' \
      -e '^SUMMARY: PASS [0-9]+ FAIL [0-9]+ SKIP [0-9]+' \
      -e '^RESULT pass=[0-9]+ fail=[0-9]+' \
      -e '[0-9]+ passed, [0-9]+ failed' \
      "$log" | tail -n 1 || true)
  if [ -n "$line" ]; then
    if [[ "$line" =~ PASS[[:space:]]+([0-9]+)[[:space:]]*/[[:space:]]*FAIL[[:space:]]+([0-9]+)[[:space:]]*/[[:space:]]*SKIP[[:space:]]+([0-9]+) ]]; then
      echo "${BASH_REMATCH[1]} ${BASH_REMATCH[2]} ${BASH_REMATCH[3]} numeric"
      return 0
    fi
    if [[ "$line" =~ PASS[[:space:]]+([0-9]+)[[:space:]]*/[[:space:]]*FAIL[[:space:]]+([0-9]+) ]]; then
      echo "${BASH_REMATCH[1]} ${BASH_REMATCH[2]} 0 numeric"
      return 0
    fi
    if [[ "$line" =~ SUMMARY:[[:space:]]*PASS[[:space:]]+([0-9]+)[[:space:]]+FAIL[[:space:]]+([0-9]+)[[:space:]]+SKIP[[:space:]]+([0-9]+) ]]; then
      echo "${BASH_REMATCH[1]} ${BASH_REMATCH[2]} ${BASH_REMATCH[3]} numeric"
      return 0
    fi
    if [[ "$line" =~ RESULT[[:space:]]+pass=([0-9]+)[[:space:]]+fail=([0-9]+) ]]; then
      echo "${BASH_REMATCH[1]} ${BASH_REMATCH[2]} 0 numeric"
      return 0
    fi
    if [[ "$line" =~ ([0-9]+)[[:space:]]+passed,[[:space:]]+([0-9]+)[[:space:]]+failed ]]; then
      echo "${BASH_REMATCH[1]} ${BASH_REMATCH[2]} 0 numeric"
      return 0
    fi
  fi
  # legacy：ALL PASS（有逐条 [ok] 输出时用它数出 PASS 数，否则记 legacy）
  if grep -aqE '(^|: )ALL PASS$' "$log"; then
    local ok_count
    ok_count=$(grep -ac '^\[ok\]' "$log" || true)
    if [ "$ok_count" -gt 0 ]; then
      echo "$ok_count 0 0 numeric"
    else
      echo "0 0 0 legacy"
    fi
    return 0
  fi
  # legacy 失败：N FAILED / N FAILURE(S) / FAILED
  local fail_line
  fail_line=$(grep -aE '(^|[^0-9])([0-9]+ FAILED|[0-9]+ FAILURE\(S\)|FAILED$)' "$log" | tail -n 1 || true)
  if [ -n "$fail_line" ]; then
    if [[ "$fail_line" =~ ([0-9]+)[[:space:]]+FAILURE\(S\) ]]; then
      echo "0 ${BASH_REMATCH[1]} 0 numeric"
      return 0
    fi
    if [[ "$fail_line" =~ ([0-9]+)[[:space:]]+FAILED ]]; then
      echo "0 ${BASH_REMATCH[1]} 0 numeric"
      return 0
    fi
    echo "0 1 0 numeric"
    return 0
  fi
  return 1
}

PASS_COUNT=0
FAIL_COUNT=0
ENV_COUNT=0

record_pass() { PASS_COUNT=$((PASS_COUNT + 1)); printf '== %s == PASS (%s)\n' "$1" "$2"; }
record_env()  { ENV_COUNT=$((ENV_COUNT + 1)); printf '== %s == ENV (%s)\n' "$1" "$2"; }
record_fail() { FAIL_COUNT=$((FAIL_COUNT + 1)); printf '== %s == FAIL (%s)\n' "$1" "$2"; }

# 判定单个二进制结果：要求 FAIL==0、PASS>=基线、SKIP<=K；rc==3 记 ENV（非通过）；
# 缺失汇总 / 0 断言（非 ENV）判 FAIL。
check_result() {
  local name=$1 rc=$2 log=$3
  local parsed pass fail skip kind base
  if ! parsed=$(parse_summary "$log"); then
    record_fail "$name" "无汇总行（缺少 PASS/FAIL 计数）"
    return
  fi
  read -r pass fail skip kind <<<"$parsed"
  base=${BASELINE[$name]:-0}

  if [ -n "${REQUIRE_MARKER[$name]:-}" ] && ! grep -aqF -- "${REQUIRE_MARKER[$name]}" "$log"; then
    record_fail "$name" "输出缺少必需标记 ${REQUIRE_MARKER[$name]}"
    return
  fi

  # 断言失败数必须为 0（即使 rc==3 也不能掩盖 FAIL）
  if [ "$kind" = "numeric" ] && [ "$fail" -ne 0 ]; then
    record_fail "$name" "FAIL=$fail > 0"
    return
  fi

  if [ "$rc" -eq 3 ]; then
    # ENV：环境不足导致 SKIP（未验证，非通过）；仍受 SKIP 上限与 PASS 基线约束
    if [ "$kind" = "numeric" ]; then
      if [ "$pass" -lt "$base" ]; then
        record_fail "$name" "ENV 但 PASS=$pass 低于基线 $base"
        return
      fi
    fi
    if [ "$skip" -gt "${MAX_SKIP[$name]:-0}" ]; then
      record_fail "$name" "ENV 但 SKIP=$skip 超过上限 ${MAX_SKIP[$name]:-0}"
      return
    fi
    record_env "$name" "SKIP=$skip（环境不足，未验证）"
    return
  fi

  if [ "$rc" -ne 0 ]; then
    record_fail "$name" "rc=$rc"
    return
  fi

  if [ "$kind" = "legacy" ]; then
    # 旧式 `ALL PASS`：没有数值计数，只能信任 rc==0 + 显式 ALL PASS（见 LEGACY 注释）
    record_pass "$name" "ALL PASS（legacy，无 PASS 计数）"
    return
  fi

  if [ $((pass + fail)) -le 0 ]; then
    record_fail "$name" "0 断言（PASS=0 FAIL=0）"
    return
  fi
  if [ "$pass" -lt "$base" ]; then
    record_fail "$name" "PASS=$pass 低于基线 $base"
    return
  fi
  if [ "$skip" -gt "${MAX_SKIP[$name]:-0}" ]; then
    record_fail "$name" "SKIP=$skip 超过上限 ${MAX_SKIP[$name]:-0}"
    return
  fi
  if [ "$skip" -gt 0 ]; then
    # SKIP 未验证不得计入通过（即使二进制错误地以 0 退出）
    record_env "$name" "rc=0 但 SKIP=$skip（未验证，不计通过）"
    return
  fi
  record_pass "$name" "PASS=$pass FAIL=$fail SKIP=$skip"
}

# 跑一个目标：带外部超时（超时按 FAIL 处理），捕获输出后解析汇总行。
run_one() {
  local name=$1; shift
  local exe="$BUILD_DIR/$name"
  [ -x "$exe" ] || exe="$exe.exe"
  if [ ! -x "$exe" ]; then
    echo "== $name == MISSING ($exe)"
    record_fail "$name" "MISSING：找不到可执行文件"
    return
  fi
  echo "== $name $* =="
  local log rc t0
  t0=$SECONDS
  log=$(mktemp "${TMPDIR:-/tmp}/jm-host-test-XXXXXX.log")
  if timeout -k 5 "$HOST_TEST_TIMEOUT" "$exe" "$@" >"$log" 2>&1; then
    rc=0
  else
    rc=$?
  fi
  # 统一去掉 CR，避免 `ALL PASS$` 之类的行尾匹配受 Windows CRLF 影响
  tr -d '\r' <"$log" >"$log.clean" && mv "$log.clean" "$log"
  cat "$log"
  echo "   ($name 用时 $((SECONDS - t0))s)"
  if [ "$rc" -eq 124 ] || [ "$rc" -eq 137 ]; then
    record_fail "$name" "TIMEOUT：超过 ${HOST_TEST_TIMEOUT}s"
  else
    check_result "$name" "$rc" "$log"
  fi
  rm -f "$log" "$log.clean"
}

# 19 个目标（与 CMakeLists 的 add_executable 一致，19/19 全覆盖）。
run_one host_test_net_client
run_one host_test_update
run_one host_test_jm_crypto
# jm_api 只跑离线解析（--parse-all）：无 --live 时绝不发真网请求。
run_one host_test_jm_api --parse-all
run_one host_test_api_parity
run_one host_test_jm_webp
run_one host_test_data_migrator
run_one host_test_qml_core
run_one host_test_account
run_one host_test_sr_nas
run_one host_test_download
run_one host_test_config_lock
run_one test_category_api_parse
run_one test_login_request
run_one test_local_favorites
run_one test_qml_viewmodels
run_one test_reader_vm
run_one test_batch_sr
run_one test_sr_vulkan

echo
echo "host tests: PASS $PASS_COUNT / FAIL $FAIL_COUNT / SKIP $ENV_COUNT"
if [ "$FAIL_COUNT" -ne 0 ]; then
  echo "[fail] host tests: 有失败项（见上）"
  exit 1
fi
if [ "$ENV_COUNT" -ne 0 ]; then
  echo "[env] host tests: 有 $ENV_COUNT 个目标因环境不足 SKIP（ENV，未验证）"
  exit 3
fi
echo "[ok] host tests: ALL PASS"
exit 0
