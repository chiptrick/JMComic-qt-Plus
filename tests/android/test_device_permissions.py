#!/usr/bin/env python3
"""Android 权限拒绝门禁：撤销存储权限后启动应用，断言不崩溃且 Activity RESUMED。

退出码：
  0  通过
  1  断言失败（启动/进程/RESUMED/崩溃或 QML 警告检查未通过）
  2  环境/前置条件不满足（adb 不可用、设备不在线、包未安装、入口解析失败、
     logcat 基线无法建立、没有可撤销的已授权存储权限——保持原语义）

P2-30 / P3-04 整改：
  - `--timeout` 传递给所有 adb 调用（不再定义后不用）；
  - 启动入口 Activity 运行时解析（cmd package resolve-activity），不硬编码 QtActivity；
  - RESUMED / pid / 授权状态按包名、组件、权限行精确匹配，不再全文子串偶然命中；
  - 启动前 `adb logcat -c` 建立日志基线；崩溃扫描补 native Fatal signal 与 ANR，
    QML 警告改为可命中的常见 QML 告警正则（原 "QML error" 全仓无产出点）。
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import time
from typing import List, Optional, Sequence, Tuple

PKG = "org.jmcomic.ui"
PERMS = (
    "android.permission.READ_EXTERNAL_STORAGE",
    "android.permission.WRITE_EXTERNAL_STORAGE",
)

COMPONENT_RE = re.compile(r"^([A-Za-z0-9_.]+)/([A-Za-z0-9_.$]+)$")
ACTIVITY_LINE_RE = re.compile(r"\b(?:mResumedActivity|topResumedActivity|ResumedActivity)\b")
STATE_RESUMED_RE = re.compile(r"\bstate\s*=\s*RESUMED\b")

CRASH_PATTERNS = (
    ("FATAL EXCEPTION", re.compile(r"FATAL EXCEPTION")),
    ("native Fatal signal", re.compile(r"Fatal signal")),
    ("ANR（ANR in）", re.compile(r"\bANR in\s+")),
    ("ANR（Application Not Responding）", re.compile(r"Application Not Responding")),
)
QML_WARNING_PATTERNS = (
    ("TypeError/ReferenceError/SyntaxError/RangeError",
     re.compile(r"\b(?:TypeError|ReferenceError|SyntaxError|RangeError)\b")),
    ("Binding loop detected", re.compile(r"Binding loop detected")),
    ("QML 组件警告（QML <Type>: ...）",
     re.compile(r"\bQML\s+[A-Za-z_][\w.]*\s*:")),
)

POLL_SECONDS = 0.5

# 由 main() 在 find_adb() 后赋值为实际 adb 可执行文件路径（含 PATH / SDK 回退）。
ADB = "adb"


class EnvProblem(RuntimeError):
    """环境/前置条件不满足：exit 2。"""


class AdbTimeout(RuntimeError):
    """adb 命令超时。"""


def find_adb() -> str:
    found = shutil.which("adb")
    if found:
        return found
    exe = "adb.exe" if os.name == "nt" else "adb"
    roots = [os.environ.get("ANDROID_HOME"), os.environ.get("ANDROID_SDK_ROOT")]
    local = os.environ.get("LOCALAPPDATA")
    if local:
        roots.append(os.path.join(local, "Android", "Sdk"))
    for root in roots:
        if not root:
            continue
        candidate = os.path.join(root, "platform-tools", exe)
        if os.path.isfile(candidate):
            return candidate
    raise EnvProblem("找不到 adb；请把 platform-tools 加入 PATH 或设置 ANDROID_HOME")


def adb_run(args: Sequence[str], timeout: float) -> subprocess.CompletedProcess:
    try:
        return subprocess.run(
            [ADB, *args],
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
            check=False,
        )
    except subprocess.TimeoutExpired as exc:
        raise AdbTimeout(f"adb 命令超时（{timeout:g}s）：{' '.join(args)}") from exc
    except OSError as exc:
        raise EnvProblem(f"adb 执行失败：{exc}") from exc


def sh(serial: str, cmd: Sequence[str], timeout: float) -> subprocess.CompletedProcess:
    return adb_run(["-s", serial, "shell", *cmd], timeout)


def render(proc: subprocess.CompletedProcess) -> str:
    return (proc.stdout or "").strip()


def parse_granted_state(dump: str, perm: str) -> Optional[bool]:
    """按行解析 dumpsys package 中指定权限的 granted 状态；runtime 块优先。"""
    runtime_value: Optional[bool] = None
    any_value: Optional[bool] = None
    section = ""
    line_re = re.compile(rf"^{re.escape(perm)}:\s*granted=(true|false)\b")
    for raw in dump.splitlines():
        stripped = raw.strip()
        if stripped.endswith(":") and " " in stripped and not stripped.startswith(perm + ":"):
            section = stripped[:-1].strip().lower()
            continue
        match = line_re.match(stripped)
        if match:
            value = match.group(1) == "true"
            any_value = value
            if section == "runtime permissions":
                runtime_value = value
    return runtime_value if runtime_value is not None else any_value


def parse_pids(output: str) -> List[int]:
    pids: List[int] = []
    for token in output.split():
        if re.fullmatch(r"\d+", token):
            pids.append(int(token))
    return pids


def canonical_component(raw: str) -> Optional[str]:
    raw = raw.strip()
    match = COMPONENT_RE.fullmatch(raw)
    if not match:
        return None
    pkg, activity = match.group(1), match.group(2)
    if pkg != PKG:
        return None
    if activity.startswith("."):
        activity = pkg + activity
    elif "." not in activity:
        activity = pkg + "." + activity
    return f"{pkg}/{activity}"


def resolve_component(serial: str, timeout: float) -> str:
    attempts = [
        ["cmd", "package", "resolve-activity", "--brief", PKG],
        ["cmd", "package", "resolve-activity", "--brief", "-a",
         "android.intent.action.MAIN", "-c", "android.intent.category.LAUNCHER", PKG],
    ]
    last_out = ""
    for attempt in attempts:
        proc = sh(serial, attempt, timeout)
        out = proc.stdout or ""
        last_out = out
        if proc.returncode != 0:
            continue
        for line in reversed(out.splitlines()):
            component = canonical_component(line)
            if component:
                return component
    raise EnvProblem(f"无法解析 {PKG} 的 launchable activity：{last_out.strip()[:300]}")


def resumed_evidence(dump: str, component: str) -> str:
    """精确断言组件（pkg/activity）处于 RESUMED；不再用 pkg 全文子串。"""
    for line in dump.splitlines():
        if ACTIVITY_LINE_RE.search(line) and component in line:
            return line.strip()[:300]
    for block in dump.split("ActivityRecord{")[1:]:
        if component not in block:
            continue
        if STATE_RESUMED_RE.search(block):
            head = block.splitlines()[0].strip() if block.splitlines() else ""
            return ("ActivityRecord{" + head)[:300]
    return ""


def scan_lines(log_text: str, label: str, patterns) -> Tuple[bool, str]:
    for pattern_label, pattern in patterns:
        matches = [ln.strip() for ln in log_text.splitlines() if pattern.search(ln)]
        if matches:
            first = matches[0][:240]
            return False, f"{label}: 发现 {len(matches)} 行（{pattern_label}）；首行：{first}"
    return True, "未发现"


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Android 权限拒绝门禁：撤销存储权限后启动并断言不崩溃/ RESUMED"
    )
    ap.add_argument("--serial", required=True)
    ap.add_argument("--timeout", type=int, default=120, help="单条 adb 命令超时秒数（默认 120）")
    a = ap.parse_args()
    serial = a.serial
    timeout = max(1.0, float(a.timeout))

    try:
        global ADB
        ADB = find_adb()
        devices = adb_run(["devices"], timeout)
        if devices.returncode != 0:
            raise EnvProblem("adb devices 失败")
        state = adb_run(["-s", serial, "get-state"], timeout)
        if state.returncode != 0 or "device" not in render(state).split():
            raise EnvProblem(f"设备 {serial} 不在线")
        path_out = render(sh(serial, ["pm", "path", PKG], timeout))
        if not any(line.strip().startswith("package:") for line in path_out.splitlines()):
            raise EnvProblem(f"包 {PKG} 未安装")
        component = resolve_component(serial, timeout)
        print("[环境] 解析到入口组件:", component)
        original = {
            p: parse_granted_state(render(sh(serial, ["dumpsys", "package", PKG], timeout)), p)
            for p in PERMS
        }
        print("[环境] 原始授权状态:", original)
        # 启动前清空 logcat，只统计本次运行产生的日志。
        clear = adb_run(["-s", serial, "logcat", "-c"], timeout)
        if clear.returncode != 0:
            raise EnvProblem(f"logcat -c 失败：{render(clear)[:200]}")
    except (EnvProblem, AdbTimeout) as exc:
        print(f"[ENV FAIL] {exc}", file=sys.stderr)
        return 2

    checks: List[Tuple[str, bool, str]] = []
    skips: List[str] = []
    exit_code: Optional[int] = None

    try:
        for p in PERMS:
            try:
                r = sh(serial, ["pm", "revoke", PKG, p], timeout)
            except AdbTimeout as exc:
                skips.append(f"revoke {p}: {exc}")
                continue
            if r.returncode != 0:
                skips.append(f"revoke {p}: {render(r)[:200] or '失败'}")
        # 确认至少一项确实被撤销
        now = {
            p: parse_granted_state(render(sh(serial, ["dumpsys", "package", PKG], timeout)), p)
            for p in PERMS
        }
        revoked = [p for p in PERMS if original[p] is True and now[p] is False]
        if not revoked:
            print("[SKIP] 没有可撤销的已授权存储权限，拒绝场景未验证（按 ENV 返回 2）")
            exit_code = 2
        else:
            print("[权限] 已撤销:", revoked)
            force_stop = sh(serial, ["am", "force-stop", PKG], timeout)
            if force_stop.returncode != 0:
                print("[警告] force-stop 失败:", render(force_stop)[:200])
            start = sh(
                serial,
                ["am", "start", "-W", "-n", component],
                timeout,
            )
            start_out = start.stdout or ""
            status_match = re.search(r"(?m)^\s*Status:\s*(\S+)", start_out)
            activity_match = re.search(r"(?m)^\s*Activity:\s*(\S+)", start_out)
            started_component = canonical_component(activity_match.group(1)) if activity_match else None
            start_ok = (
                start.returncode == 0
                and status_match is not None
                and status_match.group(1) == "ok"
                and started_component == component
                and "Error" not in start_out
            )
            checks.append(
                (
                    "启动命令成功且启动的是已解析 Activity",
                    start_ok,
                    f"rc={start.returncode}, status={status_match.group(1) if status_match else '?'}, "
                    f"activity={started_component or '?'}, expected={component}",
                )
            )
            # 轮询等待进程存活 + 精确组件 RESUMED（最多 10s 或 --timeout 更小者）。
            deadline = time.monotonic() + min(10.0, timeout)
            pids: List[int] = []
            evidence = ""
            while True:
                pids = parse_pids(render(sh(serial, ["pidof", PKG], timeout)))
                if pids:
                    dump = render(sh(serial, ["dumpsys", "activity", "activities"], timeout))
                    evidence = resumed_evidence(dump, component)
                    if evidence:
                        break
                if time.monotonic() >= deadline:
                    break
                time.sleep(min(POLL_SECONDS, max(0.0, deadline - time.monotonic())))
            checks.append(("进程存活", bool(pids), f"pids={pids}" if pids else "无 pid"))
            checks.append(
                (
                    "Activity RESUMED（精确组件匹配）",
                    bool(evidence),
                    evidence if evidence else f"未看到 {component} 的 RESUMED 证据",
                )
            )
            log = adb_run(["-s", serial, "logcat", "-d", "-v", "brief"], timeout).stdout or ""
            ok, detail = scan_lines(log, "崩溃扫描", CRASH_PATTERNS)
            checks.append(("无崩溃/ANR（FATAL EXCEPTION / Fatal signal / ANR）", ok, detail))
            ok, detail = scan_lines(log, "QML 警告扫描", QML_WARNING_PATTERNS)
            checks.append(("无 QML 警告", ok, detail))
    except AdbTimeout as exc:
        checks.append(("运行时 adb 命令未超时", False, str(exc)))
    except EnvProblem as exc:
        print(f"[ENV FAIL] {exc}", file=sys.stderr)
        exit_code = 2
    finally:
        # 恢复原始权限状态（grant/revoke），再停止应用；清理失败只告警。
        for p, was in original.items():
            try:
                if was:
                    sh(serial, ["pm", "grant", PKG, p], timeout)
                else:
                    sh(serial, ["pm", "revoke", PKG, p], timeout)
            except (EnvProblem, AdbTimeout) as exc:
                print(f"[清理] 警告：恢复 {p} 失败：{exc}", file=sys.stderr)
        try:
            sh(serial, ["am", "force-stop", PKG], timeout)
        except (EnvProblem, AdbTimeout) as exc:
            print(f"[清理] 警告：force-stop 失败：{exc}", file=sys.stderr)

    if exit_code is not None:
        return exit_code

    ok = all(c for _, c, _ in checks) and bool(checks)
    for name, c, actual in checks:
        print(("PASS" if c else "FAIL"), "|", name, "|", str(actual).splitlines()[:1])
    for s in skips:
        print("SKIP |", s)
    print("RESULT:", "PASS" if ok else "FAIL", f"checks={len(checks)} skips={len(skips)}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
