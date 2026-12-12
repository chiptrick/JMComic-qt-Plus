#!/usr/bin/env python3
"""Run the in-app ComicGrid layout gate on an Android device / WSA.

The test compares the grid's computed column count with the real GridView
delegates (first-row count, capacity, right-edge gap) at several widths.
It runs the same business code as --regress, but only the [GRID] cases.

Exit codes:
  0  all [GRID] checks passed
  1  a [GRID] check failed, summary reported FAIL, or timeout
  2  environment / precondition error (adb, device, APK, component)
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path
from typing import Optional, Sequence, Tuple

PACKAGE = "org.jmcomic.ui"
EXTRA_KEY = "jm.args"
EXTRA_VALUE = "--gridcheck"
SUMMARY_RE = re.compile(r"PASS (\d+) / FAIL (\d+) / SKIP (\d+)")
GRID_RE = re.compile(r"\[GRID\]")

REPO_ROOT = Path(__file__).resolve().parents[2]
ARTIFACT_ROOT = REPO_ROOT / "tests" / "android" / "_artifacts"


class PreconditionError(RuntimeError):
    pass


def find_adb() -> Path:
    candidates = []
    for env in ("ANDROID_HOME", "ANDROID_SDK_ROOT"):
        root = os.environ.get(env)
        if root:
            candidates.append(Path(root) / "platform-tools" / "adb.exe")
            candidates.append(Path(root) / "platform-tools" / "adb")
    local = os.environ.get("LOCALAPPDATA")
    if local:
        candidates.append(Path(local) / "Android" / "Sdk" / "platform-tools" / "adb.exe")
    for c in candidates:
        if c.is_file():
            return c
    raise PreconditionError("adb not found; set ANDROID_HOME or pass adb on PATH")


def run(cmd: Sequence[str], timeout: float, desc: str) -> subprocess.CompletedProcess:
    try:
        proc = subprocess.run(
            [str(x) for x in cmd],
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=timeout,
            check=False,
        )
    except subprocess.TimeoutExpired as exc:
        raise PreconditionError(f"{desc}: timeout after {timeout}s") from exc
    text = (proc.stdout or b"").decode("utf-8", errors="replace")
    if proc.returncode != 0:
        raise PreconditionError(f"{desc}: exit {proc.returncode}\n{text[-2000:]}")
    return proc


def pick_serial(adb: Path, serial: Optional[str]) -> str:
    if serial:
        return serial
    proc = run([adb, "devices"], 20, "adb devices")
    for line in (proc.stdout or b"").decode("utf-8", "replace").splitlines():
        parts = line.split()
        if len(parts) >= 2 and parts[1] == "device":
            return parts[0]
    raise PreconditionError("no online adb device found")


def resolve_component(adb: Path, serial: str) -> str:
    proc = run(
        [adb, "-s", serial, "shell", "cmd", "package", "resolve-activity",
         "--brief", PACKAGE],
        20,
        "resolve launch activity",
    )
    text = (proc.stdout or b"").decode("utf-8", "replace")
    for line in text.splitlines():
        line = line.strip()
        if line.startswith(PACKAGE + "/"):
            return line
    raise PreconditionError(f"cannot resolve {PACKAGE} launch activity:\n{text}")


def install_apk(adb: Path, serial: str, apk: Path) -> None:
    if not apk.is_file():
        raise PreconditionError(f"APK not found: {apk}")
    print(f"[install] {apk}")
    run([adb, "-s", serial, "install", "-r", apk], 600, "adb install")


def start_gridcheck(adb: Path, serial: str, component: str) -> None:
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
        raise PreconditionError("am start reported an error")


def fetch_logcat(adb: Path, serial: str) -> str:
    proc = run([adb, "-s", serial, "logcat", "-d", "-v", "brief"], 30, "logcat -d")
    return (proc.stdout or b"").decode("utf-8", "replace")


def wait_summary(adb: Path, serial: str, timeout: int) -> Tuple[re.Match, str]:
    deadline = time.monotonic() + timeout
    text = ""
    while time.monotonic() < deadline:
        time.sleep(1.0)
        text = fetch_logcat(adb, serial)
        matches = list(SUMMARY_RE.finditer(text))
        if matches:
            return matches[-1], text
    raise RuntimeError(f"timed out after {timeout}s waiting for PASS/FAIL summary")


def main() -> int:
    ap = argparse.ArgumentParser(description="ComicGrid computed-vs-rendered layout gate")
    ap.add_argument("--serial", default="", help="adb serial; default first online device")
    ap.add_argument("--apk", default="", help="optional APK to install with -r before running")
    ap.add_argument("--adb", default="", help="optional adb path")
    ap.add_argument("--timeout", type=int, default=120, help="seconds to wait for summary")
    args = ap.parse_args()

    try:
        adb = Path(args.adb) if args.adb else find_adb()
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
    except RuntimeError as exc:
        print(f"[fail] {exc}", file=sys.stderr)
        return 1

    stamp = datetime.now().strftime("%Y%m%d-%H%M%S")
    out_dir = ARTIFACT_ROOT / f"{stamp}-grid"
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "logcat.txt").write_text(log, encoding="utf-8")

    grid_lines = [ln.strip() for ln in log.splitlines() if GRID_RE.search(ln)]
    grid_fail = [ln for ln in grid_lines if re.search(r"\bFAIL\b", ln)]
    grid_ok = [ln for ln in grid_lines if re.search(r"\bok\b", ln)]
    for line in grid_lines:
        print(line)

    pass_n, fail_n, skip_n = (int(x) for x in match.groups())
    print(f"[summary] PASS {pass_n} / FAIL {fail_n} / SKIP {skip_n}")
    print(f"[log] {out_dir / 'logcat.txt'}")

    if not grid_lines:
        print("[fail] no [GRID] checks found in logcat", file=sys.stderr)
        return 1
    if grid_fail or fail_n != 0:
        print(f"[fail] grid failures={len(grid_fail)} summary_fail={fail_n}", file=sys.stderr)
        return 1
    if len(grid_ok) < 28:
        print(f"[fail] expected >=28 grid PASS lines, got {len(grid_ok)}", file=sys.stderr)
        return 1
    print(f"[ok] {len(grid_ok)} grid checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())