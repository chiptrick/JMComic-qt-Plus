#!/usr/bin/env python3
# coding:utf-8
"""python/android/tools 下 host_test_*.py 的统一矩阵 runner

自动发现同目录所有 host_test_*.py，逐个用当前 Python 子进程执行
（环境 QT_QPA_PLATFORM=offscreen），捕获输出尾部与退出码，按脚本计数汇总：

    PASS  rc=0   脚本全部通过
    FAIL  rc=1(或其他非 0/3 退出码) / 超时
    SKIP  rc=3   环境不足(缺 PySide6 / 缺模型 / 缺原生构建产物等)

聚合退出码：任一 FAIL -> 1；否则任一 SKIP -> 3；全部 PASS -> 0。

用法：
    python python/android/tools/run_host_tests.py --list
    python python/android/tools/run_host_tests.py
    python python/android/tools/run_host_tests.py --filter cache --timeout 120
"""
import argparse
import os
import subprocess
import sys
import time

EXIT_PASS = 0
EXIT_FAIL = 1
EXIT_SKIP = 3
DEFAULT_TIMEOUT = 300
TAIL_LINES = 25


def Discover(toolsDir):
    """ 同目录下全部 host_test_*.py（按名字排序；不匹配其它文件） """
    names = []
    for name in sorted(os.listdir(toolsDir)):
        if not (name.startswith("host_test_") and name.endswith(".py")):
            continue
        if os.path.isfile(os.path.join(toolsDir, name)):
            names.append(name)
    return names


def Tail(text, lines=TAIL_LINES):
    text = (text or "").replace("\r\n", "\n").rstrip("\n")
    if not text:
        return []
    return text.splitlines()[-lines:]


def RunOne(python, scriptPath, env, timeout):
    """ 跑单个脚本，返回 (rc, 输出文本, 耗时秒, 是否超时) """
    begin = time.time()
    timedOut = False
    try:
        proc = subprocess.run([python, scriptPath], env=env,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              timeout=timeout)
        output = proc.stdout.decode("utf-8", "replace")
        rc = proc.returncode
    except subprocess.TimeoutExpired as es:
        output = (es.stdout or b"").decode("utf-8", "replace")
        output += "\n[TIMEOUT] {}s 内未结束，进程已终止".format(timeout)
        rc = EXIT_FAIL
        timedOut = True
    elapsed = time.time() - begin
    return rc, output, elapsed, timedOut


def Classify(rc):
    if rc == EXIT_PASS:
        return "PASS"
    if rc == EXIT_SKIP:
        return "SKIP"
    return "FAIL"


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="统一运行 python/android/tools/host_test_*.py 并按退出码汇总")
    parser.add_argument("--list", action="store_true",
                        help="只列出发现到的 host_test_*.py，不执行")
    parser.add_argument("--filter", default="",
                        help="只运行文件名包含该子串的测试(大小写敏感)")
    parser.add_argument("--timeout", type=float, default=DEFAULT_TIMEOUT,
                        help="单个测试超时秒数(默认 %d)" % DEFAULT_TIMEOUT)
    args = parser.parse_args(argv)

    toolsDir = os.path.dirname(os.path.abspath(__file__))
    names = Discover(toolsDir)
    if args.filter:
        names = [name for name in names if args.filter in name]
    if args.list:
        for name in names:
            print(name)
        return 0
    if not names:
        print("没有匹配到任何 host_test_*.py (filter={!r})".format(args.filter))
        print("PASS 0 / FAIL 0 / SKIP 0")
        return EXIT_FAIL

    env = dict(os.environ)
    env["QT_QPA_PLATFORM"] = "offscreen"
    env.setdefault("PYTHONIOENCODING", "utf-8")
    env.setdefault("PYTHONDONTWRITEBYTECODE", "1")

    counts = {"PASS": 0, "FAIL": 0, "SKIP": 0}
    results = []
    for index, name in enumerate(names, 1):
        path = os.path.join(toolsDir, name)
        print("[{}/{}] RUN  {}".format(index, len(names), name), flush=True)
        rc, output, elapsed, timedOut = RunOne(sys.executable, path, env, args.timeout)
        kind = Classify(rc)
        counts[kind] += 1
        results.append((name, kind, rc, elapsed, timedOut))
        print("[{}/{}] {:<4} rc={} ({:.1f}s)".format(
            index, len(names), kind, rc, elapsed), flush=True)
        if kind != "PASS":
            for line in Tail(output):
                print("    | " + line)
            print("    " + "-" * 60)

    print()
    print("===== host tests 汇总 ({}) =====".format(len(names)))
    for name, kind, rc, elapsed, timedOut in results:
        note = " [超时]" if timedOut else ""
        print("  {:<4} rc={:<3} {:>6.1f}s  {}{}".format(kind, rc, elapsed, name, note))
    print("PASS {} / FAIL {} / SKIP {}".format(
        counts["PASS"], counts["FAIL"], counts["SKIP"]))
    if counts["FAIL"]:
        return EXIT_FAIL
    if counts["SKIP"]:
        return EXIT_SKIP
    return EXIT_PASS


if __name__ == "__main__":
    sys.exit(main())
