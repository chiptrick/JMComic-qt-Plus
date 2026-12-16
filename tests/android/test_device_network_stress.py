#!/usr/bin/env python3
"""Android 降级网络 + 并发启动 + 低存储广播门禁（仅模拟器 / 可丢弃设备）。

边界：--regress 内部仍会阻断应用网络；本脚本验证的是系统网络降级下的启动/回归，
以及并发 am start 与 DEVICE_STORAGE_LOW 广播下的稳定性，不验证真实请求超时。

退出码：
  0  全部检查通过
  1  断言失败（网络降级未生效 / 回归失败 / 进程/Activity 异常 / 广播失败 / 恢复失败等）
  2  环境/前置条件不满足（adb 不可用、设备不在线、入口解析失败、设备不是模拟器、
     不支持 adb emu / 控制台命令失败——网络条件劣化一步归类 ENV，不再误报 FAIL）

恢复范围（trap / 恢复机制，P2-39）：
  - 恢复内容：`adb emu network delay none`、`adb emu network speed full`、
    广播 `DEVICE_STORAGE_OK`、`am force-stop org.jmcomic.ui`；并用
    `adb emu network status` 校验 minimum latency 回到 0。
  - 降级前把 pending 状态写入 tests/android/_artifacts/network_stress_pending_<serial>.json。
    正常退出走 finally；atexit 与 SIGINT/SIGTERM/SIGHUP/SIGBREAK 信号处理器也会恢复；
    SIGKILL 无法被捕获，靠 pending 状态文件兜底：下次运行开始时检测到残留状态会先恢复，
    或随时执行 `--restore-only [--serial X]` 单独恢复并清理状态文件（省略 --serial 时
    恢复所有存在的 pending 状态）。
  - 本脚本只改模拟器控制台的网络延迟/速度与存储广播，不改 Wi-Fi / 飞行模式等设备设置。
"""
from __future__ import annotations

import argparse
import atexit
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path
from typing import Dict, List, Optional, Sequence, Tuple

PKG = "org.jmcomic.ui"
EXTRA_KEY = "jm.args"
REGRESS_EXTRA = "--regress"
SUMMARY_RE = re.compile(r"PASS (\d+) / FAIL (\d+) / SKIP (\d+)")
LATENCY_RE = re.compile(r"minimum latency:\s*(\d+)")

HERE = Path(__file__).resolve().parent
STATE_DIR = HERE / "_artifacts"
STATE_FILE = STATE_DIR / "network_stress_pending.json"  # 兼容旧版单文件状态

EMU_PROPS = ("ro.kernel.qemu", "ro.boot.qemu", "ro.hardware")

CRASH_PATTERNS = (
    ("FATAL EXCEPTION", re.compile(r"FATAL EXCEPTION")),
    # native crash：只统计应用进程的 tombstone 行。16KB 页镜像上模拟器的 HAL
    # （android.hardwar）自己会 SIGABRT，与产品无关（见 avd_cases.md §3）。
    ("native Fatal signal", re.compile(
        r"Fatal signal.*\((?:org\.jmcomic\.ui|jmcomic)\)")),
    ("ANR（ANR in）", re.compile(r"\bANR in\s+")),
    ("ANR（Application Not Responding）", re.compile(r"Application Not Responding")),
)

ADB = "adb"


class EnvProblem(RuntimeError):
    """环境/前置条件不满足（含模拟器控制台 adb emu 不可用）：exit 2。"""


class CommandError(RuntimeError):
    """普通 adb 命令失败或超时：按检查失败（exit 1）处理。"""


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


def run_cmd(cmd: Sequence[str], timeout: float) -> subprocess.CompletedProcess:
    try:
        return subprocess.run(
            [str(x) for x in cmd],
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
            check=False,
        )
    except subprocess.TimeoutExpired as exc:
        raise CommandError(f"命令超时（{timeout:g}s）：{' '.join(map(str, cmd))}") from exc
    except OSError as exc:
        raise EnvProblem(f"命令无法执行：{exc}") from exc


def adb(serial: str, *args: str, timeout: float = 60.0) -> subprocess.CompletedProcess:
    return run_cmd([ADB, "-s", serial, *args], timeout)


def emu(serial: str, *args: str, timeout: float = 30.0) -> str:
    """执行 adb emu 控制台命令；失败/不支持归类为 ENV（exit 2）。"""
    try:
        proc = adb(serial, "emu", *args, timeout=timeout)
    except CommandError as exc:
        raise EnvProblem(f"adb emu {' '.join(args)} 超时：{exc}") from exc
    out = (proc.stdout or "").strip()
    lowered = out.lower()
    ok = (
        proc.returncode == 0
        and not lowered.startswith("ko:")
        and not lowered.startswith("error")
        and "unknown command" not in lowered
        and "not implemented" not in lowered
    )
    if not ok:
        raise EnvProblem(
            f"adb emu {' '.join(args)} 失败（rc={proc.returncode}）：{out[:300] or '(空输出)'}"
        )
    return out


def ensure_root_for_broadcast(serial: str) -> Tuple[bool, str]:
    """Android 14+ 上 DEVICE_STORAGE_LOW/OK 是受保护广播，shell(uid 2000) 发送会被拒。
    userdebug 模拟器镜像可 `adb root` 提升 adbd 后发送；生产镜像则该命令不可用。"""
    try:
        out = (adb(serial, "shell", "id", timeout=15).stdout or "").strip()
        if "uid=0" in out:
            return True, "already root"
        proc = adb(serial, "root", timeout=20)
        txt = (proc.stdout or "").strip()
        low = txt.lower()
        if proc.returncode != 0 or "cannot run as root" in low or "production" in low:
            return False, txt or f"rc={proc.returncode}"
        adb(serial, "wait-for-device", timeout=60)
        time.sleep(2)
        out2 = (adb(serial, "shell", "id", timeout=15).stdout or "").strip()
        return ("uid=0" in out2), (txt + " -> " + out2)[:200]
    except (CommandError, EnvProblem) as exc:
        return False, str(exc)


def probe_emulator(serial: str) -> Tuple[bool, Dict[str, str]]:
    props: Dict[str, str] = {}
    for name in EMU_PROPS:
        try:
            out = adb(serial, "shell", "getprop", name, timeout=15)
        except CommandError as exc:
            raise EnvProblem(f"读取 {name} 失败：{exc}") from exc
        props[name] = (out.stdout or "").strip()
    is_emu = (
        props.get("ro.kernel.qemu") == "1"
        or props.get("ro.boot.qemu") == "1"
        or props.get("ro.hardware", "").lower() in ("ranchu", "goldfish")
    )
    return is_emu, props


def parse_pids(output: str) -> List[int]:
    return [int(tok) for tok in output.split() if re.fullmatch(r"\d+", tok)]


def is_resumed(top_dump: str) -> bool:
    """精确判断目标包处于 RESUMED（topResumedActivity/mResumedActivity 行或 ActivityRecord 块）。"""
    line_re = re.compile(r"\b(?:mResumedActivity|topResumedActivity|ResumedActivity)\b")
    for line in top_dump.splitlines():
        if line_re.search(line) and re.search(rf"\b{re.escape(PKG)}/", line):
            return True
    for block in top_dump.split("ActivityRecord{")[1:]:
        if re.search(rf"\b{re.escape(PKG)}/", block) and re.search(
            r"\bstate\s*=\s*RESUMED\b", block
        ):
            return True
    return False


def crash_detail(log_text: str) -> str:
    for label, pattern in CRASH_PATTERNS:
        for line in log_text.splitlines():
            if pattern.search(line):
                return f"{label}: {line.strip()[:200]}"
    return "未发现"


def resolve_component(serial: str) -> str:
    try:
        proc = adb(
            serial,
            "shell",
            "cmd",
            "package",
            "resolve-activity",
            "--brief",
            PKG,
            timeout=20,
        )
    except CommandError as exc:
        raise EnvProblem(f"组件解析命令失败：{exc}") from exc
    lines = [ln.strip() for ln in (proc.stdout or "").splitlines() if ln.strip()]
    for line in reversed(lines):
        if re.fullmatch(re.escape(PKG) + r"/[A-Za-z0-9_.$]+", line):
            return line
    raise EnvProblem(f"组件解析失败：{(proc.stdout or '').strip()[:300]}")


def state_file_for(serial: str) -> Path:
    safe = re.sub(r"[^A-Za-z0-9_.-]", "_", serial)
    return STATE_DIR / f"network_stress_pending_{safe}.json"


def write_pending_state(serial: str) -> None:
    path = state_file_for(serial)
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(
            json.dumps(
                {
                    "serial": serial,
                    "created_at": time.strftime("%Y-%m-%d %H:%M:%S"),
                    "pending": [
                        "emu network delay none",
                        "emu network speed full",
                        "shell am broadcast -a android.intent.action.DEVICE_STORAGE_OK",
                        f"shell am force-stop {PKG}",
                    ],
                },
                ensure_ascii=False,
                indent=2,
            ),
            encoding="utf-8",
        )
    except OSError as exc:
        print(f"[警告] 无法写入 pending 状态文件 {path}：{exc}", file=sys.stderr)


def _load_state_file(path: Path) -> Optional[dict]:
    if not path.is_file():
        return None
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        print(f"[警告] pending 状态文件不可读（忽略 {path.name}）：{exc}", file=sys.stderr)
        return None


def read_pending_state(serial: str) -> Optional[dict]:
    data = _load_state_file(state_file_for(serial))
    if data:
        return data
    legacy = _load_state_file(STATE_FILE)
    if legacy and legacy.get("serial") == serial:
        return legacy
    return None


def list_pending_states() -> List[Tuple[str, dict]]:
    """列出所有 pending 状态（含旧版单文件）；返回 [(serial, state)]。"""
    found: List[Tuple[str, dict]] = []
    candidates: List[Path] = sorted(STATE_DIR.glob("network_stress_pending_*.json"))
    if STATE_FILE not in candidates:
        candidates.append(STATE_FILE)
    for path in candidates:
        data = _load_state_file(path)
        if not data:
            continue
        serial = str(data.get("serial") or "")
        if serial:
            found.append((serial, data))
    return found


def clear_pending_state(serial: str) -> None:
    paths = [state_file_for(serial)]
    legacy = _load_state_file(STATE_FILE)
    if legacy and legacy.get("serial") == serial:
        paths.append(STATE_FILE)
    for path in paths:
        try:
            if path.exists():
                path.unlink()
        except OSError as exc:
            print(f"[警告] 删除 pending 状态文件失败：{exc}", file=sys.stderr)


def restore_device(serial: str) -> Tuple[bool, str]:
    """恢复模拟器网络 + 存储广播 + 停止应用，并用 network status 校验。"""
    details: List[str] = []
    ok = True
    steps = (
        ("delay none", ("emu", "network", "delay", "none")),
        ("speed full", ("emu", "network", "speed", "full")),
        (
            "DEVICE_STORAGE_OK",
            ("shell", "am", "broadcast", "-a", "android.intent.action.DEVICE_STORAGE_OK"),
        ),
        ("force-stop", ("shell", "am", "force-stop", PKG)),
    )
    for label, args in steps:
        if label == "DEVICE_STORAGE_OK":
            ensure_root_for_broadcast(serial)
        try:
            if args[0] == "emu":
                out = emu(serial, *args[1:])
                details.append(f"{label}=OK")
            else:
                proc = adb(serial, *args, timeout=30)
                passed = proc.returncode == 0 and not re.search(
                    r"(?i)\berror\b", proc.stdout or ""
                )
                details.append(f"{label}=rc{proc.returncode}")
                ok = ok and passed
        except (EnvProblem, CommandError) as exc:
            ok = False
            details.append(f"{label}=FAIL({exc})")
    # 用 network status 校验恢复正常（minimum latency 回到 0）。
    try:
        status = adb(serial, "emu", "network", "status", timeout=30)
        status_out = status.stdout or ""
        match = LATENCY_RE.search(status_out)
        latency_zero = status.returncode == 0 and match is not None and int(match.group(1)) == 0
        if not latency_zero:
            ok = False
        details.append(
            f"status_rc{status.returncode} minLatency="
            f"{match.group(1) if match else '?'}"
        )
    except (EnvProblem, CommandError) as exc:
        ok = False
        details.append(f"status=FAIL({exc})")
    return ok, "; ".join(details)


_restore_done = False


def restore_once(serial: str, *, quiet: bool = False) -> Tuple[bool, str]:
    global _restore_done
    if _restore_done:
        return True, "已恢复（跳过重复恢复）"
    ok, detail = restore_device(serial)
    if ok:
        _restore_done = True
        clear_pending_state(serial)
    if not quiet:
        print(f"[恢复] {'成功' if ok else '失败'}：{detail}", flush=True)
    return ok, detail


def install_restore_hooks(serial: str) -> None:
    atexit.register(lambda: restore_once(serial, quiet=True))

    def _handle(signum, _frame):
        try:
            restore_once(serial)
        finally:
            raise SystemExit(128 + int(signum))

    for name in ("SIGINT", "SIGTERM", "SIGHUP", "SIGBREAK"):
        sig = getattr(signal, name, None)
        if sig is None:
            continue
        try:
            signal.signal(sig, _handle)
        except (ValueError, OSError):
            pass


def run_restore_only(args: argparse.Namespace) -> int:
    pending_all = list_pending_states()
    if args.serial:
        targets = [args.serial]
        if not any(s == args.serial for s, _ in pending_all):
            print(f"[恢复] 未找到 {args.serial} 的 pending 状态，仍按 --serial 执行恢复")
    else:
        targets = [s for s, _ in pending_all]
        if not targets:
            print(
                "[ENV FAIL] --restore-only 需要 --serial，或存在带 serial 的 pending 状态文件",
                file=sys.stderr,
            )
            return 2
    overall = True
    for serial in targets:
        try:
            ok, detail = restore_device(serial)
        except EnvProblem as exc:
            print(f"[ENV FAIL] {exc}", file=sys.stderr)
            return 2
        if ok:
            clear_pending_state(serial)
        overall = overall and ok
        print(f"[恢复] {serial}：{'成功' if ok else '失败'}：{detail}")
    print("RESULT:", "PASS" if overall else "FAIL", "mode=restore-only")
    return 0 if overall else 1


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Android 模拟器网络降级 + 并发启动 + 低存储广播门禁"
    )
    ap.add_argument("--serial", default="", help="adb 序列号（--restore-only 可省略，读取状态文件）")
    ap.add_argument("--timeout", type=int, default=180, help="等待降级网络下回归汇总行的秒数")
    ap.add_argument(
        "--restore-only",
        action="store_true",
        help="只恢复模拟器网络/存储广播并清理 pending 状态，不运行用例（用于 SIGKILL 后恢复）",
    )
    a = ap.parse_args()
    if a.timeout <= 0:
        print("[ENV FAIL] --timeout 必须大于 0", file=sys.stderr)
        return 2

    global ADB
    try:
        ADB = find_adb()
    except EnvProblem as exc:
        print(f"[ENV FAIL] {exc}", file=sys.stderr)
        return 2
    if a.restore_only:
        return run_restore_only(a)

    if not a.serial:
        print("[ENV FAIL] 缺少 --serial", file=sys.stderr)
        return 2
    serial = a.serial

    # 前置检查全部归类 ENV（exit 2）。
    try:
        state_out = adb(serial, "get-state", timeout=15)
        if (state_out.stdout or "").strip() != "device":
            raise EnvProblem(f"设备 {serial} 不在线：{state_out.stdout!r}")
        is_emu, props = probe_emulator(serial)
        if not is_emu:
            raise EnvProblem(
                "设备不是模拟器（ro.kernel.qemu/ro.boot.qemu/ro.hardware 探测："
                f"{props}），adb emu 网络降级不可用；本脚本仅支持模拟器/可丢弃设备"
            )
        component = resolve_component(serial)
        print(f"[设备] {serial}（模拟器，组件 {component}）")
        # 探测 adb emu 控制台是否真的可用（不支持/失败一律归类 ENV exit 2）。
        try:
            emu(serial, "network", "status")
        except EnvProblem as exc:
            raise EnvProblem(f"adb emu 控制台不可用：{exc}") from exc
    except (EnvProblem, CommandError) as exc:
        print(f"[ENV FAIL] {exc}", file=sys.stderr)
        return 2

    checks: List[Tuple[str, bool, str]] = []

    def chk(name: str, cond: bool, actual: object) -> bool:
        ok = bool(cond)
        checks.append((name, ok, str(actual)))
        first = str(actual).splitlines()[0] if str(actual).splitlines() else str(actual)
        print(("PASS" if ok else "FAIL"), "|", name, "|", first[:300])
        return ok

    # 上次被 SIGKILL / 异常终止遗留的降级状态：先恢复，再开始本轮。
    pending = read_pending_state(serial)
    if pending:
        print("[恢复] 检测到上次残留的降级状态，先恢复模拟器网络/广播...")
        ok, detail = restore_device(serial)
        if not ok:
            print(f"[ENV FAIL] 残留降级状态恢复失败：{detail}", file=sys.stderr)
            return 2
        clear_pending_state(serial)
        chk("上次异常退出残留状态已恢复", True, detail)
    other_pending = [s for s, _ in list_pending_states() if s != serial]
    if other_pending:
        print(
            f"[恢复] 注意：还存在其他设备的 pending 状态（{', '.join(other_pending)}），"
            "可分别用 --restore-only --serial <s> 恢复"
        )

    exit_code: Optional[int] = None
    restore_ok = True
    restore_detail = ""

    try:
        write_pending_state(serial)
        install_restore_hooks(serial)

        # 1. 网络降级：延迟 + 低速，跑回归。
        emu(serial, "network", "delay", "gprs")
        emu(serial, "network", "speed", "gsm")
        delay = adb(serial, "emu", "network", "status", timeout=30).stdout or ""
        mlat = LATENCY_RE.search(delay)
        chk(
            "emulator 网络降级已生效（adb emu 命令成功且 min latency > 0）",
            bool(mlat and int(mlat.group(1)) > 0),
            delay.strip(),
        )
        adb(serial, "logcat", "-c", timeout=30)
        adb(serial, "shell", "am", "force-stop", PKG, timeout=30)
        adb(
            serial,
            "shell",
            "am",
            "start",
            "-W",
            "-n",
            component,
            "--es",
            EXTRA_KEY,
            REGRESS_EXTRA,
            timeout=60,
        )
        deadline = time.time() + a.timeout
        text = ""
        while time.time() < deadline:
            text = adb(serial, "logcat", "-d", "-v", "brief", timeout=30).stdout or ""
            if list(SUMMARY_RE.finditer(text)):
                break
            time.sleep(1)
        matches = list(SUMMARY_RE.finditer(text))
        chk(
            "降级网络下回归汇总行存在",
            bool(matches),
            matches[-1].group(0) if matches else "未找到",
        )
        if matches:
            chk("降级网络下 FAIL=0", int(matches[-1].group(2)) == 0, matches[-1].group(0))
            chk("降级网络下 PASS>0", int(matches[-1].group(1)) > 0, matches[-1].group(0))
        crash = crash_detail(text)
        chk("降级网络下无崩溃/ANR", crash == "未发现", crash)
        # 手动恢复网络后继续并发/广播阶段（正常收尾还会再兜底恢复一次）。
        emu(serial, "network", "delay", "none")
        emu(serial, "network", "speed", "full")

        # 2. 并发 am start（8 个同时）。
        adb(serial, "shell", "am", "force-stop", PKG, timeout=30)
        procs = [
            subprocess.Popen(
                [ADB, "-s", serial, "shell", "am", "start", "-n", component],
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                encoding="utf-8",
                errors="replace",
            )
            for _ in range(8)
        ]
        start_results = []
        for proc in procs:
            try:
                out, _ = proc.communicate(timeout=30)
            except subprocess.TimeoutExpired:
                proc.kill()
                out, _ = proc.communicate()
                start_results.append((proc.returncode, "timeout"))
                continue
            start_results.append((proc.returncode, (out or "").strip()))
        concurrent_ok = all(
            rc == 0 and "Error" not in out and "Exception" not in out
            for rc, out in start_results
        )
        chk(
            "8 个并发 am start 命令全部成功（无 Error/Exception）",
            concurrent_ok,
            "; ".join(f"rc={rc}:{out[:80]}" for rc, out in start_results),
        )
        time.sleep(2)
        pid = parse_pids(adb(serial, "shell", "pidof", PKG, timeout=15).stdout or "")
        chk("8 个并发 am start 后进程存活", bool(pid), pid if pid else "无 pid")
        top = adb(serial, "shell", "dumpsys", "activity", "activities", timeout=20).stdout or ""
        resumed = is_resumed(top)
        chk("并发启动后 Activity RESUMED（精确包/组件）", resumed, "RESUMED" if resumed else "未看到 RESUMED")
        log = adb(serial, "logcat", "-d", "-v", "brief", timeout=30).stdout or ""
        crash = crash_detail(log)
        chk("并发启动无崩溃/ANR", crash == "未发现", crash)

        # 3. 低存储广播（真实系统信号，不填满磁盘）。
        # 受保护广播需要 root（userdebug AVD 可用 adb root；失败则按原 shell 尝试并如实记录）。
        root_ok, root_detail = ensure_root_for_broadcast(serial)
        print(f"[设备] 发送受保护广播前 adb root：{'成功' if root_ok else '不可用'}（{root_detail[:160]}）")
        b = adb(
            serial,
            "shell",
            "am",
            "broadcast",
            "-a",
            "android.intent.action.DEVICE_STORAGE_LOW",
            timeout=30,
        )
        b_out = (b.stdout or "").strip()
        b_ok = (
            b.returncode == 0
            and re.search(r"Broadcast completed", b_out) is not None
            and re.search(r"(?i)\berror\b", b_out) is None
        )
        chk(
            "DEVICE_STORAGE_LOW 广播返回值校验（rc=0 且 Broadcast completed）",
            b_ok,
            f"rc={b.returncode}, {b_out[:200]}",
        )
        time.sleep(2)
        pid = parse_pids(adb(serial, "shell", "pidof", PKG, timeout=15).stdout or "")
        chk("DEVICE_STORAGE_LOW 后进程存活", bool(pid), pid if pid else "无 pid")
        top = adb(serial, "shell", "dumpsys", "activity", "activities", timeout=20).stdout or ""
        resumed = is_resumed(top)
        chk(
            "DEVICE_STORAGE_LOW 后 RESUMED（精确包/组件）",
            resumed,
            "RESUMED" if resumed else "未看到 RESUMED",
        )
    except EnvProblem as exc:
        exit_code = 2
        print(f"[ENV FAIL] {exc}", file=sys.stderr)
    except CommandError as exc:
        exit_code = 1
        print(f"[FAIL] adb 命令失败：{exc}", file=sys.stderr)
    except Exception as exc:
        exit_code = 1
        print(f"[FAIL] 未预期错误：{exc}", file=sys.stderr)
    finally:
        # 无论成功失败/异常都恢复网络、广播与进程；pending 只有恢复成功才删除。
        restore_ok, restore_detail = restore_once(serial, quiet=False)

    if exit_code is None:
        chk(
            "清理: 模拟器网络已恢复（delay none / speed full 且 network status min latency=0）",
            restore_ok,
            restore_detail,
        )
        all_ok = bool(checks) and all(cond for _, cond, _ in checks)
        print("RESULT:", "PASS" if all_ok else "FAIL", f"checks={len(checks)}")
        return 0 if all_ok else 1

    print("RESULT:", "ENV" if exit_code == 2 else "FAIL", f"checks={len(checks)}")
    return exit_code


if __name__ == "__main__":
    sys.exit(main())
