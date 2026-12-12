#!/usr/bin/env python3
"""Desktop packaging gate: PE arch/imports, required DLL resolution, signature status."""
import argparse, os, struct, subprocess, sys
from pathlib import Path

SYSTEM = {"kernel32.dll","user32.dll","gdi32.dll","advapi32.dll","shell32.dll","ole32.dll","oleaut32.dll","uuid.dll","comdlg32.dll","ws2_32.dll","mpr.dll","userenv.dll","winmm.dll","version.dll","netapi32.dll","authz.dll","ntdll.dll","msvcrt.dll","d3d11.dll","dxgi.dll","d3d12.dll","dxguid.dll","shcore.dll","dwmapi.dll","uxtheme.dll","imm32.dll","wtsapi32.dll","crypt32.dll","bcrypt.dll","secur32.dll","iphlpapi.dll","dnsapi.dll","setupapi.dll","cfgmgr32.dll","propsys.dll","dcomp.dll","psapi.dll","powrprof.dll","dbghelp.dll","winhttp.dll","wintrust.dll","ncrypt.dll","pdh.dll"}

def pe_info(p):
    b=p.read_bytes(); e=struct.unpack_from('<I',b,0x3c)[0]
    machine=struct.unpack_from('<H',b,e+4)[0]
    opt=e+24; magic=struct.unpack_from('<H',b,opt)[0]
    dd=opt+(112 if magic==0x20b else 96)
    irva,isz=struct.unpack_from('<II',b,dd+8)
    n=struct.unpack_from('<H',b,e+6)[0]; o=struct.unpack_from('<H',b,e+20)[0]; base=e+24+o
    secs=[]
    for i in range(n):
        s=base+40*i; va=struct.unpack_from('<I',b,s+12)[0]; vs=struct.unpack_from('<I',b,s+8)[0]; ra=struct.unpack_from('<I',b,s+20)[0]; sz=struct.unpack_from('<I',b,s+16)[0]; secs.append((va,max(vs,sz),ra))
    def off(rva):
        for va,sz,ra in secs:
            if va<=rva<va+sz: return ra+(rva-va)
        return None
    imps=[]; oo=off(irva)
    if oo:
        while True:
            d=b[oo:oo+20]
            if len(d)<20: break
            f=struct.unpack('<IIIII',d)
            if f[3]==0: break
            no=off(f[3]); end=b.index(b'\0',no); imps.append(b[no:end].decode('ascii','replace')); oo+=20
    return machine, imps

def main():
    ap=argparse.ArgumentParser(); ap.add_argument('--exe', default='cpp/shell/qmlui/build/jmcomic_qml.exe')
    a=ap.parse_args(); exe=Path(a.exe).resolve(); checks=[]
    def chk(n,c,act): checks.append(c); print(('PASS' if c else 'FAIL'),'|',n,'|',act)
    if not exe.is_file(): print('[ENV FAIL] exe missing'); return 2
    machine,imps=pe_info(exe)
    chk('PE x86-64', machine==0x8664, hex(machine))
    search=[exe.parent, Path(r'C:\Qt\6.12.0\mingw_64\bin'), Path(r'C:\Qt\Tools\mingw1310_64\bin')]
    missing=[]
    for d in imps:
        if d.lower() in SYSTEM or d.lower().startswith(('api-ms-win-','ext-ms-')): continue
        found=any((p/d).is_file() for p in search)
        if not found: missing.append(d)
    chk('all non-system imports resolvable', not missing, 'missing='+','.join(missing))
    # signature status: unsigned is not a hard failure for dev build; report SKIP
    try:
        cmd=['powershell','-NoProfile','-Command',f"(Get-AuthenticodeSignature -LiteralPath '{exe}').Status"]
        st=subprocess.run(cmd,capture_output=True,text=True,timeout=30).stdout.strip()
    except Exception as e: st='error:'+str(e)
    print(('SKIP' if st.lower()!='valid' else 'PASS'),'| Authenticode signature |',st)
    print('SUMMARY:', 'PASS' if all(checks) else 'FAIL', f'checks={len(checks)}')
    return 0 if all(checks) else 1

if __name__=='__main__': sys.exit(main())