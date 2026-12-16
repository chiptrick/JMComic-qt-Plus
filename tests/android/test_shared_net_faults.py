#!/usr/bin/env python3
"""构建并运行与 Android 共用的 net_client 故障注入宿主测试。

覆盖：慢速滴灌/背压、DNS 失败、TLS 握手失败、32 并发单通道背压（以及 D-05 的
重定向/chunked/代理路由/TLS/HTTPS 故障矩阵）。
真实依赖：本地 QTcpServer + 真实 net_client.cpp；不访问外网。

退出码：
  0  构建成功且断言全部通过（FAIL=0、SKIP=0、关键断言行齐全、输出与摘要一致）
  1  测试断言失败（FAIL>0 / 缺少汇总行或关键断言 / 输出计数与摘要不一致 / 运行崩溃或超时）
  2  环境不满足（Qt / CMake / Ninja / 编译器缺失、构建失败、测试因环境缺失产生 SKIP）

跨平台（P2-33）：不再硬编码 Windows Qt 路径，按参数 > 环境变量 > 平台默认探测：
  --qt-prefix / JM_QT_PREFIX / CMAKE_PREFIX_PATH
  --cmake / JM_CMAKE         --ninja / JM_NINJA
  --c-compiler / JM_C_COMPILER    --cxx-compiler / JM_CXX_COMPILER
  --build-dir / JM_HOST_TEST_BUILD_DIR（默认 build-win / build-linux）
Windows 默认探测 C:/Qt/6.*/mingw*_64、C:/Qt/Tools/{CMake_*,Ninja,mingw*_64}；
Linux 默认用 PATH 中的 cmake/ninja（Qt 前缀可选，由 CMake 自行查找）。
"""
from __future__ import annotations

import argparse
import glob
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Dict, List, Optional, Sequence, Tuple

REPO = Path(__file__).resolve().parents[2]
HOST_DIR = REPO / "cpp" / "shell" / "host_tests"

MIN_EXPECTED_PASS = 12
# 关键行为断言行必须真的以 [PASS] 出现（防止 0 断言/套件被跳过仍绿）。
REQUIRED_PASS_MARKERS: Tuple[str, ...] = (
    "GET 200 + body",
    "慢响应 -> TimeOut",
    "慢速滴灌",
    "DNS 失败",
    "TLS 握手失败",
    "32 并发仅接受 1 个",
)

SUMMARY_PRIMARY_RE = re.compile(r"PASS (\d+) / FAIL (\d+) / SKIP (\d+)")
SUMMARY_FALLBACK_RE = re.compile(r"(\d+) passed, (\d+) failed(?:, (\d+) skipped)?")
BUILD_CONFIG_TIMEOUT = 300
BUILD_TIMEOUT = 900
RUN_TIMEOUT = 180


class EnvProblem(RuntimeError):
    """构建/依赖环境不满足：exit 2。"""


def _natural_key(text: str) -> List[int]:
    return [int(part) for part in re.findall(r"\d+", text)]


def _pick_latest(
    patterns: Sequence[str],
    file_name: Optional[str] = None,
    *,
    want_dir: bool = False,
) -> Optional[str]:
    candidates: List[str] = []
    for pattern in patterns:
        for hit in glob.glob(pattern):
            path = Path(hit)
            if file_name is not None:
                path = path / file_name
                exists = path.is_file()
            elif want_dir:
                exists = path.is_dir()
            else:
                exists = path.is_file()
            if exists:
                candidates.append(str(path))
    if not candidates:
        return None
    return max(candidates, key=lambda p: _natural_key(str(p).replace("\\", "/")))


def _env_first(*names: str) -> str:
    for name in names:
        value = os.environ.get(name, "").strip()
        if value:
            return value
    return ""


def detect_toolchain(args: argparse.Namespace) -> Dict[str, object]:
    """按参数 > 环境变量 > 平台默认探测构建工具；缺依赖抛 EnvProblem。"""
    env = os.environ.copy()
    qt_prefix = (
        args.qt_prefix
        or _env_first("JM_QT_PREFIX")
        or _env_first("CMAKE_PREFIX_PATH")
    )
    cmake = args.cmake or _env_first("JM_CMAKE")
    ninja = args.ninja or _env_first("JM_NINJA")
    cc = args.c_compiler or _env_first("JM_C_COMPILER")
    cxx = args.cxx_compiler or _env_first("JM_CXX_COMPILER")
    extra_path: List[str] = []

    if os.name == "nt":
        if not qt_prefix:
            found = _pick_latest(["C:/Qt/6.*/mingw*_64"], want_dir=True)
            if found:
                qt_prefix = found.replace("\\", "/")
        if not cmake:
            cmake = _pick_latest(["C:/Qt/Tools/CMake_*/bin"], "cmake.exe") or shutil.which("cmake") or ""
        if not ninja:
            ninja = _pick_latest(["C:/Qt/Tools/Ninja"], "ninja.exe") or shutil.which("ninja") or ""
        if not cc:
            cc = _pick_latest(["C:/Qt/Tools/mingw*_64/bin"], "gcc.exe") or ""
        if not cxx:
            cxx = _pick_latest(["C:/Qt/Tools/mingw*_64/bin"], "g++.exe") or ""
        missing = []
        if not qt_prefix or not Path(qt_prefix).is_dir():
            missing.append("Qt 前缀（--qt-prefix / JM_QT_PREFIX / CMAKE_PREFIX_PATH / C:/Qt/6.*/mingw*_64）")
        if not cmake or not Path(cmake).is_file():
            missing.append("cmake（--cmake / JM_CMAKE / C:/Qt/Tools/CMake_*/bin/cmake.exe / PATH）")
        if not ninja or not Path(ninja).is_file():
            missing.append("ninja（--ninja / JM_NINJA / C:/Qt/Tools/Ninja/ninja.exe / PATH）")
        if not cc or not Path(cc).is_file():
            missing.append("gcc（--c-compiler / JM_C_COMPILER / C:/Qt/Tools/mingw*_64/bin/gcc.exe）")
        if not cxx or not Path(cxx).is_file():
            missing.append("g++（--cxx-compiler / JM_CXX_COMPILER / C:/Qt/Tools/mingw*_64/bin/g++.exe）")
        if missing:
            raise EnvProblem("缺少 Windows 构建依赖：" + "；".join(missing))
        extra_path.extend(
            [
                str(Path(str(qt_prefix)) / "bin"),
                str(Path(str(cc)).parent),
            ]
        )
    else:
        cmake = cmake or shutil.which("cmake") or ""
        ninja = ninja or shutil.which("ninja") or ""
        if not cmake:
            raise EnvProblem("缺少 cmake（--cmake / JM_CMAKE / PATH）")
        if not ninja:
            raise EnvProblem("缺少 ninja（--ninja / JM_NINJA / PATH）")
        if qt_prefix:
            extra_path.append(str(Path(qt_prefix) / "bin"))
        if cc and not Path(cc).is_file():
            cc = shutil.which(cc) or cc
        if cxx and not Path(cxx).is_file():
            cxx = shutil.which(cxx) or cxx

    if extra_path:
        env["PATH"] = os.pathsep.join(extra_path) + os.pathsep + env.get("PATH", "")
    return {
        "env": env,
        "qt_prefix": qt_prefix,
        "cmake": str(cmake),
        "ninja": str(ninja),
        "cc": str(cc) if cc else "",
        "cxx": str(cxx) if cxx else "",
    }


def run_step(
    cmd: Sequence[str],
    env: Dict[str, str],
    timeout: float,
    desc: str,
) -> subprocess.CompletedProcess:
    try:
        return subprocess.run(
            [str(x) for x in cmd],
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
            check=False,
        )
    except subprocess.TimeoutExpired as exc:
        raise EnvProblem(f"{desc} 超时（{timeout:g}s）") from exc
    except OSError as exc:
        raise EnvProblem(f"{desc} 无法执行：{exc}") from exc


def build_project(tools: Dict[str, object], build_dir: Path) -> None:
    env = tools["env"]
    cfg: List[str] = [
        str(tools["cmake"]),
        "-S",
        str(HOST_DIR),
        "-B",
        str(build_dir),
        "-G",
        "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
    ]
    if tools["qt_prefix"]:
        cfg.append(f"-DCMAKE_PREFIX_PATH={tools['qt_prefix']}")
    if tools["cc"]:
        cfg.append(f"-DCMAKE_C_COMPILER={tools['cc']}")
    if tools["cxx"]:
        cfg.append(f"-DCMAKE_CXX_COMPILER={tools['cxx']}")
    if tools["ninja"]:
        cfg.append(f"-DCMAKE_MAKE_PROGRAM={tools['ninja']}")

    for desc, cmd, timeout in (
        ("cmake 配置", cfg, BUILD_CONFIG_TIMEOUT),
        ("ninja 构建 host_test_net_client", [str(tools["ninja"]), "-C", str(build_dir), "host_test_net_client"], BUILD_TIMEOUT),
    ):
        proc = run_step(cmd, env, timeout, desc)
        if proc.returncode != 0:
            print((proc.stdout or "")[-2000:])
            raise EnvProblem(f"{desc}失败（rc={proc.returncode}）")


def parse_summary(output: str) -> Optional[Tuple[int, int, int]]:
    primary = list(SUMMARY_PRIMARY_RE.finditer(output))
    if primary:
        match = primary[-1]
        return int(match.group(1)), int(match.group(2)), int(match.group(3))
    fallback = list(SUMMARY_FALLBACK_RE.finditer(output))
    if fallback:
        match = fallback[-1]
        return (
            int(match.group(1)),
            int(match.group(2)),
            int(match.group(3) or 0),
        )
    return None


def evaluate_run(output: str, returncode: int) -> Tuple[int, List[str]]:
    """按输出与退出码判定：(退出码, 失败原因列表)。"""
    errors: List[str] = []
    summary = parse_summary(output)
    if summary is None:
        return 1, ["未找到断言汇总行（N passed, M failed 或 PASS N / FAIL N / SKIP N）"]
    pass_n, fail_n, skip_n = summary

    lines = [line.strip() for line in output.splitlines() if line.strip()]
    pass_lines = [line for line in lines if line.startswith("[PASS]")]
    fail_lines = [line for line in lines if line.startswith("[FAIL]")]
    skip_lines = [line for line in lines if line.startswith("[SKIP]")]

    if len(pass_lines) != pass_n:
        errors.append(f"[PASS] 行数 {len(pass_lines)} != 摘要 PASS {pass_n}")
    if len(fail_lines) != fail_n:
        errors.append(f"[FAIL] 行数 {len(fail_lines)} != 摘要 FAIL {fail_n}")
    if len(skip_lines) != skip_n:
        errors.append(f"[SKIP] 行数 {len(skip_lines)} != 摘要 SKIP {skip_n}")

    if fail_n > 0 or fail_lines or returncode == 1:
        errors.append(f"FAIL={fail_n}（rc={returncode}）")
        for line in fail_lines[:10]:
            errors.append("  " + line[:240])
        return 1, errors

    if skip_n > 0 or returncode == 3:
        reasons = [f"测试存在 SKIP（环境/TLS 后端缺失）：SKIP={skip_n}, rc={returncode}"]
        reasons.extend("  " + line[:240] for line in skip_lines[:10])
        return 2, reasons

    if returncode != 0:
        errors.append(f"退出码异常：rc={returncode}（摘要 PASS {pass_n}/FAIL {fail_n}/SKIP {skip_n}）")

    if pass_n < MIN_EXPECTED_PASS:
        errors.append(f"PASS {pass_n} 少于最低基线 {MIN_EXPECTED_PASS}")
    for marker in REQUIRED_PASS_MARKERS:
        if not any(marker in line for line in pass_lines):
            errors.append(f"缺少关键行为断言通过行：{marker}")

    return (1 if errors else 0), errors


def main(argv: Optional[Sequence[str]] = None) -> int:
    ap = argparse.ArgumentParser(
        description="构建并运行 host_test_net_client（本地 QTcpServer 故障注入）"
    )
    ap.add_argument("--qt-prefix", default="", help="Qt 前缀目录（如 C:/Qt/6.12.0/mingw_64）")
    ap.add_argument("--cmake", default="", help="cmake 可执行文件路径")
    ap.add_argument("--ninja", default="", help="ninja 可执行文件路径")
    ap.add_argument("--c-compiler", default="", help="C 编译器路径")
    ap.add_argument("--cxx-compiler", default="", help="C++ 编译器路径")
    ap.add_argument("--build-dir", default="", help="构建目录（默认 host_tests/build-win 或 build-linux）")
    ap.add_argument("--no-build", action="store_true", help="跳过配置/构建，直接运行已有二进制")
    args = ap.parse_args(argv)

    try:
        tools = detect_toolchain(args)
    except EnvProblem as exc:
        print(f"[ENV FAIL] {exc}", file=sys.stderr)
        return 2

    build_dir = Path(
        args.build_dir
        or _env_first("JM_HOST_TEST_BUILD_DIR")
        or (HOST_DIR / ("build-win" if os.name == "nt" else "build-linux"))
    )
    exe = build_dir / ("host_test_net_client.exe" if os.name == "nt" else "host_test_net_client")

    if not args.no_build:
        try:
            build_project(tools, build_dir)
        except EnvProblem as exc:
            print(f"[ENV FAIL] {exc}", file=sys.stderr)
            return 2

    if not exe.is_file():
        print(f"[ENV FAIL] 测试二进制不存在：{exe}", file=sys.stderr)
        return 2

    print(f"[运行] {exe}")
    try:
        proc = subprocess.run(
            [str(exe)],
            env=tools["env"],
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=RUN_TIMEOUT,
            check=False,
        )
    except subprocess.TimeoutExpired as exc:
        partial = exc.stdout or ""
        if isinstance(partial, bytes):
            partial = partial.decode("utf-8", "replace")
        print(str(partial)[-3000:])
        print(f"[FAIL] host_test_net_client 运行超时（{RUN_TIMEOUT}s）", file=sys.stderr)
        return 1
    except OSError as exc:
        print(f"[ENV FAIL] 运行测试二进制失败：{exc}", file=sys.stderr)
        return 2

    output = proc.stdout or ""
    print(output[-4000:])
    code, errors = evaluate_run(output, proc.returncode)
    if errors:
        for line in errors:
            stream = sys.stderr if code == 2 else sys.stdout
            print(line, file=stream)
    if code == 0:
        summary = parse_summary(output)
        print(f"RESULT: PASS | PASS {summary[0]} / FAIL {summary[1]} / SKIP {summary[2]} (rc={proc.returncode})")
    elif code == 2:
        print("RESULT: ENV | 缺少 TLS/运行环境，断言未全部执行", file=sys.stderr)
    else:
        print(f"RESULT: FAIL | rc={proc.returncode}")
    return code


if __name__ == "__main__":
    sys.exit(main())
