#!/usr/bin/env python3
"""构建并运行与 Android 共用的 net_client 故障注入宿主测试。

覆盖：慢速滴灌/背压、DNS 失败、TLS 握手失败、32 并发单通道背压。
真实依赖：本地 QTcpServer + 真实 net_client.cpp；不访问外网。
"""
import os, subprocess, sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
BUILD = REPO / "cpp" / "shell" / "host_tests" / "build-win"
EXE = BUILD / ("host_test_net_client.exe" if os.name == "nt" else "host_test_net_client")

def main():
    env = os.environ.copy()
    if os.name == "nt":
        env["PATH"] = r"C:\Qt\6.12.0\mingw_64\bin;C:\Qt\Tools\mingw1310_64\bin;" + env.get("PATH", "")
    cmake = r"C:\Qt\Tools\CMake_64\bin\cmake.exe" if os.name == "nt" else "cmake"
    ninja = r"C:\Qt\Tools\Ninja\ninja.exe" if os.name == "nt" else "ninja"
    cfg = [cmake, "-S", str(REPO/"cpp/shell/host_tests"), "-B", str(BUILD), "-G", "Ninja",
           "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_PREFIX_PATH=C:/Qt/6.12.0/mingw_64",
           "-DCMAKE_C_COMPILER=C:/Qt/Tools/mingw1310_64/bin/gcc.exe",
           "-DCMAKE_CXX_COMPILER=C:/Qt/Tools/mingw1310_64/bin/g++.exe",
           "-DCMAKE_MAKE_PROGRAM=C:/Qt/Tools/Ninja/ninja.exe"]
    for cmd in (cfg, [ninja, "-C", str(BUILD), "host_test_net_client"]):
        r = subprocess.run(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, encoding="utf-8", errors="replace")
        if r.returncode != 0:
            print(r.stdout[-2000:]); print("[ENV FAIL] 构建失败"); return 2
    r = subprocess.run([str(EXE)], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                       text=True, encoding="utf-8", errors="replace", timeout=120)
    print(r.stdout[-3000:])
    return 0 if r.returncode == 0 else 1

if __name__ == "__main__":
    sys.exit(main())