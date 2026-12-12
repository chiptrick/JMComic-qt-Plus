#!/usr/bin/env python3
"""通过 adb 在 Android 设备/模拟器上运行 JMComic Qt 离线回归门禁。

退出码：
  0  回归通过
  1  回归断言失败或等待超时
  2  环境/前置条件不满足（adb、设备、APK、安装、组件解析等）

脚本只依赖 Python 3 标准库。APK、设备与回归参数均来自仓库中已确认的实现：
  - 包名：org.jmcomic.ui
  - intent extra：jm.args = "--regress"
  - 汇总行：PASS N / FAIL N / SKIP N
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
REGRESS_EXTRA_KEY = "jm.args"
REGRESS_EXTRA_VALUE = "--regress"

REPO_ROOT = Path(__file__).resolve().parents[2]
ANDROID_TEST_DIR = REPO_ROOT / "tests" / "android"
ARTIFACT_ROOT = ANDROID_TEST_DIR / "_artifacts"
DIST_DIR = REPO_ROOT / "cpp" / "dist"

DEFAULT_TIMEOUT_SECONDS = 180
DEVICE_LIST_TIMEOUT_SECONDS = 20
PROPERTY_TIMEOUT_SECONDS = 20
INSTALL_TIMEOUT_SECONDS = 600
AAPT_TIMEOUT_SECONDS = 60
LOGCAT_CLEAR_TIMEOUT_SECONDS = 30
FORCE_STOP_TIMEOUT_SECONDS = 30
START_TIMEOUT_SECONDS = 60
LOGCAT_FETCH_TIMEOUT_SECONDS = 30
CLEANUP_FETCH_TIMEOUT_SECONDS = 20
CLEANUP_UNINSTALL_TIMEOUT_SECONDS = 120
FINAL_LOG_SETTLE_SECONDS = 0.5
POLL_INTERVAL_SECONDS = 1.0

SUMMARY_RE = re.compile(r"PASS (\d+) / FAIL (\d+) / SKIP (\d+)")
COMPONENT_RE = re.compile(
    r"(?P<package>[A-Za-z0-9_]+(?:\.[A-Za-z0-9_]+)*)/"
    r"(?P<activity>[A-Za-z0-9_.$]+)"
)
AAPT_ACTIVITY_NAME_RE = re.compile(r"\bname=['\"]([^'\"]+)['\"]")

FORBIDDEN_LOG_PATTERNS: Tuple[Tuple[str, re.Pattern], ...] = (
    ("logcat 无 FATAL EXCEPTION", re.compile(r"FATAL EXCEPTION")),
    ("logcat 无 AndroidRuntime.*FATAL", re.compile(r"AndroidRuntime.*FATAL")),
    ("logcat 无 QML error", re.compile(r"QML error")),
)


class PreconditionError(RuntimeError):
    """环境或测试前置条件不满足，进程应返回 2。"""


class RuntimeCommandError(RuntimeError):
    """运行阶段命令失败，进程应返回 1。"""


def _run_command(
    command: Sequence[str],
    *,
    timeout: float,
    description: str,
    precondition: bool = False,
) -> subprocess.CompletedProcess:
    """执行命令；所有调用都必须显式传入 timeout。"""
    argv = [str(part) for part in command]
    try:
        return subprocess.run(
            argv,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
            check=False,
        )
    except subprocess.TimeoutExpired as exc:
        message = f"{description}超时（{timeout:g} 秒）"
        if precondition:
            raise PreconditionError(message) from exc
        raise RuntimeCommandError(message) from exc
    except OSError as exc:
        message = f"{description}执行失败：{exc}"
        if precondition:
            raise PreconditionError(message) from exc
        raise RuntimeCommandError(message) from exc


def _combined_output(proc: subprocess.CompletedProcess) -> str:
    stdout = proc.stdout or ""
    stderr = proc.stderr or ""
    if stdout and stderr:
        return stdout.rstrip() + "\n" + stderr
    return stdout or stderr


def _tail(text: str, line_count: int) -> str:
    lines = text.splitlines()
    return "\n".join(lines[-line_count:])


def _positive_int(value: str) -> int:
    try:
        parsed = int(value)
    except ValueError as exc:
        raise argparse.ArgumentTypeError("必须是整数") from exc
    if parsed <= 0:
        raise argparse.ArgumentTypeError("必须大于 0")
    return parsed


def parse_args(argv: Optional[Sequence[str]] = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description=(
            "通过 adb 安装并运行 C++/QML Android 应用的离线回归门禁。"
            "回归参数通过 intent extra jm.args 传入 --regress。"
        )
    )
    parser.add_argument(
        "--apk",
        metavar="PATH",
        help="APK 路径；省略时使用 cpp/dist 下最新的 *x86_64*.apk",
    )
    parser.add_argument(
        "--serial",
        metavar="SERIAL",
        help="adb 设备序列号；省略时必须只有一台在线设备",
    )
    parser.add_argument(
        "--timeout",
        type=_positive_int,
        default=DEFAULT_TIMEOUT_SECONDS,
        metavar="SECONDS",
        help=f"等待回归汇总行的最长时间（默认 {DEFAULT_TIMEOUT_SECONDS} 秒）",
    )
    parser.add_argument(
        "--no-install",
        action="store_true",
        help="跳过 APK 安装，但要求目标包已经安装",
    )
    parser.add_argument(
        "--uninstall",
        action="store_true",
        help="测试结束后卸载 %s（默认不卸载）" % PACKAGE,
    )
    parser.add_argument(
        "--keep-logcat",
        action="store_true",
        help="成功时也保留 logcat.txt（失败时始终保留）",
    )
    return parser.parse_args(argv)


def find_adb() -> Optional[Path]:
    found = shutil.which("adb")
    if found:
        return Path(found)

    executable = "adb.exe" if os.name == "nt" else "adb"
    sdk_roots: List[Path] = []
    for env_name in ("ANDROID_HOME", "ANDROID_SDK_ROOT"):
        value = os.environ.get(env_name)
        if value:
            sdk_roots.append(Path(value))
    local_app_data = os.environ.get("LOCALAPPDATA")
    if local_app_data:
        sdk_roots.append(Path(local_app_data) / "Android" / "Sdk")

    for sdk_root in sdk_roots:
        candidate = sdk_root / "platform-tools" / executable
        if candidate.is_file():
            return candidate
    return None


def latest_x86_64_apk() -> Optional[Path]:
    if not DIST_DIR.is_dir():
        return None
    candidates = [
        path
        for path in DIST_DIR.glob("*.apk")
        if path.is_file() and "x86_64" in path.name.lower()
    ]
    if not candidates:
        return None
    return max(candidates, key=lambda path: (path.stat().st_mtime_ns, path.name.lower()))


def resolve_apk_argument(explicit_apk: Optional[str], no_install: bool) -> Optional[Path]:
    if explicit_apk:
        path = Path(explicit_apk).expanduser()
        if not path.is_absolute():
            path = Path.cwd() / path
        path = path.resolve()
        if not path.is_file():
            raise PreconditionError(f"APK 不存在：{path}")
        return path

    latest = latest_x86_64_apk()
    if latest is None and not no_install:
        raise PreconditionError(
            f"在 {DIST_DIR} 下找不到 *x86_64*.apk；请先构建 APK 或使用 --apk 指定。"
        )
    return latest


def select_device(adb: Path, requested_serial: Optional[str]) -> str:
    proc = _run_command(
        [str(adb), "devices"],
        timeout=DEVICE_LIST_TIMEOUT_SECONDS,
        description="获取 adb 设备列表",
        precondition=True,
    )
    output = _combined_output(proc)
    if proc.returncode != 0:
        raise PreconditionError(f"adb devices 失败：\n{_tail(output, 20)}")

    states = {}
    for line in (proc.stdout or "").splitlines():
        stripped = line.strip()
        if not stripped or stripped.startswith("List of devices attached"):
            continue
        parts = stripped.split()
        if len(parts) >= 2:
            states[parts[0]] = parts[1]

    if requested_serial:
        state = states.get(requested_serial)
        if state != "device":
            actual = state if state is not None else "未出现在 adb devices 中"
            raise PreconditionError(
                f"设备 {requested_serial} 不在线（状态：{actual}）。"
            )
        return requested_serial

    online = [serial for serial, state in states.items() if state == "device"]
    if not online:
        detail = ", ".join(f"{serial}({state})" for serial, state in states.items())
        raise PreconditionError(
            "没有在线 Android 设备。adb devices 状态："
            + (detail if detail else "无设备")
        )
    if len(online) > 1:
        raise PreconditionError(
            "发现多台在线设备："
            + ", ".join(online)
            + "；请使用 --serial 指定目标设备。"
        )
    return online[0]


def check_boot_completed(adb: Path, serial: str) -> None:
    proc = _run_command(
        [str(adb), "-s", serial, "shell", "getprop", "sys.boot_completed"],
        timeout=PROPERTY_TIMEOUT_SECONDS,
        description="检查系统启动状态",
        precondition=True,
    )
    value = (proc.stdout or "").strip()
    if proc.returncode != 0 or value != "1":
        output = _combined_output(proc)
        raise PreconditionError(
            f"设备未完成启动：sys.boot_completed={value!r}。\n{_tail(output, 10)}"
        )


def ensure_package_installed(adb: Path, serial: str) -> None:
    proc = _run_command(
        [str(adb), "-s", serial, "shell", "pm", "path", PACKAGE],
        timeout=PROPERTY_TIMEOUT_SECONDS,
        description="确认目标包已安装",
        precondition=True,
    )
    paths = [line.strip() for line in (proc.stdout or "").splitlines() if line.strip()]
    if proc.returncode != 0 or not any(line.startswith("package:") for line in paths):
        output = _combined_output(proc)
        raise PreconditionError(
            f"目标包 {PACKAGE} 未安装（--no-install 要求预先安装）。\n"
            f"{_tail(output, 10)}"
        )


def install_apk(adb: Path, serial: str, apk: Path) -> None:
    proc = _run_command(
        [str(adb), "-s", serial, "install", "-r", "-t", str(apk)],
        timeout=INSTALL_TIMEOUT_SECONDS,
        description="安装 APK",
        precondition=True,
    )
    output = _combined_output(proc)
    print("[安装] adb install 输出：")
    print(output.strip() if output.strip() else "(空)")
    if proc.returncode != 0 or "Success" not in output:
        raise PreconditionError(
            "APK 安装失败：adb install 输出中未找到 Success。"
        )


def clear_logcat(adb: Path, serial: str) -> None:
    proc = _run_command(
        [str(adb), "-s", serial, "logcat", "-c"],
        timeout=LOGCAT_CLEAR_TIMEOUT_SECONDS,
        description="清空 logcat",
        precondition=True,
    )
    if proc.returncode != 0:
        raise PreconditionError(
            "清空 logcat 失败：\n" + _tail(_combined_output(proc), 10)
        )


def force_stop_package(adb: Path, serial: str) -> None:
    proc = _run_command(
        [str(adb), "-s", serial, "shell", "am", "force-stop", PACKAGE],
        timeout=FORCE_STOP_TIMEOUT_SECONDS,
        description="停止目标应用",
        precondition=True,
    )
    if proc.returncode != 0:
        raise PreconditionError(
            "停止目标应用失败：\n" + _tail(_combined_output(proc), 10)
        )


def _component_from_package_manager(adb: Path, serial: str) -> Optional[str]:
    try:
        proc = _run_command(
            [
                str(adb),
                "-s",
                serial,
                "shell",
                "cmd",
                "package",
                "resolve-activity",
                "--brief",
                PACKAGE,
            ],
            timeout=PROPERTY_TIMEOUT_SECONDS,
            description="通过包管理器解析 launchable activity",
        )
    except RuntimeCommandError as exc:
        print(f"[组件] 包管理器解析失败：{exc}")
        return None

    if proc.returncode != 0:
        print("[组件] 包管理器解析失败：")
        print(_tail(_combined_output(proc), 10))
        return None

    lines = [line.strip() for line in (proc.stdout or "").splitlines() if line.strip()]
    if lines:
        match = COMPONENT_RE.fullmatch(lines[-1])
        if match and match.group("package") == PACKAGE:
            return f"{match.group('package')}/{match.group('activity')}"
    print("[组件] 包管理器输出最后一行不是有效的 pkg/Activity。")
    return None


def _version_sort_key(name: str) -> Tuple[Tuple[int, ...], str]:
    numbers = tuple(int(part) for part in re.findall(r"\d+", name))
    return numbers, name


def find_latest_aapt2() -> Optional[Path]:
    local_app_data = os.environ.get("LOCALAPPDATA")
    if not local_app_data:
        return None
    build_tools = Path(local_app_data) / "Android" / "Sdk" / "build-tools"
    if not build_tools.is_dir():
        return None

    try:
        directories = [path for path in build_tools.iterdir() if path.is_dir()]
    except OSError:
        return None
    candidates = [
        directory / "aapt2.exe"
        for directory in directories
        if (directory / "aapt2.exe").is_file()
    ]
    if not candidates:
        return None
    return max(candidates, key=lambda path: _version_sort_key(path.parent.name))


def _component_from_aapt2(apk: Optional[Path]) -> Optional[str]:
    if apk is None:
        print("[组件] 无 APK 路径，无法使用 aapt2 回退解析。")
        return None

    aapt2 = find_latest_aapt2()
    if aapt2 is None:
        print(
            "[组件] 找不到 aapt2.exe："
            r"%LOCALAPPDATA%\Android\Sdk\build-tools\<最新版>\aapt2.exe"
        )
        return None

    try:
        proc = _run_command(
            [str(aapt2), "dump", "badging", str(apk)],
            timeout=AAPT_TIMEOUT_SECONDS,
            description="aapt2 dump badging",
        )
    except RuntimeCommandError as exc:
        print(f"[组件] aapt2 解析失败：{exc}")
        return None

    if proc.returncode != 0:
        print(f"[组件] aapt2 解析失败（退出码 {proc.returncode}）：")
        print(_tail(_combined_output(proc), 10))
        return None

    for line in (proc.stdout or "").splitlines():
        if not line.startswith("launchable-activity:"):
            continue
        match = AAPT_ACTIVITY_NAME_RE.search(line)
        if match and match.group(1).strip():
            activity = match.group(1).strip()
            print(f"[组件] 使用 aapt2：{aapt2}")
            return f"{PACKAGE}/{activity}"

    print("[组件] aapt2 badging 输出中没有 launchable-activity。")
    return None


def resolve_launch_component(adb: Path, serial: str, apk: Optional[Path]) -> str:
    component = _component_from_package_manager(adb, serial)
    if component:
        print(f"[组件] 使用包管理器解析：{component}")
        return component

    component = _component_from_aapt2(apk)
    if component:
        return component

    raise PreconditionError(
        "无法解析 launchable activity；已尝试 cmd package resolve-activity "
        "和 aapt2 dump badging。不会猜测组件名。"
    )


def start_application(adb: Path, serial: str, component: str) -> Tuple[bool, str]:
    try:
        proc = _run_command(
            [
                str(adb),
                "-s",
                serial,
                "shell",
                "am",
                "start",
                "-W",
                "-n",
                component,
                "--es",
                REGRESS_EXTRA_KEY,
                REGRESS_EXTRA_VALUE,
            ],
            timeout=START_TIMEOUT_SECONDS,
            description="启动应用并传入回归参数",
        )
    except RuntimeCommandError as exc:
        return False, str(exc)

    output = _combined_output(proc)
    print("[运行] am start 输出：")
    print(output.strip() if output.strip() else "(空)")

    has_error_marker = bool(
        re.search(r"(?m)^\s*Error:", output) or "Error type" in output
    )
    if proc.returncode != 0:
        return False, f"am start 退出码为 {proc.returncode}"
    if has_error_marker:
        return False, "am start 输出包含 Error"
    return True, "am start 返回成功"


def fetch_logcat(adb: Path, serial: str, timeout: float) -> str:
    proc = _run_command(
        [str(adb), "-s", serial, "logcat", "-d", "-v", "brief"],
        timeout=timeout,
        description="读取 logcat",
    )
    if proc.returncode != 0:
        raise RuntimeCommandError(
            "读取 logcat 失败：\n" + _tail(_combined_output(proc), 20)
        )
    return proc.stdout or ""


def try_fetch_logcat(adb: Path, serial: str, timeout: float) -> str:
    try:
        return fetch_logcat(adb, serial, timeout)
    except RuntimeCommandError as exc:
        print(f"[日志] 读取失败：{exc}")
        return ""


def wait_for_summary(
    adb: Path,
    serial: str,
    timeout_seconds: int,
) -> Tuple[Optional[re.Match], str, bool, Optional[str]]:
    """轮询 logcat，返回 (汇总匹配, 日志, 是否超时, 读取错误)。"""
    deadline = time.monotonic() + timeout_seconds
    log_text = ""
    first_poll = True

    while True:
        remaining = deadline - time.monotonic()
        if not first_poll and remaining <= 0:
            return None, log_text, True, None

        fetch_timeout = max(1.0, min(LOGCAT_FETCH_TIMEOUT_SECONDS, remaining))
        try:
            log_text = fetch_logcat(adb, serial, fetch_timeout)
        except RuntimeCommandError as exc:
            return None, log_text, False, str(exc)

        matches = list(SUMMARY_RE.finditer(log_text))
        if matches:
            return matches[-1], log_text, False, None

        first_poll = False
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            return None, log_text, True, None
        time.sleep(min(POLL_INTERVAL_SECONDS, remaining))


def _matching_log_lines(text: str, pattern: re.Pattern) -> List[str]:
    return [line.strip() for line in text.splitlines() if pattern.search(line)]


def build_checks(
    log_text: str,
    summary: Optional[re.Match],
    start_ok: bool,
    start_detail: str,
    timed_out: bool,
    wait_error: Optional[str],
) -> List[Tuple[bool, str, str]]:
    checks: List[Tuple[bool, str, str]] = []

    checks.append((start_ok, "启动命令无错误", start_detail))

    if summary is None:
        if timed_out:
            detail = "等待超时，未找到 PASS / FAIL / SKIP 汇总行"
        elif wait_error:
            detail = f"读取 logcat 失败：{wait_error}"
        else:
            detail = "未找到 PASS / FAIL / SKIP 汇总行"
        checks.append((False, "找到回归汇总行", detail))
        checks.append((False, "FAIL 计数为 0", "未找到汇总行，无法确认"))
        checks.append((False, "PASS 计数大于 0", "未找到汇总行，无法确认"))
    else:
        pass_count = int(summary.group(1))
        fail_count = int(summary.group(2))
        skip_count = int(summary.group(3))
        checks.append((True, "找到回归汇总行", summary.group(0)))
        checks.append((fail_count == 0, "FAIL 计数为 0", f"FAIL={fail_count}"))
        checks.append((pass_count > 0, "PASS 计数大于 0", f"PASS={pass_count}"))
        print(f"[回归] SKIP={skip_count}（SKIP 记录但不算失败）")

    for check_name, pattern in FORBIDDEN_LOG_PATTERNS:
        matches = _matching_log_lines(log_text, pattern)
        if matches:
            first = matches[0]
            if len(first) > 240:
                first = first[:237] + "..."
            detail = f"发现 {len(matches)} 行；首行：{first}"
            checks.append((False, check_name, detail))
        else:
            checks.append((True, check_name, "未发现"))

    return checks


def print_checks(checks: Sequence[Tuple[bool, str, str]]) -> bool:
    print("\n==== PASS/FAIL 明细 ====")
    for ok, name, detail in checks:
        marker = "PASS" if ok else "FAIL"
        print(f"[{marker}] {name}：{detail}")
    return all(ok for ok, _, _ in checks)


def print_log_tail(log_text: str, line_count: int = 200) -> None:
    lines = log_text.splitlines()
    print(f"\n---- logcat 最后 {min(line_count, len(lines))} 行 ----")
    if not lines:
        print("(空)")
        return
    for line in lines[-line_count:]:
        print(line)
    print("---- logcat 末尾结束 ----")


def make_artifact_dir() -> Path:
    timestamp = datetime.now().strftime("%Y%m%d_%H%M%S_%f")
    base_name = f"{timestamp}_{os.getpid()}"
    ARTIFACT_ROOT.mkdir(parents=True, exist_ok=True)
    candidate = ARTIFACT_ROOT / base_name
    suffix = 1
    while candidate.exists():
        candidate = ARTIFACT_ROOT / f"{base_name}_{suffix}"
        suffix += 1
    candidate.mkdir(parents=False, exist_ok=False)
    return candidate


def save_logcat(path: Path, log_text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    text = log_text if log_text.endswith("\n") else log_text + "\n"
    path.write_text(text, encoding="utf-8")


def main(argv: Optional[Sequence[str]] = None) -> int:
    args = parse_args(argv)

    # ---- 前置检查：任何不满足都以 exit 2 结束 ----
    try:
        adb = find_adb()
        if adb is None:
            raise PreconditionError(
                "找不到 adb。请把 platform-tools 加入 PATH，"
                "或设置 ANDROID_HOME / ANDROID_SDK_ROOT。"
            )
        print(f"[环境] adb：{adb}")

        serial = select_device(adb, args.serial)
        print(f"[环境] 设备：{serial}")

        check_boot_completed(adb, serial)
        print("[环境] sys.boot_completed=1")

        apk = resolve_apk_argument(args.apk, args.no_install)
        if apk is not None:
            print(f"[环境] APK：{apk}")
        else:
            print("[环境] APK：未使用（--no-install，且未找到默认 APK）")
    except PreconditionError as exc:
        print(f"[ENV FAIL] {exc}", file=sys.stderr)
        return 2

    try:
        artifact_dir = make_artifact_dir()
    except OSError as exc:
        print(f"[ENV FAIL] 无法创建日志目录 {ARTIFACT_ROOT}：{exc}", file=sys.stderr)
        return 2

    logcat_text = ""
    run_attempted = False
    exit_code = 1

    try:
        if args.no_install:
            print("[安装] --no-install：跳过安装，确认目标包已安装。")
            ensure_package_installed(adb, serial)
        else:
            if apk is None:
                raise PreconditionError("安装流程缺少 APK 路径")
            install_apk(adb, serial, apk)
            ensure_package_installed(adb, serial)

        component = resolve_launch_component(adb, serial, apk)

        print("[运行] 清空 logcat。")
        clear_logcat(adb, serial)
        run_attempted = True

        print("[运行] 强制停止旧进程。")
        force_stop_package(adb, serial)

        start_ok, start_detail = start_application(adb, serial, component)
        summary: Optional[re.Match] = None
        timed_out = False
        wait_error: Optional[str] = None

        if start_ok:
            print(f"[运行] 等待回归汇总行，最多 {args.timeout} 秒。")
            summary, logcat_text, timed_out, wait_error = wait_for_summary(
                adb, serial, args.timeout
            )
            if summary is not None:
                print(f"[运行] 找到汇总行：{summary.group(0)}")
                time.sleep(FINAL_LOG_SETTLE_SECONDS)
                settled_log = try_fetch_logcat(
                    adb, serial, CLEANUP_FETCH_TIMEOUT_SECONDS
                )
                if settled_log:
                    logcat_text = settled_log
                    settled_matches = list(SUMMARY_RE.finditer(logcat_text))
                    if settled_matches:
                        summary = settled_matches[-1]
        else:
            print(f"[运行] 启动失败：{start_detail}")
            logcat_text = try_fetch_logcat(
                adb, serial, CLEANUP_FETCH_TIMEOUT_SECONDS
            )

        if timed_out:
            refreshed = try_fetch_logcat(
                adb, serial, CLEANUP_FETCH_TIMEOUT_SECONDS
            )
            if refreshed:
                logcat_text = refreshed
            print_log_tail(logcat_text, 200)

        checks = build_checks(
            log_text=logcat_text,
            summary=summary,
            start_ok=start_ok,
            start_detail=start_detail,
            timed_out=timed_out,
            wait_error=wait_error,
        )
        passed = print_checks(checks)

        if summary is not None:
            pass_count = int(summary.group(1))
            fail_count = int(summary.group(2))
            skip_count = int(summary.group(3))
            print(
                f"\n[结果] PASS {pass_count} / FAIL {fail_count} / SKIP {skip_count}"
            )
        else:
            print("\n[结果] 未获得回归汇总行")

        exit_code = 0 if passed else 1
        print(f"[结果] 门禁{'通过' if passed else '失败'}。")
        return exit_code

    except PreconditionError as exc:
        exit_code = 2
        print(f"[ENV FAIL] {exc}", file=sys.stderr)
        return 2
    except RuntimeCommandError as exc:
        exit_code = 1
        print(f"[TEST FAIL] {exc}", file=sys.stderr)
        return 1
    except Exception as exc:  # 保证 finally 仍能清理并保留现场日志
        exit_code = 1
        print(f"[TEST FAIL] 未预期错误：{exc}", file=sys.stderr)
        return 1
    finally:
        # 无论成功失败都先停止应用。
        try:
            force_stop_package(adb, serial)
        except (PreconditionError, RuntimeCommandError) as exc:
            print(f"[清理] 警告：force-stop 失败：{exc}", file=sys.stderr)

        # 再抓一次最终日志并写入 artifacts。
        if run_attempted:
            final_log = try_fetch_logcat(
                adb, serial, CLEANUP_FETCH_TIMEOUT_SECONDS
            )
            if final_log:
                logcat_text = final_log
            log_path = artifact_dir / "logcat.txt"
            try:
                save_logcat(log_path, logcat_text)
                if args.keep_logcat or exit_code != 0:
                    print(f"[日志] 已保留：{log_path}")
                else:
                    log_path.unlink()
                    artifact_dir.rmdir()
                    print("[日志] 门禁通过且未指定 --keep-logcat，logcat.txt 已删除。")
            except OSError as exc:
                print(f"[日志] 警告：保存或删除日志失败：{exc}", file=sys.stderr)
        else:
            try:
                artifact_dir.rmdir()
            except OSError:
                pass

        if args.uninstall:
            try:
                proc = _run_command(
                    [str(adb), "-s", serial, "uninstall", PACKAGE],
                    timeout=CLEANUP_UNINSTALL_TIMEOUT_SECONDS,
                    description="卸载目标包",
                    precondition=True,
                )
                output = _combined_output(proc)
                if proc.returncode != 0 or "Success" not in output:
                    print(
                        "[清理] 警告：adb uninstall 未返回 Success：\n"
                        + _tail(output, 10),
                        file=sys.stderr,
                    )
                else:
                    print(f"[清理] 已卸载 {PACKAGE}。")
            except PreconditionError as exc:
                print(f"[清理] 警告：卸载失败：{exc}", file=sys.stderr)


if __name__ == "__main__":
    sys.exit(main())
