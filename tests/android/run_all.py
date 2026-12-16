#!/usr/bin/env python3
"""Android 移动端测试套件入口：静态 APK 门禁 + 设备回归 + 生命周期。

用法：
  python tests/android/run_all.py --serial emulator-5554
  python tests/android/run_all.py --apk cpp/dist/xxx.apk --skip-device
  python tests/android/run_all.py --skip-device --require-device   # 无设备时失败 exit 2

选包：默认与 test_apk_static.py 共用 find_default_apk()——cpp/dist 下最新
（mtime）匹配 --abi 且文件名不含 -wsa 的 APK；三个设备脚本（regress、
grid-layout、lifecycle）都拿到同一个 --apk。

超时策略：run_script 捕获 subprocess.TimeoutExpired，归为失败并返回
TIMEOUT_RC=124（不崩溃，打印已捕获输出的尾部）；汇总中标记 TIMEOUT。
静态门禁或 device-regress 失败/超时立即停止后续步骤；device-grid-layout
失败/超时仍继续跑 device-lifecycle，最后统一汇总判失败。

--require-device：要求 adb 可用且存在在线设备（带 --serial 时必须是该设备），
不满足直接 exit 2（检查发生在静态门禁之前）。可与 --skip-device 同用：
--skip-device 只跳过设备测试套件，不跳过 --require-device 的设备检查。

退出码：
  0  所有计划执行的脚本都通过
  1  任一脚本断言失败或超时（TIMEOUT，rc=124）
  2  环境不完整（找不到 adb/APK；无在线设备且未显式 --skip-device；
     --require-device 时无在线设备）
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
DIST = REPO / "cpp" / "dist"

# 复用静态门禁的选包与 ABI 定义，保证两个入口默认选到同一个 APK。
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))
from test_apk_static import DEFAULT_ABI, SUPPORTED_ABIS, find_default_apk  # noqa: E402

TIMEOUT_RC = 124  # 子脚本超时约定退出码（与 GNU timeout 一致）


def latest_x86_64_apk() -> Path | None:
    """兼容旧调用名：默认 ABI 的最新非 -wsa APK（实现统一在 test_apk_static）。"""
    return find_default_apk(DEFAULT_ABI)


def find_adb() -> Path | None:
    found = shutil.which("adb")
    if found:
        return Path(found)
    local = os.environ.get("LOCALAPPDATA")
    if local:
        name = "adb.exe" if os.name == "nt" else "adb"
        candidate = Path(local) / "Android" / "Sdk" / "platform-tools" / name
        if candidate.is_file():
            return candidate
    return None


def adb_available() -> bool:
    return find_adb() is not None


def list_online_devices(adb: Path, timeout: int = 20) -> list[str]:
    try:
        proc = subprocess.run(
            [str(adb), "devices"],
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
        )
    except (OSError, subprocess.TimeoutExpired):
        return []
    serials: list[str] = []
    for line in (proc.stdout or "").splitlines():
        parts = line.strip().split()
        if len(parts) >= 2 and parts[1] == "device":
            serials.append(parts[0])
    return serials


def check_device_ready(serial: str | None) -> str | None:
    """返回环境错误描述；存在可用在线设备时返回 None。"""
    adb = find_adb()
    if adb is None:
        return "找不到 adb；请安装 Android platform-tools 或加入 PATH"
    online = list_online_devices(adb)
    if serial:
        if serial not in online:
            return "--serial %s 指定的设备不在线（adb devices device 状态：%s）" % (
                serial, ", ".join(online) or "无")
        return None
    if not online:
        return "adb 可用但没有在线设备（adb devices 无 device 状态）"
    return None


def _tail(text: str, lines: int = 12) -> str:
    return "\n".join(text.splitlines()[-lines:])


def _failure_lines(output: str, tail_text: str) -> list[str]:
    """失败时补充打印被尾部截断的关键失败行（[FAIL] / FAIL | / ENV FAIL）。"""
    tail_set = set(tail_text.splitlines())
    kept: list[str] = []
    for line in output.splitlines():
        if line in tail_set:
            continue
        if ("[FAIL]" in line or "FAIL |" in line or "ENV FAIL" in line
                or line.startswith("SUMMARY: FAIL")):
            kept.append(line)
    return kept


def run_script(name: str, args: list[str], timeout: int) -> tuple[int, float, str]:
    print(f"\n===== {name} =====", flush=True)
    started = time.monotonic()
    try:
        proc = subprocess.run(
            [sys.executable, str(HERE / name), *args],
            cwd=str(REPO),
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
        )
    except subprocess.TimeoutExpired as exc:
        elapsed = time.monotonic() - started
        raw = exc.stdout or ""
        if isinstance(raw, bytes):
            raw = raw.decode("utf-8", errors="replace")
        if raw:
            print(_tail(raw), flush=True)
        print(f"[{name}] TIMEOUT after {timeout}s (exit={TIMEOUT_RC})", flush=True)
        return TIMEOUT_RC, elapsed, raw
    elapsed = time.monotonic() - started
    output = proc.stdout or ""
    tail_text = _tail(output)
    if proc.returncode != 0:
        extra = _failure_lines(output, tail_text)
        if extra:
            print("\n".join(extra), flush=True)
    print(tail_text, flush=True)
    print(f"[{name}] exit={proc.returncode} elapsed={elapsed:.1f}s", flush=True)
    return proc.returncode, elapsed, output


def print_summary(results: list[tuple[str, str, int, float]]) -> bool:
    """打印汇总；返回是否存在已运行且失败/超时的项。"""
    print("\n===== 汇总 =====")
    failed = False
    for name, status, rc, elapsed in results:
        if status.startswith("未运行"):
            print(f"{name:20s} {status}")
            continue
        if rc == 0:
            label = "PASS"
        elif rc == TIMEOUT_RC:
            label = "TIMEOUT"
        else:
            label = "FAIL"
        print(f"{name:20s} {label}  exit={rc}  {elapsed:.1f}s")
        failed = failed or rc != 0
    return failed


def _not_run(names: tuple[str, ...], reason: str) -> list[tuple[str, str, int, float]]:
    return [(name, f"未运行（{reason}）", 0, 0.0) for name in names]


def main() -> int:
    ap = argparse.ArgumentParser(description="JMComic Android 测试套件")
    ap.add_argument(
        "--apk",
        help="APK 路径；默认 cpp/dist 最新（mtime）匹配 --abi 且不含 -wsa 的 APK")
    ap.add_argument(
        "--abi", default=DEFAULT_ABI, choices=SUPPORTED_ABIS,
        help="默认选包与静态门禁的目标 ABI（默认 %s）" % DEFAULT_ABI)
    ap.add_argument("--serial", help="adb 序列号；只有一台设备时可省略")
    ap.add_argument("--skip-device", action="store_true", help="只跑静态 APK 门禁")
    ap.add_argument(
        "--require-device", action="store_true",
        help="要求 adb 可用且存在在线设备，否则 exit 2；可与 --skip-device 同用"
             "（只跳过设备测试套件，仍校验设备在线）")
    ap.add_argument("--cycles", type=int, default=5, help="生命周期 HOME/启动循环次数（默认 5）")
    ap.add_argument("--device-timeout", type=int, default=180, help="单个设备脚本超时秒数")
    args = ap.parse_args()

    apk = Path(args.apk).resolve() if args.apk else find_default_apk(args.abi)
    if not apk or not apk.is_file():
        print(f"[ENV FAIL] APK 不存在：{apk}", file=sys.stderr)
        return 2

    if args.require_device:
        problem = check_device_ready(args.serial)
        if problem:
            print(f"[ENV FAIL] --require-device: {problem}", file=sys.stderr)
            return 2

    results: list[tuple[str, str, int, float]] = []
    static_args = ["--apk", str(apk), "--abi", args.abi]
    rc, elapsed, _ = run_script("test_apk_static.py", static_args, 600)
    results.append(("static-apk", "已运行", rc, elapsed))
    if rc != 0:
        print("\n静态门禁失败/超时，停止后续设备测试。", file=sys.stderr)
        results.extend(_not_run(
            ("device-regress", "device-grid-layout", "device-lifecycle"),
            "static-apk 失败"))
        print_summary(results)
        return 1

    if args.skip_device:
        results.extend(_not_run(
            ("device-regress", "device-grid-layout", "device-lifecycle"),
            "--skip-device"))
        print_summary(results)
        return 0

    problem = check_device_ready(args.serial)
    if problem:
        print(f"[ENV FAIL] {problem}", file=sys.stderr)
        results.extend(_not_run(
            ("device-regress", "device-grid-layout", "device-lifecycle"),
            "无可用设备"))
        print_summary(results)
        return 2

    common = ["--apk", str(apk), "--timeout", str(args.device_timeout)]
    if args.serial:
        common += ["--serial", args.serial]
    rc1, t1, _ = run_script("test_device_regress.py", common, args.device_timeout + 180)
    results.append(("device-regress", "已运行", rc1, t1))
    if rc1 != 0:
        reason = "超时" if rc1 == TIMEOUT_RC else "失败"
        print(f"\ndevice-regress {reason}，停止后续 grid/lifecycle。", file=sys.stderr)
        results.extend(_not_run(
            ("device-grid-layout", "device-lifecycle"),
            f"device-regress {reason}"))
        print_summary(results)
        return 1

    grid = ["--apk", str(apk), "--timeout", str(args.device_timeout)]
    if args.serial:
        grid += ["--serial", args.serial]
    rc_g, t_g, _ = run_script("test_device_grid_layout.py", grid,
                              args.device_timeout + 180)
    results.append(("device-grid-layout", "已运行", rc_g, t_g))

    life = ["--apk", str(apk), "--cycles", str(args.cycles),
            "--timeout", str(args.device_timeout)]
    if args.serial:
        life += ["--serial", args.serial]
    rc2, t2, _ = run_script("test_device_lifecycle.py", life,
                            args.device_timeout + 180)
    results.append(("device-lifecycle", "已运行", rc2, t2))

    failed = print_summary(results)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
