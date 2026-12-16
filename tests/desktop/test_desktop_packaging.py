#!/usr/bin/env python3
"""Desktop packaging gate: PE arch/imports, deployed dist key files, startup smoke,
and Authenticode signature verdict that actually affects the exit code.

改造点（B-07 / E-09）：
  * 默认路径不再相对 CWD：由脚本位置推导仓库根，默认 exe=build/jmcomic_qml.exe，
    默认 dist=dist/JMComic-qt-win64（与 tools/package_windows.ps1 的 OutDir 一致）；
    支持 --exe / --dist / --qt 显式覆盖；
  * Qt / MinGW 位置参数化：--qt > QTDIR/QT_DIR > 探测 C:/Qt/*/{mingw_64,msvc2022_64}/bin
    与 C:/Qt/Tools/mingw*_64/bin；缺 Qt 运行时记为 ENV（退出码 3），不是假 PASS；
  * 签名不再只 print：用 PowerShell Get-AuthenticodeSignature 解析 Status，
    Valid -> PASS；NotSigned -> FAIL（除非显式 --allow-unsigned，此时记 SKIP）；
    PowerShell 不可用/输出无法解析 -> ENV（退出码 3）；
  * 校验 dist 部署目录的关键文件与 sr_models 完整性（对照 sr_engine.cpp 模型目录），
    并用最小 PATH 对 dist 里的 exe 做带超时的启动冒烟（--regress-suite startup-home，
    隔离配置、离线、不触外网）；冒烟失败计 FAIL；dist 缺失计 ENV（退出码 2）。

退出码：0 全部通过；1 任一 check 失败；2 缺少打包产物（exe/dist）；
        3 工具链/校验环境缺失（Qt 运行时、PowerShell 签名校验等）。
"""
from __future__ import annotations

import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_EXE = ROOT / "cpp/shell/qmlui/build/jmcomic_qml.exe"
DEFAULT_DIST = ROOT / "dist/JMComic-qt-win64"

SYSTEM = {
    "kernel32.dll", "user32.dll", "gdi32.dll", "advapi32.dll", "shell32.dll",
    "ole32.dll", "oleaut32.dll", "uuid.dll", "comdlg32.dll", "ws2_32.dll",
    "mpr.dll", "userenv.dll", "winmm.dll", "version.dll", "netapi32.dll",
    "authz.dll", "ntdll.dll", "msvcrt.dll", "d3d11.dll", "dxgi.dll",
    "d3d12.dll", "dxguid.dll", "shcore.dll", "dwmapi.dll", "uxtheme.dll",
    "imm32.dll", "wtsapi32.dll", "crypt32.dll", "bcrypt.dll", "secur32.dll",
    "iphlpapi.dll", "dnsapi.dll", "setupapi.dll", "cfgmgr32.dll", "propsys.dll",
    "dcomp.dll", "psapi.dll", "powrprof.dll", "dbghelp.dll", "winhttp.dll",
    "wintrust.dll", "ncrypt.dll", "pdh.dll",
}
MINGW_DLLS = {"libstdc++-6.dll", "libgcc_s_seh-1.dll", "libwinpthread-1.dll"}

DIST_KEY_FILES = [
    "jmcomic_qml.exe",
    "Qt6Core.dll",
    "Qt6Gui.dll",
    "Qt6Network.dll",
    "Qt6Quick.dll",
    "Qt6QuickControls2.dll",
    "platforms/qwindows.dll",
    "qml/QtQuick/Controls/qtquickcontrols2plugin.dll",
    "libssl-4-x64.dll",
    "libcrypto-4-x64.dll",
    "onnxruntime.dll",
]


def pe_info(path: Path):
    b = path.read_bytes()
    if len(b) < 0x40 or b[:2] != b"MZ":
        raise ValueError("missing MZ header")
    e = struct.unpack_from("<I", b, 0x3C)[0]
    if b[e:e + 4] != b"PE\0\0":
        raise ValueError("missing PE signature")
    machine = struct.unpack_from("<H", b, e + 4)[0]
    opt = e + 24
    magic = struct.unpack_from("<H", b, opt)[0]
    dd = opt + (112 if magic == 0x20B else 96)
    irva, _isz = struct.unpack_from("<II", b, dd + 8)
    n = struct.unpack_from("<H", b, e + 6)[0]
    o = struct.unpack_from("<H", b, e + 20)[0]
    base = e + 24 + o
    secs = []
    for i in range(n):
        s = base + 40 * i
        va = struct.unpack_from("<I", b, s + 12)[0]
        vs = struct.unpack_from("<I", b, s + 8)[0]
        ra = struct.unpack_from("<I", b, s + 20)[0]
        sz = struct.unpack_from("<I", b, s + 16)[0]
        secs.append((va, max(vs, sz), ra))

    def off(rva):
        for va, sz, ra in secs:
            if va <= rva < va + sz:
                return ra + (rva - va)
        return None

    imps = []
    oo = off(irva)
    if oo:
        while True:
            d = b[oo:oo + 20]
            if len(d) < 20:
                break
            f = struct.unpack("<IIIII", d)
            if f[3] == 0:
                break
            no = off(f[3])
            if no is None:
                break
            end = b.index(b"\0", no)
            imps.append(b[no:end].decode("ascii", "replace"))
            oo += 20
    return machine, imps


def discover_mingw():
    base = Path("C:/Qt")
    mingw_candidates = []
    if os.environ.get("MINGW_BIN"):
        mingw_candidates.append(Path(os.environ["MINGW_BIN"]))
    if base.is_dir():
        for tool in sorted(base.glob("Tools/mingw*_64/bin"), reverse=True):
            mingw_candidates.append(tool)
    for d in os.environ.get("PATH", "").split(os.pathsep):
        if d and (Path(d) / "libstdc++-6.dll").is_file():
            mingw_candidates.append(Path(d))
            break
    for cand in mingw_candidates:
        try:
            if cand.is_dir() and (cand / "libstdc++-6.dll").is_file():
                return cand.resolve()
        except OSError:
            continue
    return None


def discover_qt(explicit_qt: str | None):
    """Return (qt_bin: Path|None, mingw_bin: Path|None, source_desc)."""
    if explicit_qt:
        p = Path(explicit_qt)
        for cand in (p / "bin", p):
            try:
                if cand.is_dir() and (cand / "Qt6Core.dll").is_file():
                    return cand.resolve(), discover_mingw(), f"--qt {p}"
            except OSError:
                continue
        return None, None, f"--qt invalid (no bin/Qt6Core.dll): {explicit_qt}"
    qt_candidates = []
    for env_name in ("QTDIR", "QT_DIR", "QT_ROOT"):
        val = os.environ.get(env_name)
        if val:
            p = Path(val)
            qt_candidates += [(p / "bin", env_name), (p, env_name)]
    base = Path("C:/Qt")
    if base.is_dir():
        for kit in sorted(base.glob("*/mingw_64/bin"), reverse=True) + \
                sorted(base.glob("*/msvc2022_64/bin"), reverse=True):
            qt_candidates.append((kit, "probe C:/Qt"))
    for cand, src in qt_candidates:
        try:
            if cand.is_dir() and (cand / "Qt6Core.dll").is_file():
                return cand.resolve(), discover_mingw(), src
        except OSError:
            continue
    return None, discover_mingw(), "not found"


def is_system_dll(name: str) -> bool:
    low = name.lower()
    return low in SYSTEM or low.startswith(("api-ms-win-", "ext-ms-"))


def missing_imports(imps, search_dirs):
    missing = []
    for d in imps:
        if is_system_dll(d):
            continue
        if not any((p / d).is_file() for p in search_dirs if p is not None):
            missing.append(d)
    return missing


def authenticode_status(exe: Path):
    """Return (status: str|None, detail). None means validator unavailable."""
    ps = shutil.which("powershell") or shutil.which("pwsh")
    if not ps:
        return None, "PowerShell not found in PATH (needed for Get-AuthenticodeSignature)"
    esc = str(exe).replace("'", "''")
    cmd = [ps, "-NoProfile", "-NonInteractive", "-Command",
           "$ErrorActionPreference='Stop'; "
           f"(Get-AuthenticodeSignature -LiteralPath '{esc}').Status.ToString()"]
    creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0) if os.name == "nt" else 0
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=30,
                           creationflags=creationflags)
    except subprocess.TimeoutExpired:
        return None, "powershell Get-AuthenticodeSignature timeout (30s)"
    except OSError as exc:
        return None, f"powershell invocation failed: {exc}"
    out_lines = [l.strip() for l in (r.stdout or "").splitlines() if l.strip()]
    status = out_lines[-1] if out_lines else ""
    if r.returncode != 0 or not status or "error" in status.lower() or "exception" in status.lower():
        err = " ".join((r.stderr or "").split())[:200]
        return None, f"rc={r.returncode} stdout={status!r} stderr={err!r}"
    return status, f"Status={status}"


def sanitize_ascii(s: str) -> str:
    return "".join(ch if 32 <= ord(ch) < 127 else "?" for ch in s)


def discover_sr_catalog():
    """Extract SR model catalog names from cpp/shell/sr_engine.cpp."""
    src = ROOT / "cpp/shell/sr_engine.cpp"
    if not src.is_file():
        return []
    text = src.read_text(encoding="utf-8", errors="replace")
    return sorted(set(re.findall(r'"([A-Za-z0-9_.]+\.onnx)"', text)))


def run_startup_smoke(dist_exe: Path, timeout: float):
    env = os.environ.copy()
    # 最小 PATH：证明部署目录自带 Qt/MinGW 运行时，不依赖开发机环境
    env["PATH"] = r"C:\Windows\System32;C:\Windows"
    for key in ("JM_UI_CONFIG", "JM_DATA_DIR", "JM_CACHE_DIR", "JM_REPO_ROOT"):
        env.pop(key, None)
    creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0) if os.name == "nt" else 0
    try:
        proc = subprocess.run(
            [str(dist_exe), "--regress-suite", "startup-home"],
            cwd=str(dist_exe.parent), env=env, capture_output=True,
            timeout=timeout, creationflags=creationflags)
    except subprocess.TimeoutExpired:
        return False, f"exe={dist_exe}; timeout after {timeout:.0f}s"
    except OSError as exc:
        return False, f"exe={dist_exe}; launch failed: {exc}"
    out = (proc.stdout or b"").decode("utf-8", errors="replace") + "\n" + \
          (proc.stderr or b"").decode("utf-8", errors="replace")
    m = re.search(r"PASS\s+(\d+)\s*/\s*FAIL\s+(\d+)\s*/\s*SKIP\s+(\d+)", out)
    passes = int(m.group(1)) if m else 0
    fails = int(m.group(2)) if m else -1
    ok = proc.returncode == 0 and m is not None and fails == 0 and passes > 0
    detail = (f"exe={dist_exe}; exit={proc.returncode}; "
              f"summary={m.group(0) if m else 'missing'}")
    if not ok:
        tail = sanitize_ascii(" ".join(out[-400:].split()))
        detail += f"; tail={tail}"
    return ok, detail


class Gate:
    def __init__(self):
        self.passes = 0
        self.failures = 0
        self.envs = 0
        self.skips = 0
        self.env_artifact = False
        self.env_tooling = False

    def emit(self, ok, name, evidence, note=""):
        if ok:
            self.passes += 1
        else:
            self.failures += 1
        ev = "; ".join(evidence) if evidence else "no hit"
        suffix = f" | {note}" if note else ""
        print(f"{'PASS' if ok else 'FAIL'} | {name} | {ev}{suffix}")

    def env(self, name, detail, artifact=False):
        self.envs += 1
        if artifact:
            self.env_artifact = True
        else:
            self.env_tooling = True
        print(f"ENV | {name} | {detail}")

    def skip(self, name, detail):
        self.skips += 1
        print(f"SKIP | {name} | {detail}")


def check_signature(gate: Gate, exe: Path, label: str, allow_unsigned: bool):
    status, detail = authenticode_status(exe)
    if status is None:
        gate.env(f"Authenticode signature ({label})", f"{exe}; {detail}")
        return
    low = status.lower()
    if low == "valid":
        gate.emit(True, f"Authenticode signature ({label})", [f"{exe}", detail])
    elif low == "notsigned" and allow_unsigned:
        gate.skip(f"Authenticode signature ({label})",
                  f"NotSigned allowed by --allow-unsigned; exe={exe}")
    else:
        gate.emit(False, f"Authenticode signature ({label})", [f"{exe}", detail],
                  "NotSigned/invalid 不予通过；本地开发构建请显式传 --allow-unsigned")


def check_pe_and_imports(gate: Gate, exe: Path, label: str, search_dirs,
                         qt_bin, mingw_bin, context_note=""):
    try:
        machine, imps = pe_info(exe)
    except Exception as exc:
        gate.emit(False, f"PE parse ({label})", [f"{exe}:0 {exc}"])
        return
    gate.emit(machine == 0x8664, f"PE x86-64 ({label})",
              [f"{exe}", hex(machine)], context_note)
    missing = missing_imports(imps, search_dirs)
    dirs_txt = ",".join(str(p) for p in search_dirs if p is not None)
    if not missing:
        gate.emit(True, f"non-system imports resolvable ({label})",
                  [f"{exe}", f"imports={len(imps)} search={dirs_txt}"])
    elif qt_bin is None:
        gate.env(f"non-system imports resolvable ({label})",
                 f"missing={','.join(missing)}; Qt runtime not found "
                 "(use --qt or set QTDIR)")
    elif mingw_bin is None and set(d.lower() for d in missing) <= MINGW_DLLS:
        gate.env(f"non-system imports resolvable ({label})",
                 f"missing={','.join(missing)}; MinGW runtime not found")
    else:
        gate.emit(False, f"non-system imports resolvable ({label})",
                  [f"{exe}", f"missing={','.join(missing)}", f"search={dirs_txt}"])


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--exe", default=None,
                    help=f"main exe to inspect (default: {DEFAULT_EXE})")
    ap.add_argument("--dist", default=None,
                    help=f"deployment dir to verify (default: {DEFAULT_DIST})")
    ap.add_argument("--qt", default=None,
                    help="Qt kit dir or bin dir (default: QTDIR or probe C:/Qt/*)")
    ap.add_argument("--allow-unsigned", action="store_true",
                    help="explicitly allow NotSigned exe (local dev builds); "
                         "without it NotSigned fails the gate")
    ap.add_argument("--timeout", type=float, default=60.0,
                    help="startup smoke timeout seconds (default 60)")
    args = ap.parse_args(argv)

    if hasattr(sys.stdout, "reconfigure"):
        try:
            sys.stdout.reconfigure(encoding="utf-8", errors="replace")
        except Exception:
            pass

    exe = Path(args.exe).resolve() if args.exe else DEFAULT_EXE
    dist_dir = Path(args.dist).resolve() if args.dist else DEFAULT_DIST
    qt_bin, mingw_bin, qt_src = discover_qt(args.qt)
    gate = Gate()

    print("Desktop packaging gate (PE/imports + dist deployment + startup smoke + signature)")
    print(f"ROOT: {ROOT}")
    print(f"EXE: {exe}")
    print(f"DIST: {dist_dir}")
    print(f"QT: {qt_bin if qt_bin else 'not found'} (source={qt_src or 'none'})"
          + (f" MINGW: {mingw_bin}" if mingw_bin else " MINGW: not found"))

    if qt_bin is None:
        gate.env("Qt runtime location",
                 "not found via --qt / QTDIR / C:/Qt/*/{mingw_64,msvc2022_64}/bin; "
                 "imports check cannot be completed")

    # ---- exe checks ----
    if not exe.is_file():
        gate.env("exe present", f"missing: {exe}", artifact=True)
    else:
        # 仅按真实加载路径搜索：exe 同目录 + Qt/MinGW 运行时目录（不含 dist，
        # 避免把别的部署目录里的 DLL 误算成 build exe 可解析）
        search = [exe.parent, qt_bin, mingw_bin]
        check_pe_and_imports(gate, exe, "exe", search, qt_bin, mingw_bin)
        check_signature(gate, exe, "exe", args.allow_unsigned)

    # ---- dist deployment checks ----
    if not dist_dir.is_dir():
        gate.env("dist deployment directory",
                 f"missing or not a directory: {dist_dir} "
                 "(packaged dir expected from tools/package_windows.ps1; use --dist)",
                 artifact=True)
    else:
        missing = []
        present = 0
        for rel in DIST_KEY_FILES:
            p = dist_dir / rel
            if p.is_file() and p.stat().st_size > 0:
                present += 1
            else:
                missing.append(rel)
        gate.emit(not missing, "dist key files",
                  [f"{dist_dir}", f"present={present}/{len(DIST_KEY_FILES)}",
                   f"missing={','.join(missing) if missing else 'none'}"])

        catalog = discover_sr_catalog()
        model_dir = dist_dir / "sr_models"
        packaged = {p.name for p in model_dir.glob("*.onnx")} if model_dir.is_dir() else set()
        if catalog:
            missing_models = sorted(set(catalog) - packaged)
            extra_models = sorted(packaged - set(catalog))
            gate.emit(not missing_models, "dist sr_models complete",
                      [f"{dist_dir / 'sr_models'}", f"catalog={len(catalog)} "
                       f"packaged={len(packaged)}",
                       f"missing={','.join(missing_models[:5]) if missing_models else 'none'}"
                       + (f" extra={','.join(extra_models[:3])}" if extra_models else "")])
        else:
            gate.emit(len(packaged) > 0, "dist sr_models present",
                      [f"{dist_dir / 'sr_models'}", f"packaged={len(packaged)}"])

        dist_exe = dist_dir / "jmcomic_qml.exe"
        if dist_exe.is_file():
            check_pe_and_imports(gate, dist_exe, "dist exe", [dist_dir],
                                 qt_bin, mingw_bin,
                                 context_note="self-contained search=[dist]")
            if dist_exe.resolve() != exe.resolve():
                check_signature(gate, dist_exe, "dist exe", args.allow_unsigned)
            ok, detail = run_startup_smoke(dist_exe, args.timeout)
            gate.emit(ok, "startup smoke (dist exe, minimal PATH, isolated)",
                      [detail], "--regress-suite startup-home; offline")
        else:
            gate.emit(False, "startup smoke (dist exe, minimal PATH, isolated)",
                      [f"{dist_exe}:0 missing"])

    total = gate.passes + gate.failures
    print(f"SUMMARY: checks={total} pass={gate.passes} fail={gate.failures} "
          f"env={gate.envs} skip={gate.skips}")
    if gate.failures:
        print("RESULT: FAIL")
        return 1
    if gate.env_artifact:
        print("RESULT: ENV (missing artifacts)")
        return 2
    if gate.env_tooling:
        print("RESULT: ENV (missing toolchain/validator)")
        return 3
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
