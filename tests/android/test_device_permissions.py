#!/usr/bin/env python3
"""Android 权限拒绝门禁：撤销存储权限后启动应用，断言不崩溃且 Activity RESUMED。"""
import argparse, re, subprocess, sys, time

PKG = "org.jmcomic.ui"
PERMS = ("android.permission.READ_EXTERNAL_STORAGE", "android.permission.WRITE_EXTERNAL_STORAGE")


def adb(args, timeout=30):
    return subprocess.run(["adb", *args], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          text=True, encoding="utf-8", errors="replace", timeout=timeout)


def sh(serial, cmd, timeout=30):
    return adb(["-s", serial, "shell", *cmd], timeout)


def granted(serial, perm):
    out = sh(serial, ["dumpsys", "package", PKG]).stdout or ""
    m = re.search(r"%s.*?granted=(true|false)" % re.escape(perm), out, re.S)
    return m.group(1) == "true" if m else None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--serial", required=True)
    ap.add_argument("--timeout", type=int, default=120)
    a = ap.parse_args()
    serial = a.serial
    if adb(["devices"]).returncode != 0:
        print("[ENV FAIL] adb 不可用"); return 2
    if "device" not in adb(["-s", serial, "get-state"]).stdout:
        print("[ENV FAIL] 设备不在线"); return 2
    if not (sh(serial, ["pm", "path", PKG]).stdout or "").strip().startswith("package:"):
        print("[ENV FAIL] 包未安装"); return 2

    original = {p: granted(serial, p) for p in PERMS}
    print("[环境] 原始授权状态:", original)
    checks, skips = [], []
    try:
        for p in PERMS:
            r = sh(serial, ["pm", "revoke", PKG, p])
            if r.returncode != 0:
                skips.append(f"revoke {p}: {(r.stdout or '').strip() or '失败'}")
        # 确认至少一项确实被撤销
        now = {p: granted(serial, p) for p in PERMS}
        revoked = [p for p in PERMS if original[p] is True and now[p] is False]
        if not revoked:
            print("[SKIP] 没有可撤销的已授权存储权限，拒绝场景未验证")
            return 2
        print("[权限] 已撤销:", revoked)
        sh(serial, ["am", "force-stop", PKG])
        start = sh(serial, ["am", "start", "-W", "-n",
                            f"{PKG}/org.qtproject.qt.android.bindings.QtActivity"], 60)
        checks.append(("启动命令成功", start.returncode == 0 and "Status: ok" in (start.stdout or ""), start.stdout))
        time.sleep(2)
        pid = sh(serial, ["pidof", PKG]).stdout.strip()
        checks.append(("进程存活", bool(pid), pid or "无 pid"))
        top = sh(serial, ["dumpsys", "activity", "activities"]).stdout or ""
        resumed = "topResumedActivity" in top and PKG in top
        checks.append(("Activity RESUMED", resumed, "含 topResumedActivity" if resumed else "未看到 RESUMED"))
        log = adb(["-s", serial, "logcat", "-d", "-v", "brief"], 60).stdout or ""
        checks.append(("无 FATAL EXCEPTION", "FATAL EXCEPTION" not in log, "未发现"))
        checks.append(("无 QML error", "QML error" not in log, "未发现"))
    finally:
        for p, was in original.items():
            if was:
                sh(serial, ["pm", "grant", PKG, p])
            else:
                sh(serial, ["pm", "revoke", PKG, p])
        sh(serial, ["am", "force-stop", PKG])

    ok = all(c for _, c, _ in checks)
    for name, c, actual in checks:
        print(("PASS" if c else "FAIL"), "|", name, "|", str(actual).splitlines()[:1])
    for s in skips:
        print("SKIP |", s)
    print("RESULT:", "PASS" if ok else "FAIL", f"checks={len(checks)} skips={len(skips)}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())