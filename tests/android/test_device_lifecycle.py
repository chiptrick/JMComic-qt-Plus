#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Android device/emulator lifecycle and stability gate.

Only adb-observed state is used; this test never guesses UI coordinates.
The launchable activity is resolved at runtime. Exit codes: 0 pass, 1 test
failure/timeout, 2 environment/preflight problem.
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path
from typing import Dict, List, Optional, Sequence, Tuple

PACKAGE = "org.jmcomic.ui"
HOME_KEYCODE = 3
DEFAULT_CYCLES = 10
DEFAULT_TIMEOUT = 180.0
PSS_LIMIT_MB = 2048.0
PSS_LIMIT_KB = int(PSS_LIMIT_MB * 1024)
FD_LIMIT = 4096
POLL_SECONDS = 0.25
RESUME_WAIT_SECONDS = 12.0
START_WAIT_TIMEOUT = 45.0


class EnvironmentProblem(Exception):
    """Preflight/environment condition that should produce exit code 2."""


class TestAbort(Exception):
    """A critical assertion or command failure that stops the active test flow."""


class BudgetExpired(TestAbort):
    """The overall run budget has been exhausted."""


def one_line(value: object, limit: int = 500) -> str:
    text = str(value).replace("\r", " ").replace("\n", " ").strip()
    if len(text) > limit:
        text = text[: limit - 3] + "..."
    return text


def format_command(cmd: Sequence[str]) -> str:
    if os.name == "nt":
        return subprocess.list2cmdline(list(cmd))
    return " ".join(cmd)


def first_match_line(text: str, pattern: re.Pattern[str]) -> str:
    match = pattern.search(text)
    if not match:
        return "none"
    start = text.rfind("\n", 0, match.start()) + 1
    end = text.find("\n", match.end())
    if end < 0:
        end = min(len(text), match.end() + 240)
    return one_line(text[start:end], 320)


class Reporter:
    def __init__(self) -> None:
        self.failures: List[Tuple[str, str]] = []
        self.passes = 0
        self.skips = 0

    def check(
        self,
        label: str,
        condition: bool,
        actual: object,
        *,
        critical: bool = False,
    ) -> bool:
        ok = bool(condition)
        status = "PASS" if ok else "FAIL"
        print(f"{status} | {label} | {one_line(actual)}", flush=True)
        if ok:
            self.passes += 1
        else:
            self.failures.append((label, one_line(actual)))
            if critical:
                raise TestAbort(f"{label}: {one_line(actual)}")
        return ok

    def skip(self, label: str, reason: object) -> None:
        self.skips += 1
        print(f"SKIP | {label} | {one_line(reason, 1000)}", flush=True)

    @staticmethod
    def info(label: str, message: object) -> None:
        print(f"INFO | {label} | {one_line(message, 1000)}", flush=True)


class Budget:
    """A single wall-clock budget, with time reserved for mandatory cleanup."""

    def __init__(self, total_seconds: float) -> None:
        self.started = time.monotonic()
        self.hard_deadline = self.started + total_seconds
        reserve = min(30.0, max(5.0, total_seconds * 0.20))
        self.work_deadline = self.hard_deadline - reserve
        self.reserve_seconds = reserve

    def timeout(self, preferred: float, *, cleanup: bool = False) -> float:
        deadline = self.hard_deadline if cleanup else self.work_deadline
        remaining = deadline - time.monotonic()
        if remaining <= 0.05:
            phase = "清理" if cleanup else "测试"
            raise BudgetExpired(f"{phase}超时预算已耗尽")
        return max(0.05, min(float(preferred), remaining))

    def sleep(self, seconds: float, *, cleanup: bool = False) -> None:
        deadline = self.hard_deadline if cleanup else self.work_deadline
        remaining = deadline - time.monotonic()
        if remaining <= 0.05:
            raise BudgetExpired("等待时总超时预算已耗尽")
        time.sleep(min(float(seconds), remaining))


class AdbRunner:
    def __init__(self, budget: Budget, serial: Optional[str]) -> None:
        self.budget = budget
        self.serial = serial

    def command(self, args: Sequence[str]) -> List[str]:
        cmd = ["adb"]
        if self.serial:
            cmd.extend(["-s", self.serial])
        cmd.extend(list(args))
        return cmd

    def run(
        self,
        args: Sequence[str],
        *,
        timeout: float = 15.0,
        cleanup: bool = False,
    ) -> Tuple[int, str]:
        cmd = self.command(args)
        timeout_value = self.budget.timeout(timeout, cleanup=cleanup)
        kwargs: Dict[str, object] = {}
        if os.name == "nt":
            kwargs["creationflags"] = getattr(subprocess, "CREATE_NO_WINDOW", 0)
        try:
            proc = subprocess.run(
                cmd,
                stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                encoding="utf-8",
                errors="replace",
                timeout=timeout_value,
                **kwargs,
            )
        except FileNotFoundError as exc:
            raise EnvironmentProblem(f"找不到 adb: {exc}") from exc
        except subprocess.TimeoutExpired as exc:
            partial = exc.stdout or ""
            if isinstance(partial, bytes):
                partial = partial.decode("utf-8", "replace")
            raise TestAbort(
                f"命令超时 {timeout_value:.1f}s: {format_command(cmd)} | {one_line(partial)}"
            ) from exc
        except OSError as exc:
            raise TestAbort(f"命令启动失败: {format_command(cmd)} | {exc}") from exc
        output = proc.stdout or ""
        return proc.returncode, output
def run_environment_command(
    runner: AdbRunner, args: Sequence[str], timeout: float = 15.0
) -> Tuple[int, str]:
    try:
        return runner.run(args, timeout=timeout)
    except TestAbort as exc:
        raise EnvironmentProblem(str(exc)) from exc


def parse_device_serials(output: str) -> List[str]:
    serials: List[str] = []
    for raw in output.splitlines():
        line = raw.strip()
        if not line or line.startswith("List of devices attached"):
            continue
        parts = line.split()
        if len(parts) >= 2 and parts[1] == "device":
            serials.append(parts[0])
    return serials


def preflight(
    args: argparse.Namespace, budget: Budget
) -> Tuple[AdbRunner, str, Optional[Path]]:
    adb_exe = shutil.which("adb")
    if not adb_exe:
        raise EnvironmentProblem("PATH 中找不到 adb")

    bootstrap = AdbRunner(budget, args.serial)
    rc, out = run_environment_command(bootstrap, ["version"], timeout=10.0)
    if rc != 0:
        raise EnvironmentProblem(f"adb version 失败: rc={rc}, {one_line(out)}")

    serial = args.serial
    if serial:
        runner = AdbRunner(budget, serial)
        rc, out = run_environment_command(runner, ["get-state"], timeout=10.0)
        if out.strip() != "device":
            raise EnvironmentProblem(
                f"设备 {serial!r} 状态不是 device: rc={rc}, {one_line(out)}"
            )
    else:
        rc, out = run_environment_command(bootstrap, ["devices"], timeout=10.0)
        if rc != 0:
            raise EnvironmentProblem(f"adb devices 失败: rc={rc}, {one_line(out)}")
        serials = parse_device_serials(out)
        if not serials:
            raise EnvironmentProblem(f"没有处于 device 状态的设备: {one_line(out)}")
        if len(serials) > 1:
            raise EnvironmentProblem(
                "检测到多个在线设备，请用 --serial 指定: " + ", ".join(serials)
            )
        serial = serials[0]
        runner = AdbRunner(budget, serial)

    rc, out = run_environment_command(
        runner, ["shell", "getprop", "sys.boot_completed"], timeout=10.0
    )
    boot_completed = out.strip()
    if rc != 0 or boot_completed != "1":
        raise EnvironmentProblem(
            f"sys.boot_completed 不是 1: rc={rc}, value={boot_completed!r}"
        )

    apk_path: Optional[Path] = None
    if args.apk:
        apk_path = Path(args.apk).expanduser().resolve()
        if not apk_path.is_file():
            raise EnvironmentProblem(f"--apk 文件不存在: {apk_path}")
        rc, out = run_environment_command(
            runner, ["install", "-r", "-t", str(apk_path)], timeout=120.0
        )
        if rc != 0 or "Success" not in out:
            raise EnvironmentProblem(
                f"APK 安装失败（adb install -r -t）: rc={rc}, {one_line(out, 1000)}"
            )
        print(f"PASS | 环境 | APK 安装成功 | {apk_path}", flush=True)

    print(
        f"INFO | 环境 | adb={adb_exe} serial={serial} "
        f"boot_completed={boot_completed}",
        flush=True,
    )
    return runner, serial, apk_path


def canonical_component(raw: str) -> Optional[str]:
    raw = raw.strip()
    if "/" not in raw:
        return None
    pkg, activity = raw.split("/", 1)
    pkg = pkg.strip()
    activity = activity.strip()
    if not pkg or not activity:
        return None
    if activity.startswith("."):
        activity = pkg + activity
    elif "." not in activity:
        activity = pkg + "." + activity
    return f"{pkg}/{activity}"


def parse_resolved_component(output: str) -> Optional[str]:
    for line in reversed(output.splitlines()):
        candidate = line.strip()
        match = re.search(r"\b([A-Za-z0-9_.]+)/([A-Za-z0-9_.$]+)\b", candidate)
        if not match:
            continue
        if match.group(1) != PACKAGE:
            continue
        component = canonical_component(f"{match.group(1)}/{match.group(2)}")
        if component:
            return component
    return None


def resolve_launcher(runner: AdbRunner, reporter: Reporter) -> str:
    attempts = [
        ["shell", "cmd", "package", "resolve-activity", "--brief", PACKAGE],
        [
            "shell",
            "cmd",
            "package",
            "resolve-activity",
            "--brief",
            "-a",
            "android.intent.action.MAIN",
            "-c",
            "android.intent.category.LAUNCHER",
            PACKAGE,
        ],
    ]
    last_actual = "no output"
    for attempt in attempts:
        rc, out = runner.run(attempt, timeout=12.0)
        component = parse_resolved_component(out)
        last_actual = f"rc={rc}, {one_line(out)}"
        if component:
            reporter.check(
                "入口解析: launchable activity 运行时解析成功",
                True,
                f"{component} via {format_command(runner.command(attempt))}",
            )
            return component
    reporter.check(
        "入口解析: launchable activity 运行时解析成功",
        False,
        last_actual,
        critical=True,
    )
    raise TestAbort("无法解析 launchable activity")


def force_stop(
    runner: AdbRunner,
    reporter: Reporter,
    label: str,
    *,
    critical: bool = True,
    cleanup: bool = False,
) -> bool:
    rc, out = runner.run(
        ["shell", "am", "force-stop", PACKAGE], timeout=10.0, cleanup=cleanup
    )
    return reporter.check(
        f"{label}: am force-stop 退出状态=0",
        rc == 0,
        f"rc={rc}, {out}",
        critical=critical,
    )


def get_pids(
    runner: AdbRunner, *, cleanup: bool = False
) -> Tuple[List[int], int, str]:
    rc, out = runner.run(
        ["shell", "pidof", PACKAGE], timeout=6.0, cleanup=cleanup
    )
    pids = [int(token) for token in re.findall(r"\b\d+\b", out)]
    return pids, rc, out


def wait_pid_gone(
    runner: AdbRunner, timeout: float = 8.0, *, cleanup: bool = False
) -> Tuple[bool, List[int], str]:
    deadline = time.monotonic() + timeout
    last_pids: List[int] = []
    last_out = ""
    while True:
        last_pids, rc, last_out = get_pids(runner, cleanup=cleanup)
        if not last_pids:
            return True, last_pids, f"rc={rc}, out={last_out}"
        if time.monotonic() >= deadline:
            return False, last_pids, f"rc={rc}, out={last_out}"
        runner.budget.sleep(
            min(POLL_SECONDS, max(0.0, deadline - time.monotonic())),
            cleanup=cleanup,
        )
def parse_status(output: str) -> str:
    match = re.search(r"(?m)^\s*Status:\s*(\S+)", output)
    return match.group(1) if match else ""


def parse_activity_field(output: str) -> str:
    match = re.search(r"(?m)^\s*Activity:\s*(\S+)", output)
    return match.group(1) if match else ""


def start_activity(
    runner: AdbRunner,
    reporter: Reporter,
    component: str,
    label: str,
    *,
    wait: bool,
    critical: bool = True,
) -> str:
    args = ["shell", "am", "start"]
    if wait:
        args.append("-W")
    args.extend(["-n", component])
    rc, out = runner.run(args, timeout=START_WAIT_TIMEOUT if wait else 15.0)
    ok = True
    if wait:
        ok &= reporter.check(
            f"{label}: am start -W 退出状态=0", rc == 0, f"rc={rc}, {out}"
        )
        status = parse_status(out)
        ok &= reporter.check(
            f"{label}: Activity 启动成功 (Status: ok)",
            status == "ok",
            f"Status={status!r}",
        )
        reported_activity = parse_activity_field(out)
        reported_component = canonical_component(reported_activity)
        ok &= reporter.check(
            f"{label}: 启动的是已解析 Activity",
            reported_component == component,
            f"resolved={component}, reported={reported_activity!r}",
        )
    else:
        error_match = re.search(r"(?im)^\s*(?:Error|Exception)\b.*$", out)
        ok &= reporter.check(
            f"{label}: am start 退出状态=0 且无 Error",
            rc == 0 and error_match is None,
            f"rc={rc}, {out}",
        )

    launch_state_match = re.search(r"(?m)^\s*LaunchState:\s*(\S+)", out)
    total_time_match = re.search(r"(?m)^\s*TotalTime:\s*(\d+)", out)
    reporter.info(
        f"{label} launch",
        "LaunchState={} TotalTime={}ms".format(
            launch_state_match.group(1) if launch_state_match else "n/a",
            total_time_match.group(1) if total_time_match else "n/a",
        ),
    )

    if critical and not ok:
        raise TestAbort(f"{label}: Activity 启动检查失败")
    return out


def resumed_evidence(activity_dump: str) -> str:
    lines = activity_dump.splitlines()

    # Newer Android versions expose the current resumed activity directly.
    current_pattern = re.compile(
        r"(?i)\b(?:mResumedActivity|topResumedActivity|ResumedActivity)\b"
    )
    for line in lines:
        if PACKAGE in line and current_pattern.search(line):
            return one_line(line, 500)

    # Other versions put state=RESUMED on the ActivityRecord block.
    state_pattern = re.compile(r"\bstate\s*=\s*RESUMED\b")
    index = 0
    while index < len(lines):
        if "ActivityRecord{" not in lines[index]:
            index += 1
            continue
        chunk = [lines[index]]
        next_index = index + 1
        while (
            next_index < len(lines)
            and "ActivityRecord{" not in lines[next_index]
        ):
            chunk.append(lines[next_index])
            next_index += 1
        joined = "\n".join(chunk)
        if PACKAGE in joined and state_pattern.search(joined):
            state_line = next(
                (item.strip() for item in chunk if state_pattern.search(item)),
                "",
            )
            return one_line(f"{chunk[0].strip()} {state_line}", 500)
        index = next_index

    # Last-resort handling for compact/version-specific output.
    for line in lines:
        if PACKAGE in line and re.search(r"(?i)state\s*=\s*resumed", line):
            return one_line(line, 500)
    return ""


def wait_alive_resumed(
    runner: AdbRunner, timeout: float = RESUME_WAIT_SECONDS
) -> Tuple[Optional[int], str, List[int]]:
    deadline = time.monotonic() + timeout
    last_pids: List[int] = []
    last_evidence = "未看到 RESUMED 证据"
    while True:
        pids, _, _ = get_pids(runner)
        last_pids = pids
        if pids:
            _, dump = runner.run(
                ["shell", "dumpsys", "activity", "activities"], timeout=12.0
            )
            evidence = resumed_evidence(dump)
            if evidence:
                return pids[0], evidence, pids
            last_evidence = "进程存活，但 dumpsys activity activities 无 RESUMED 证据"
        if time.monotonic() >= deadline:
            return (last_pids[0] if last_pids else None), last_evidence, last_pids
        runner.budget.sleep(
            min(POLL_SECONDS, max(0.0, deadline - time.monotonic()))
        )


def assert_alive_resumed(
    runner: AdbRunner,
    reporter: Reporter,
    label: str,
    *,
    timeout: float = RESUME_WAIT_SECONDS,
    critical: bool = True,
) -> Optional[int]:
    pid, evidence, pids = wait_alive_resumed(runner, timeout=timeout)
    bad_evidence = (
        not evidence or "无 RESUMED" in evidence or "未看到" in evidence
    )
    ok = True
    ok &= reporter.check(
        f"{label}: 进程存活 (pidof {PACKAGE})",
        bool(pids),
        f"pid={pid!r}, all={pids}",
    )
    ok &= reporter.check(
        f"{label}: 包名处于 RESUMED",
        not bad_evidence,
        evidence,
    )
    if critical and not ok:
        raise TestAbort(f"{label}: 进程/Activity 状态检查失败")
    return pid
def parse_pss_kb(meminfo: str) -> Optional[int]:
    patterns = [
        re.compile(r"(?im)^\s*TOTAL\s+PSS\s*:\s*([0-9]+)\b"),
        re.compile(r"(?im)^\s*TOTAL\s+([0-9]+)\s+[0-9]+"),
    ]
    for pattern in patterns:
        match = pattern.search(meminfo)
        if match:
            return int(match.group(1))
    return None


def parse_objects_count(meminfo: str) -> Optional[int]:
    in_objects = False
    found = False
    total = 0
    for line in meminfo.splitlines():
        stripped = line.strip()
        if re.fullmatch(r"Objects", stripped):
            in_objects = True
            continue
        if not in_objects:
            continue
        if stripped in {"SQL", "DATABASES", "Asset Allocations"}:
            break
        match = re.match(r"^\s*([A-Za-z][A-Za-z0-9 _/.-]*):\s*(\d+)\s*$", line)
        if match:
            found = True
            total += int(match.group(2))
    return total if found else None


def fd_count_from_ls(output: str) -> Optional[int]:
    count = sum(1 for line in output.splitlines() if line.strip().isdigit())
    return count if count > 0 else None


def get_fd_count(
    runner: AdbRunner, pid: int, objects_count: Optional[int]
) -> Tuple[Optional[int], str]:
    rc, out = runner.run(
        ["shell", "ls", "-1", f"/proc/{pid}/fd"], timeout=8.0
    )
    count = fd_count_from_ls(out) if rc == 0 else None
    if count is not None:
        return count, f"/proc/{pid}/fd"

    rc, out = runner.run(
        ["shell", "run-as", PACKAGE, "ls", "-1", f"/proc/{pid}/fd"], timeout=8.0
    )
    count = fd_count_from_ls(out) if rc == 0 else None
    if count is not None:
        return count, f"run-as /proc/{pid}/fd"

    if objects_count is not None:
        return objects_count, "dumpsys meminfo Objects(proxy)"
    return None, "unavailable"


def sample_resources(
    runner: AdbRunner,
    reporter: Reporter,
    label: str,
    pid: Optional[int],
) -> Dict[str, object]:
    sample: Dict[str, object] = {
        "label": label,
        "pss_kb": None,
        "fd": None,
        "fd_source": "unavailable",
        "objects": None,
    }
    if pid is None:
        reporter.info(f"{label} resources", "pid unavailable; resource sample failed")
        return sample

    rc, meminfo = runner.run(
        ["shell", "dumpsys", "meminfo", PACKAGE], timeout=15.0
    )
    pss_kb = parse_pss_kb(meminfo)
    objects_count = parse_objects_count(meminfo)
    fd_count, fd_source = get_fd_count(runner, pid, objects_count)

    sample.update(
        {
            "pss_kb": pss_kb,
            "fd": fd_count,
            "fd_source": fd_source,
            "objects": objects_count,
        }
    )
    pss_text = f"{pss_kb / 1024.0:.2f}MB" if pss_kb is not None else "UNPARSED"
    fd_text = str(fd_count) if fd_count is not None else "UNPARSED"
    reporter.info(
        f"{label} resources",
        f"PSS={pss_text} fd={fd_text}(source={fd_source}) "
        f"Objects={objects_count} meminfo_rc={rc}",
    )
    return sample


def assert_resource_bounds(reporter: Reporter, samples: List[Dict[str, object]]) -> None:
    reporter.info(
        "资源边界说明",
        "PSS 2048 MB / FD 4096 是防泄漏/失控上限，不是性能指标",
    )
    pss_values = [
        (str(item["label"]), int(item["pss_kb"]))
        for item in samples
        if item.get("pss_kb") is not None
    ]
    reporter.check(
        "资源边界: 每个循环都拿到 PSS 样本",
        len(pss_values) == len(samples),
        f"parsed={len(pss_values)}/{len(samples)}",
    )
    if pss_values:
        min_mb = min(value for _, value in pss_values) / 1024.0
        max_mb = max(value for _, value in pss_values) / 1024.0
        reporter.check(
            "资源边界: PSS > 0（防泄漏/失控上限，非性能指标）",
            all(value > 0 for _, value in pss_values),
            f"samples={len(pss_values)}, min={min_mb:.2f}MB, max={max_mb:.2f}MB",
        )
        reporter.check(
            "资源边界: PSS <= 2048 MB（防泄漏/失控上限，非性能指标）",
            all(value <= PSS_LIMIT_KB for _, value in pss_values),
            f"samples={len(pss_values)}, min={min_mb:.2f}MB, max={max_mb:.2f}MB",
        )
    else:
        reporter.check(
            "资源边界: PSS > 0（防泄漏/失控上限，非性能指标）",
            False,
            "没有可解析样本",
        )
        reporter.check(
            "资源边界: PSS <= 2048 MB（防泄漏/失控上限，非性能指标）",
            False,
            "没有可解析样本",
        )

    fd_values = [
        (str(item["label"]), item.get("fd"), str(item.get("fd_source")))
        for item in samples
        if item.get("fd") is not None
    ]
    if not fd_values:
        # 非 debuggable 包在 SELinux 下读不到 /proc/<pid>/fd，部分 ROM 的
        # dumpsys meminfo 也不给 Objects。这里必须标记 SKIP，不能伪造通过。
        reporter.skip(
            "资源边界: fd/句柄数",
            "没有可解析样本：/proc/<pid>/fd 被 SELinux 拒绝，meminfo 无 Objects",
        )
    else:
        if len(fd_values) != len(samples):
            reporter.info(
                "资源边界: fd/Objects 部分样本",
                f"parsed={len(fd_values)}/{len(samples)}；仅对已解析样本做上限断言",
            )
        max_fd = max(int(value) for _, value, _ in fd_values)
        reporter.check(
            "资源边界: fd < 4096（防泄漏/失控上限，非性能指标）",
            all(int(value) < FD_LIMIT for _, value, _ in fd_values),
            "samples={}, max={}, sources={}".format(
                len(fd_values),
                max_fd,
                sorted({source for _, _, source in fd_values}),
            ),
        )


class RotationGuard:
    KEYS = ("accelerometer_rotation", "user_rotation")

    def __init__(self) -> None:
        self.original: Optional[Dict[str, str]] = None

    def _get(
        self, runner: AdbRunner, key: str, *, cleanup: bool = False
    ) -> Tuple[int, str, str]:
        rc, out = runner.run(
            ["shell", "settings", "get", "system", key],
            timeout=6.0,
            cleanup=cleanup,
        )
        return rc, out.strip(), out

    def save(self, runner: AdbRunner, reporter: Reporter) -> None:
        original: Dict[str, str] = {}
        for key in self.KEYS:
            rc, value, out = self._get(runner, key)
            reporter.check(
                f"旋转: 保存原值 {key}",
                rc == 0 and value != "",
                f"rc={rc}, value={value!r}, {out}",
                critical=True,
            )
            original[key] = value
        self.original = original
        reporter.info("旋转: 原值", original)

    def put(
        self, runner: AdbRunner, reporter: Reporter, key: str, value: int
    ) -> None:
        rc, out = runner.run(
            ["shell", "settings", "put", "system", key, str(value)], timeout=6.0
        )
        ok = reporter.check(
            f"旋转: settings put {key}={value}",
            rc == 0,
            f"rc={rc}, {out}",
            critical=True,
        )
        read_rc, actual, read_out = self._get(runner, key)
        ok &= reporter.check(
            f"旋转: 设置回读 {key}={value}",
            read_rc == 0 and actual == str(value),
            f"rc={read_rc}, actual={actual!r}, {read_out}",
        )
        if not ok:
            raise TestAbort(f"旋转设置未生效: {key}={value}")

    def restore(self, runner: AdbRunner, reporter: Reporter) -> None:
        if self.original is None:
            return
        for key in self.KEYS:
            original = self.original.get(key)
            if original is None:
                continue
            try:
                if original == "" or original.lower() == "null":
                    rc, out = runner.run(
                        ["shell", "settings", "delete", "system", key],
                        timeout=6.0,
                        cleanup=True,
                    )
                    expected = "null"
                else:
                    rc, out = runner.run(
                        ["shell", "settings", "put", "system", key, original],
                        timeout=6.0,
                        cleanup=True,
                    )
                    expected = original
                read_rc, actual, read_out = self._get(runner, key, cleanup=True)
                reporter.check(
                    f"旋转: finally 恢复原值 {key}={original!r}",
                    rc == 0 and read_rc == 0 and actual == expected,
                    f"put_rc={rc}, get_rc={read_rc}, actual={actual!r}, "
                    f"out={out} {read_out}",
                )
            except Exception as exc:  # cleanup must continue for the other key
                reporter.check(
                    f"旋转: finally 恢复原值 {key}={original!r}",
                    False,
                    f"恢复失败: {exc}",
                )
def clear_logcat(runner: AdbRunner, reporter: Reporter) -> bool:
    attempts = [
        ["logcat", "-c", "-b", "all"],
        ["logcat", "-c"],
    ]
    last_actual = "no attempt"
    for attempt in attempts:
        rc, out = runner.run(attempt, timeout=12.0)
        last_actual = f"rc={rc}, {out}"
        if rc == 0:
            reporter.check(
                "日志基线: logcat 已清空（只统计本次运行后的日志）",
                True,
                format_command(runner.command(attempt)),
            )
            return True
    reporter.check(
        "日志基线: logcat 已清空（只统计本次运行后的日志）",
        False,
        last_actual,
        critical=True,
    )
    return False


def run_lifecycle(
    runner: AdbRunner,
    reporter: Reporter,
    component: str,
    args: argparse.Namespace,
    state: Dict[str, object],
    rotation: RotationGuard,
) -> None:
    reporter.info(
        "测试参数",
        f"package={PACKAGE} cycles={args.cycles} timeout={args.timeout}s",
    )

    if not clear_logcat(runner, reporter):
        raise TestAbort("无法建立本次 logcat 基线")
    state["logcat_cleared"] = True

    # Case 1: forced cold start.
    force_stop(runner, reporter, "冷启动")
    gone, pids, actual = wait_pid_gone(runner, timeout=8.0)
    reporter.check(
        "冷启动: force-stop 后旧进程已退出", gone, f"pids={pids}, {actual}"
    )
    start_activity(runner, reporter, component, "冷启动", wait=True)
    cold_pid = assert_alive_resumed(runner, reporter, "冷启动")
    loop_samples: List[Dict[str, object]] = []
    loop_samples.append(sample_resources(runner, reporter, "cold-start", cold_pid))

    # Case 2: HOME -> start, repeated.
    for index in range(1, args.cycles + 1):
        started = time.perf_counter()
        rc, out = runner.run(
            ["shell", "input", "keyevent", str(HOME_KEYCODE)], timeout=8.0
        )
        reporter.check(
            f"循环 {index}/{args.cycles}: HOME(KEYCODE_HOME=3) 命令成功",
            rc == 0,
            f"rc={rc}, {out}",
            critical=True,
        )
        pids, pid_rc, pid_out = get_pids(runner)
        reporter.check(
            f"循环 {index}/{args.cycles}: HOME 后进程仍存活",
            bool(pids),
            f"rc={pid_rc}, pids={pids}, {pid_out}",
            critical=True,
        )
        start_activity(
            runner,
            reporter,
            component,
            f"循环 {index}/{args.cycles} 回到前台",
            wait=False,
        )
        pid = assert_alive_resumed(
            runner, reporter, f"循环 {index}/{args.cycles}"
        )
        elapsed_ms = (time.perf_counter() - started) * 1000.0
        reporter.info(
            f"循环 {index}/{args.cycles} 耗时",
            f"{elapsed_ms:.1f} ms (HOME -> start -> RESUMED)",
        )
        loop_samples.append(
            sample_resources(runner, reporter, f"cycle-{index}", pid)
        )

    assert_resource_bounds(reporter, loop_samples)

    # Case 3: force-stop while running, then recover. PID must change.
    pids, rc, out = get_pids(runner)
    reporter.check(
        "后台强杀恢复: 强杀前进程存在",
        bool(pids),
        f"rc={rc}, pids={pids}, {out}",
        critical=True,
    )
    old_pid = pids[0] if pids else None
    force_stop(runner, reporter, "后台强杀恢复")
    gone, remaining, actual = wait_pid_gone(runner, timeout=8.0)
    reporter.check(
        "后台强杀恢复: force-stop 后进程已退出",
        gone,
        f"remaining={remaining}, {actual}",
        critical=True,
    )
    start_activity(runner, reporter, component, "后台强杀恢复", wait=True)
    new_pid = assert_alive_resumed(runner, reporter, "后台强杀恢复")
    reporter.check(
        "后台强杀恢复: PID 已变化且新进程存活",
        new_pid is not None and old_pid is not None and new_pid != old_pid,
        f"old_pid={old_pid}, new_pid={new_pid}",
        critical=True,
    )
    sample_resources(runner, reporter, "after-force-stop-recovery", new_pid)

    # Case 6: rotation via real system settings.
    assert_alive_resumed(runner, reporter, "旋转前")
    rotation.save(runner, reporter)
    rotation.put(runner, reporter, "accelerometer_rotation", 0)
    runner.budget.sleep(1.0)
    assert_alive_resumed(runner, reporter, "旋转 accelerometer_rotation=0")
    for value in (0, 1, 0):
        rotation.put(runner, reporter, "user_rotation", value)
        runner.budget.sleep(1.0)
        assert_alive_resumed(runner, reporter, f"旋转 user_rotation={value}")
CRASH_PATTERNS = [
    ("FATAL EXCEPTION", re.compile(r"FATAL EXCEPTION")),
    ("ANR in org.jmcomic.ui", re.compile(r"ANR in\s+org\.jmcomic\.ui\b")),
    (
        "Process org.jmcomic.ui ... has died",
        re.compile(r"Process\s+org\.jmcomic\.ui\b.*?has died"),
    ),
]


def scan_crashes(log_text: str, reporter: Reporter) -> None:
    for label, pattern in CRASH_PATTERNS:
        matches = list(pattern.finditer(log_text))
        reporter.check(
            f"崩溃扫描: 无 {label}",
            len(matches) == 0,
            f"hits={len(matches)}, first={first_match_line(log_text, pattern)}",
        )


def capture_logcat(
    runner: AdbRunner, reporter: Reporter, log_path: Path
) -> Tuple[str, bool]:
    attempts = [
        ["logcat", "-d", "-b", "all", "-v", "threadtime"],
        ["logcat", "-d", "-v", "threadtime"],
    ]
    text = ""
    captured = False
    last_actual = "no attempt"
    for attempt in attempts:
        try:
            rc, out = runner.run(attempt, timeout=18.0, cleanup=True)
        except Exception as exc:
            last_actual = f"命令异常: {exc}"
            continue
        last_actual = f"rc={rc}, bytes={len(out.encode('utf-8', 'replace'))}"
        if rc == 0:
            text = out
            captured = True
            break

    try:
        log_path.parent.mkdir(parents=True, exist_ok=True)
        payload = text if captured else f"## logcat capture failed: {last_actual}\n"
        with log_path.open(
            "w", encoding="utf-8", errors="replace", newline="\n"
        ) as handle:
            handle.write(payload)
        saved = log_path.is_file()
    except OSError as exc:
        reporter.check("日志保存: lifecycle-logcat.txt", False, str(exc))
        saved = False
    else:
        reporter.check(
            "日志保存: lifecycle-logcat.txt",
            saved,
            f"{log_path} ({log_path.stat().st_size if saved else 0} bytes)",
        )

    reporter.check(
        "日志采集: 本次 logcat 读取成功",
        captured,
        last_actual,
    )
    return text, captured and saved


def cleanup_app(runner: AdbRunner, reporter: Reporter) -> None:
    try:
        force_stop(runner, reporter, "清理", critical=False, cleanup=True)
        gone, pids, actual = wait_pid_gone(runner, timeout=5.0, cleanup=True)
        reporter.check(
            "清理: force-stop 后进程已退出（不卸载应用）",
            gone,
            f"pids={pids}, {actual}",
        )
    except Exception as exc:
        reporter.check(
            "清理: force-stop 后进程已退出（不卸载应用）",
            False,
            f"清理异常: {exc}",
        )


def parse_args(argv: Optional[Sequence[str]] = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Android 设备/模拟器生命周期与稳定性门禁（仅使用 adb 真实状态）"
    )
    parser.add_argument(
        "--serial",
        default=None,
        help="adb 设备序列号；省略时要求只有一台在线设备",
    )
    parser.add_argument(
        "--timeout",
        type=float,
        default=DEFAULT_TIMEOUT,
        help="总超时秒数（含强制清理），默认 180",
    )
    parser.add_argument(
        "--cycles",
        type=int,
        default=DEFAULT_CYCLES,
        help="HOME -> 重新启动循环次数，默认 10",
    )
    parser.add_argument(
        "--apk",
        default=None,
        help="可选 APK；提供时先执行 adb install -r -t",
    )
    args = parser.parse_args(argv)
    if args.cycles <= 0:
        parser.error("--cycles 必须大于 0")
    if args.timeout <= 0:
        parser.error("--timeout 必须大于 0")
    return args


def main(argv: Optional[Sequence[str]] = None) -> int:
    if hasattr(sys.stdout, "reconfigure"):
        try:
            sys.stdout.reconfigure(errors="replace")
        except Exception:
            pass

    args = parse_args(argv)
    budget = Budget(args.timeout)

    try:
        runner, serial, apk_path = preflight(args, budget)
    except EnvironmentProblem as exc:
        print(f"ENV FAIL | 环境不满足，exit 2 | {one_line(exc)}", flush=True)
        return 2
    except TestAbort as exc:
        print(f"ENV FAIL | 预检查失败，exit 2 | {one_line(exc)}", flush=True)
        return 2

    reporter = Reporter()
    rotation = RotationGuard()
    state: Dict[str, object] = {"logcat_cleared": False}
    aborted: Optional[str] = None

    unique_id = f"{time.strftime('%Y%m%d-%H%M%S')}-{os.getpid()}"
    artifact_dir = Path(__file__).resolve().parent / "_artifacts" / unique_id
    log_path = artifact_dir / "lifecycle-logcat.txt"
    try:
        artifact_dir.mkdir(parents=True, exist_ok=False)
    except OSError as exc:
        print(f"FAIL | 创建日志目录失败 | {artifact_dir} | {exc}", flush=True)
        return 1

    print(
        f"INFO | 本次唯一 ID | {unique_id} | artifacts={artifact_dir}",
        flush=True,
    )
    print(f"INFO | 日志文件 | {log_path}", flush=True)
    print(
        "INFO | 运行命令 | "
        + format_command(
            [
                "python",
                str(Path(__file__).resolve()),
                "--serial",
                serial,
                "--timeout",
                str(args.timeout),
                "--cycles",
                str(args.cycles),
            ]
            + (["--apk", str(apk_path)] if apk_path else [])
        ),
        flush=True,
    )

    try:
        component = resolve_launcher(runner, reporter)
        run_lifecycle(runner, reporter, component, args, state, rotation)
    except TestAbort as exc:
        aborted = str(exc)
        print(f"ABORT | {one_line(aborted)}", flush=True)
    except Exception as exc:  # final cleanup/log collection must still run
        aborted = f"未预期异常: {exc}"
        reporter.check("测试流程: 未发生未预期异常", False, aborted)

    # Mandatory finalization order: restore rotation, capture/scan logs, then
    # stop the app. The final intentional force-stop is outside the crash window.
    try:
        rotation.restore(runner, reporter)
    except Exception as exc:
        reporter.check(
            "旋转: finally 恢复原值", False, f"恢复阶段异常: {exc}"
        )

    log_text, log_ok = capture_logcat(runner, reporter, log_path)
    if bool(state.get("logcat_cleared")) and log_ok:
        scan_crashes(log_text, reporter)
    else:
        reporter.check(
            "崩溃扫描: 本次 logcat 窗口有效",
            False,
            "logcat 基线未建立、读取失败或日志文件保存失败",
        )

    cleanup_app(runner, reporter)

    elapsed = time.monotonic() - budget.started
    reporter.info(
        "运行结束",
        f"elapsed={elapsed:.1f}s/{args.timeout:.1f}s "
        f"checks_pass={reporter.passes} checks_fail={len(reporter.failures)} "
        f"checks_skip={reporter.skips}",
    )
    if reporter.failures:
        print(
            f"RESULT: FAIL | pass={reporter.passes}, fail={len(reporter.failures)}",
            flush=True,
        )
        for label, actual in reporter.failures:
            print(f"  - {label}: {actual}", flush=True)
        return 1
    if aborted is not None:
        print(f"RESULT: FAIL | 测试中止: {one_line(aborted)}", flush=True)
        return 1
    print(f"RESULT: PASS | checks={reporter.passes}", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())