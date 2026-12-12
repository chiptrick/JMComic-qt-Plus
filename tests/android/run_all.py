#!/usr/bin/env python3
"""Android 移动端测试套件入口：静态 APK 门禁 + 设备回归 + 生命周期。

用法：
  python tests/android/run_all.py --serial emulator-5554
  python tests/android/run_all.py --apk cpp/dist/xxx.apk --skip-device
  python tests/android/run_all.py --skip-device --require-device   # 无设备时失败

退出码：
  0  所有计划执行的脚本都通过
  1  任一脚本断言失败
  2  环境不完整（无设备且未显式 --skip-device；或缺 adb/APK）
"""
from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
DIST = REPO / "cpp" / "dist"


def latest_x86_64_apk() -> Path | None:
    if not DIST.is_dir():
        return None
    apks = [p for p in DIST.glob("*.apk")
            if p.is_file() and "x86_64" in p.name.lower()
            and "-wsa" not in p.name.lower()]
    return max(apks, key=lambda p: (p.stat().st_mtime_ns, p.name.lower())) if apks else None


def adb_available() -> bool:
    if shutil.which("adb"):
        return True
    import os
    local = os.environ.get("LOCALAPPDATA")
    return bool(local and (Path(local) / "Android" / "Sdk" / "platform-tools" / "adb.exe").is_file())


def run_script(name: str, args: list[str], timeout: int) -> tuple[int, float, str]:
    print(f"\n===== {name} =====", flush=True)
    started = time.monotonic()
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
    elapsed = time.monotonic() - started
    output = proc.stdout or ""
    tail = "\n".join(output.splitlines()[-12:])
    print(tail, flush=True)
    print(f"[{name}] exit={proc.returncode} elapsed={elapsed:.1f}s", flush=True)
    return proc.returncode, elapsed, output


def main() -> int:
    ap = argparse.ArgumentParser(description="JMComic Android 测试套件")
    ap.add_argument("--apk", help="APK 路径；默认 cpp/dist 最新 *x86_64*.apk")
    ap.add_argument("--serial", help="adb 序列号；只有一台设备时可省略")
    ap.add_argument("--skip-device", action="store_true", help="只跑静态 APK 门禁")
    ap.add_argument("--cycles", type=int, default=5, help="生命周期 HOME/启动循环次数（默认 5）")
    ap.add_argument("--device-timeout", type=int, default=180, help="单个设备脚本超时秒数")
    args = ap.parse_args()

    apk = Path(args.apk).resolve() if args.apk else latest_x86_64_apk()
    if not apk or not apk.is_file():
        print(f"[ENV FAIL] APK 不存在：{apk}", file=sys.stderr)
        return 2

    results: list[tuple[str, str, int, float]] = []
    static_args = ["--apk", str(apk)]
    rc, elapsed, _ = run_script("test_apk_static.py", static_args, 600)
    results.append(("static-apk", "已运行", rc, elapsed))
    if rc != 0:
        print("\n静态门禁失败，停止后续设备测试。", file=sys.stderr)
        return 1

    if args.skip_device:
        results.append(("device-regress", "未运行（--skip-device）", 2, 0.0))
        results.append(("device-grid-layout", "未运行（--skip-device）", 2, 0.0))
        results.append(("device-lifecycle", "未运行（--skip-device）", 2, 0.0))
    else:
        if not adb_available():
            print("[ENV FAIL] 找不到 adb；设备测试无法执行。", file=sys.stderr)
            return 2
        common = ["--apk", str(apk), "--timeout", str(args.device_timeout)]
        if args.serial:
            common += ["--serial", args.serial]
        rc1, t1, _ = run_script("test_device_regress.py", common, args.device_timeout + 180)
        results.append(("device-regress", "已运行", rc1, t1))
        grid = ["--timeout", str(args.device_timeout)]
        if args.serial:
            grid += ["--serial", args.serial]
        rc_g, t_g, _ = run_script("test_device_grid_layout.py", grid, args.device_timeout)
        results.append(("device-grid-layout", "已运行", rc_g, t_g))
        life = ["--cycles", str(args.cycles), "--timeout", str(args.device_timeout)]
        if args.serial:
            life += ["--serial", args.serial]
        rc2, t2, _ = run_script("test_device_lifecycle.py", life, args.device_timeout + 180)
        results.append(("device-lifecycle", "已运行", rc2, t2))

    print("\n===== 汇总 =====")
    failed = False
    for name, status, rc, elapsed in results:
        if status.startswith("未运行"):
            print(f"{name:20s} {status}")
        else:
            print(f"{name:20s} {'PASS' if rc == 0 else 'FAIL'}  exit={rc}  {elapsed:.1f}s")
            failed = failed or rc != 0
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())