#!/usr/bin/env python3
"""Run the in-app ComicGrid layout gate on an Android device / WSA.

The test compares the grid's computed column count with the real GridView
delegates (first-row count, capacity, right-edge gap) at several widths.
It runs the same business code as --regress, but only the [GRID] cases.

Exit codes (P2-31/P2-30 归类修正):
  0  all [GRID] checks passed
  1  a [GRID] check failed, summary reported FAIL, assertion count mismatch,
     or a runtime command / summary wait failed or timed out
  2  environment / precondition error (adb missing, no device, APK missing,
     install / component resolution / am start precondition failed)

期望断言数由套件常量导出（与 Regression.qml addGridProbeSteps 的 WIDTHS 和
gridWidthStep 的每宽度 7 条断言对应，7×7=49），避免再次出现"阈值 28 实际 35
允许静默丢 7 条"。
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path
from typing import List, Optional, Sequence, Tuple

PACKAGE = "org.jmcomic.ui"
EXTRA_KEY = "jm.args"
EXTRA_VALUE = "--gridcheck"
SUMMARY_RE = re.compile(r"PASS (\d+) / FAIL (\d+) / SKIP (\d+)")
GRID_RE = re.compile(r"\[GRID\]")

# 与 cpp/shell/qmlui/qml/Regression.qml 对齐：
#   addGridProbeSteps(): var widths = [360, 400, 412, 600, 720, 1024, 1280]
#   gridWidthStep(): 探针可读取 / 首行=capacity=columns / cellWidth 合法 / 首行等宽 /
#                    无重叠 / 每行铺满余量合理 / 无横向溢出（共 7 条断言，E-05 布局不变量）
GRID_WIDTHS: Tuple[int, ...] = (360, 400, 412, 600, 720, 1024, 1280)
GRID_CHECKS_PER_WIDTH = 7
EXPECTED_GRID_CHECKS = len(GRID_WIDTHS) * GRID_CHECKS_PER_WIDTH  # 49

REPO_ROOT = Path(__file__).resolve().parents[2]
ARTIFACT_ROOT = REPO_ROOT / "tests" / "android" / "_artifacts"

POLL_SECONDS = 1.0


class PreconditionError(RuntimeError):
    """环境/前置条件不满足：exit 2。"""


class TestFailure(RuntimeError):
    """运行期命令失败、等待超时或断言失败：exit 1。"""


def find_adb() -> Path:
    found = shutil.which("adb")
    if found:
        return Path(found)
    candidates: List[Path] = []
    for env in ("ANDROID_HOME", "ANDROID_SDK_ROOT"):
        root = os.environ.get(env)
        if root:
            candidates.append(Path(root) / "platform-tools" / "adb.exe")
            candidates.append(Path(root) / "platform-tools" / "adb")
    local = os.environ.get("LOCALAPPDATA")
    if local:
        candidates.append(Path(local) / "Android" / "Sdk" / "platform-tools" / "adb.exe")
    for candidate in candidates:
        if candidate.is_file():
            return candidate
    raise PreconditionError("adb not found; set ANDROID_HOME or pass --adb / adb on PATH")


def run(
    cmd: Sequence[str],
    timeout: float,
    desc: str,
    *,
    precondition: bool = False,
) -> subprocess.CompletedProcess:
    """执行命令；按调用阶段区分环境错误（exit 2）与运行/断言失败（exit 1）。"""
    try:
        proc = subprocess.run(
            [str(x) for x in cmd],
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=timeout,
            check=False,
        )
    except subprocess.TimeoutExpired as exc:
        message = f"{desc}: timeout after {timeout}s"
        if precondition:
            raise PreconditionError(message) from exc
        raise TestFailure(message) from exc
    except OSError as exc:
        message = f"{desc}: {exc}"
        if precondition:
            raise PreconditionError(message) from exc
        raise TestFailure(message) from exc
    text = (proc.stdout or b"").decode("utf-8", errors="replace")
    if proc.returncode != 0:
        message = f"{desc}: exit {proc.returncode}\n{text[-2000:]}"
        if precondition:
            raise PreconditionError(message)
        raise TestFailure(message)
    return proc


def pick_serial(adb: Path, serial: Optional[str]) -> str:
    if serial:
        return serial
    proc = run([adb, "devices"], 20, "adb devices", precondition=True)
    online = []
    for line in (proc.stdout or b"").decode("utf-8", "replace").splitlines():
        parts = line.split()
        if len(parts) >= 2 and parts[1] == "device":
            online.append(parts[0])
    if not online:
        raise PreconditionError("no online adb device found")
    if len(online) > 1:
        raise PreconditionError(
            "multiple online adb devices; use --serial: " + ", ".join(online)
        )
    return online[0]


def resolve_component(adb: Path, serial: str) -> str:
    attempts = [
        [adb, "-s", serial, "shell", "cmd", "package", "resolve-activity",
         "--brief", PACKAGE],
        [adb, "-s", serial, "shell", "cmd", "package", "resolve-activity",
         "--brief", "-a", "android.intent.action.MAIN",
         "-c", "android.intent.category.LAUNCHER", PACKAGE],
    ]
    last_text = ""
    for attempt in attempts:
        proc = run(attempt, 20, "resolve launch activity", precondition=True)
        text = (proc.stdout or b"").decode("utf-8", "replace")
        last_text = text
        for line in reversed(text.splitlines()):
            line = line.strip()
            if line.startswith(PACKAGE + "/") and re.fullmatch(
                re.escape(PACKAGE) + r"/[A-Za-z0-9_.$]+", line
            ):
                return line
    raise PreconditionError(
        f"cannot resolve {PACKAGE} launch activity:\n{last_text[-1000:]}"
    )


def install_apk(adb: Path, serial: str, apk: Path) -> None:
    if not apk.is_file():
        raise PreconditionError(f"APK not found: {apk}")
    print(f"[install] {apk}")
    run([adb, "-s", serial, "install", "-r", apk], 600, "adb install", precondition=True)


def start_gridcheck(adb: Path, serial: str, component: str) -> None:
    # 设备与环境前置已在上面校验；从这里开始属于运行阶段，失败归类为 exit 1。
    run([adb, "-s", serial, "shell", "am", "force-stop", PACKAGE], 30, "force-stop")
    run([adb, "-s", serial, "logcat", "-c"], 30, "logcat -c")
    proc = run(
        [adb, "-s", serial, "shell", "am", "start", "-W", "-n", component,
         "--es", EXTRA_KEY, EXTRA_VALUE],
        60,
        "am start --gridcheck",
    )
    text = (proc.stdout or b"").decode("utf-8", "replace")
    print(text.strip())
    if re.search(r"(?m)^\s*Error:", text):
        raise TestFailure("am start reported an error")


def fetch_logcat(adb: Path, serial: str) -> str:
    proc = run([adb, "-s", serial, "logcat", "-d", "-v", "brief"], 30, "logcat -d")
    return (proc.stdout or b"").decode("utf-8", "replace")


def wait_summary(adb: Path, serial: str, timeout: int) -> Tuple[re.Match, str]:
    """轮询 logcat 等待汇总行；等待超时按测试失败（exit 1）处理。"""
    deadline = time.monotonic() + timeout
    text = ""
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TestFailure(f"timed out after {timeout}s waiting for PASS/FAIL summary")
        time.sleep(min(POLL_SECONDS, remaining))
        text = fetch_logcat(adb, serial)
        matches = list(SUMMARY_RE.finditer(text))
        if matches:
            return matches[-1], text


def grid_ok_lines(log: str) -> List[str]:
    return [
        line.strip()
        for line in log.splitlines()
        if GRID_RE.search(line)
        and re.search(r"\bok\b", line)
        and not re.search(r"\bFAIL\b", line)
    ]


def grid_fail_lines(log: str) -> List[str]:
    return [
        line.strip()
        for line in log.splitlines()
        if GRID_RE.search(line) and re.search(r"\bFAIL\b", line)
    ]


def missing_grid_widths(ok_lines: Sequence[str], widths: Sequence[int]) -> List[Tuple[int, int]]:
    """返回 (宽度, 实际 ok 行数) 列表：每个宽度必须至少有 GRID_CHECKS_PER_WIDTH 条。"""
    missing: List[Tuple[int, int]] = []
    for width in widths:
        token = f"{width}dp"
        count = sum(1 for line in ok_lines if token in line)
        if count < GRID_CHECKS_PER_WIDTH:
            missing.append((width, count))
    return missing


def main() -> int:
    ap = argparse.ArgumentParser(description="ComicGrid computed-vs-rendered layout gate")
    ap.add_argument("--serial", default="", help="adb serial; default first online device")
    ap.add_argument("--apk", default="", help="optional APK to install with -r before running")
    ap.add_argument("--adb", default="", help="optional adb path")
    ap.add_argument("--timeout", type=int, default=120, help="seconds to wait for summary")
    args = ap.parse_args()
    if args.timeout <= 0:
        print("[precondition] --timeout must be > 0", file=sys.stderr)
        return 2

    try:
        if args.adb:
            candidate = Path(args.adb)
            if candidate.is_file():
                adb = candidate
            else:
                resolved = shutil.which(args.adb)
                adb = Path(resolved) if resolved else candidate
        else:
            adb = find_adb()
        serial = pick_serial(adb, args.serial or None)
        print(f"[device] {serial}")
        if args.apk:
            install_apk(adb, serial, Path(args.apk))
        component = resolve_component(adb, serial)
        print(f"[component] {component}")
        start_gridcheck(adb, serial, component)
        match, log = wait_summary(adb, serial, args.timeout)
    except PreconditionError as exc:
        print(f"[precondition] {exc}", file=sys.stderr)
        return 2
    except TestFailure as exc:
        print(f"[fail] {exc}", file=sys.stderr)
        return 1
    except Exception as exc:  # 未归类异常按测试失败处理，避免伪装成环境错误
        print(f"[fail] unexpected error: {exc}", file=sys.stderr)
        return 1

    stamp = datetime.now().strftime("%Y%m%d-%H%M%S")
    out_dir = ARTIFACT_ROOT / f"{stamp}-grid"
    out_dir.mkdir(parents=True, exist_ok=True)
    log_path = out_dir / "logcat.txt"
    log_path.write_text(log, encoding="utf-8")

    grid_lines = [ln.strip() for ln in log.splitlines() if GRID_RE.search(ln)]
    grid_fail = grid_fail_lines(log)
    grid_ok = grid_ok_lines(log)
    for line in grid_lines:
        print(line)

    pass_n, fail_n, skip_n = (int(x) for x in match.groups())
    print(f"[summary] PASS {pass_n} / FAIL {fail_n} / SKIP {skip_n}")
    print(f"[log] {log_path}")

    if not grid_lines:
        print("[fail] no [GRID] checks found in logcat", file=sys.stderr)
        return 1
    if grid_fail or fail_n != 0:
        print(f"[fail] grid failures={len(grid_fail)} summary_fail={fail_n}", file=sys.stderr)
        return 1
    if len(grid_ok) < EXPECTED_GRID_CHECKS:
        print(
            f"[fail] expected >={EXPECTED_GRID_CHECKS} grid PASS lines "
            f"({len(GRID_WIDTHS)} widths x {GRID_CHECKS_PER_WIDTH} checks), "
            f"got {len(grid_ok)}",
            file=sys.stderr,
        )
        return 1
    missing = missing_grid_widths(grid_ok, GRID_WIDTHS)
    if missing:
        detail = ", ".join(f"{w}dp={count}" for w, count in missing)
        print(
            f"[fail] per-width grid PASS lines below {GRID_CHECKS_PER_WIDTH}: {detail}",
            file=sys.stderr,
        )
        return 1
    print(
        f"[ok] {len(grid_ok)} grid checks passed (expected >= {EXPECTED_GRID_CHECKS})"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
