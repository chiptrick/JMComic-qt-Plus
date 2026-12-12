$ErrorActionPreference='Stop'
Add-Type -AssemblyName System.Windows.Forms
$screens=[System.Windows.Forms.Screen]::AllScreens
if($screens.Count -lt 2){ Write-Host ("SKIP | multi-monitor | screens={0}; enable Extend mode to run" -f $screens.Count); exit 0 }
$env:PATH='C:\Qt\6.12.0\mingw_64\bin;C:\Qt\Tools\mingw1310_64\bin;'+$env:PATH
$exe='C:\Users\WQ159\source\repos\JMComic-qt\cpp\shell\qmlui\build\jmcomic_qml.exe'
$psi=New-Object Diagnostics.ProcessStartInfo; $psi.FileName=$exe; $psi.Arguments='--page home'; $psi.UseShellExecute=$false
$p=[Diagnostics.Process]::Start($psi); $h=[IntPtr]::Zero
for($i=0;$i -lt 150;$i++){Start-Sleep -Milliseconds 100;$p.Refresh();if($p.MainWindowHandle -ne 0){$h=$p.MainWindowHandle;break}}
if($h -eq [IntPtr]::Zero){Write-Host 'FAIL | window not found';Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue;exit 1}
Add-Type @"
using System;using System.Runtime.InteropServices;public class MW{ [DllImport("user32.dll")]public static extern bool SetWindowPos(IntPtr h,IntPtr a,int x,int y,int w,int z,uint f); }
"@
$b=$screens[1].Bounds
$ok=[MW]::SetWindowPos($h,[IntPtr]::Zero,$b.X+50,$b.Y+50,900,700,0x0040)
Start-Sleep -Milliseconds 800
$p.Refresh()
$alive=-not $p.HasExited
Write-Host ("{0} | move to second screen | ok={1} alive={2}" -f $(if($ok -and $alive){'PASS'}else{'FAIL'}),$ok,$alive)
Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
if($ok -and $alive){exit 0}else{exit 1}