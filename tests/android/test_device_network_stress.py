#!/usr/bin/env python3
"""Android 降级网络 + 并发启动 + 低存储广播门禁（仅模拟器/可丢弃设备）。

边界：--regress 内部仍会阻断应用网络；本脚本验证的是系统网络降级下的启动/回归，
以及并发 am start 与 DEVICE_STORAGE_LOW 广播下的稳定性，不验证真实请求超时。
"""
import argparse, re, subprocess, sys, time

PKG="org.jmcomic.ui"
SUM=re.compile(r"PASS (\d+) / FAIL (\d+) / SKIP (\d+)")

def run(cmd, timeout=60):
    return subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          text=True, encoding="utf-8", errors="replace", timeout=timeout)

def adb(serial,*a):
    timeout=60
    if a and isinstance(a[-1], int):
        timeout=a[-1]; a=a[:-1]
    return run(["adb","-s",serial,*a], timeout=timeout)

def main():
    ap=argparse.ArgumentParser()
    ap.add_argument("--serial", required=True)
    ap.add_argument("--timeout", type=int, default=180)
    a=ap.parse_args(); s=a.serial
    if "device" not in adb(s,"get-state").stdout: print("[ENV FAIL] 设备不在线"); return 2
    comp=(adb(s,"shell","cmd","package","resolve-activity","--brief",PKG).stdout or "").strip().splitlines()
    component=comp[-1] if comp else ""
    if "/" not in component: print("[ENV FAIL] 组件解析失败"); return 2
    checks=[]
    def chk(name,cond,actual):
        checks.append(cond); print(("PASS" if cond else "FAIL"),"|",name,"|",str(actual).splitlines()[:1])
    try:
        # 1. 网络降级：延迟 + 低速，跑回归
        adb(s,"emu","network","delay","gprs",30)
        adb(s,"emu","network","speed","gsm",30)
        delay=adb(s,"emu","network","status",30).stdout
        mlat=re.search(r"minimum latency:\s*(\d+)", delay or "")
        chk("emulator 网络降级已生效（min latency > 0）", bool(mlat and int(mlat.group(1))>0), delay)
        adb(s,"logcat","-c")
        adb(s,"shell","am","force-stop",PKG)
        adb(s,"shell","am","start","-W","-n",component,"--es","jm.args","--regress",60)
        deadline=time.time()+a.timeout; text=""
        while time.time()<deadline:
            text=adb(s,"logcat","-d","-v","brief",30).stdout or ""
            m=list(SUM.finditer(text))
            if m: break
            time.sleep(1)
        m=list(SUM.finditer(text))
        chk("降级网络下回归汇总行存在", bool(m), m[-1].group(0) if m else "未找到")
        if m:
            chk("降级网络下 FAIL=0", int(m[-1].group(2))==0, m[-1].group(0))
            chk("降级网络下 PASS>0", int(m[-1].group(1))>0, m[-1].group(0))
        chk("降级网络下无 FATAL", "FATAL EXCEPTION" not in text, "未发现")
        adb(s,"emu","network","delay","none",30)
        adb(s,"emu","network","speed","full",30)
        # 2. 并发 am start（8 个同时）
        adb(s,"shell","am","force-stop",PKG)
        procs=[subprocess.Popen(["adb","-s",s,"shell","am","start","-n",component],
               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) for _ in range(8)]
        for p in procs: p.wait(timeout=30)
        time.sleep(2)
        pid=adb(s,"shell","pidof",PKG).stdout.strip()
        chk("8 个并发 am start 后进程存活", bool(pid), pid or "无 pid")
        top=adb(s,"shell","dumpsys","activity","activities").stdout or ""
        chk("并发启动后 Activity RESUMED", "topResumedActivity" in top and PKG in top, "RESUMED" if PKG in top else "未看到")
        log=adb(s,"logcat","-d","-v","brief",30).stdout or ""
        chk("并发启动无 FATAL", "FATAL EXCEPTION" not in log, "未发现")
        # 3. 低存储广播（真实系统信号，不填满磁盘）
        adb(s,"shell","am","broadcast","-a","android.intent.action.DEVICE_STORAGE_LOW",30)
        time.sleep(2)
        pid=adb(s,"shell","pidof",PKG).stdout.strip()
        chk("DEVICE_STORAGE_LOW 后进程存活", bool(pid), pid or "无 pid")
        top=adb(s,"shell","dumpsys","activity","activities").stdout or ""
        chk("DEVICE_STORAGE_LOW 后 RESUMED", "topResumedActivity" in top and PKG in top, "RESUMED" if PKG in top else "未看到")
    finally:
        adb(s,"emu","network","delay","none",30)
        adb(s,"emu","network","speed","full",30)
        adb(s,"shell","am","broadcast","-a","android.intent.action.DEVICE_STORAGE_OK",30)
        adb(s,"shell","am","force-stop",PKG,30)
    print("RESULT:", "PASS" if all(checks) else "FAIL", f"checks={len(checks)}")
    return 0 if all(checks) else 1

if __name__=="__main__": sys.exit(main())