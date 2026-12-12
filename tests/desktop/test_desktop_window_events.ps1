$ErrorActionPreference='Stop'
$env:PATH='C:\Qt\6.12.0\mingw_64\bin;C:\Qt\Tools\mingw1310_64\bin;'+$env:PATH
$exe='C:\Users\WQ159\source\repos\JMComic-qt\cpp\shell\qmlui\build\jmcomic_qml.exe'
$checks=@(); function Chk($n,$c,$a){Write-Host (("{0} | {1} | {2}" -f $(if($c){'PASS'}else{'FAIL'}),$n,$a));$script:checks+=$c}
if(-not(Test-Path $exe)){Write-Host '[ENV FAIL] exe missing';exit 2}
Add-Type -AssemblyName System.Windows.Forms
# 1) close during --regress (WM_CLOSE)
$psi=New-Object Diagnostics.ProcessStartInfo; $psi.FileName=$exe; $psi.Arguments='--regress --size 1280x800'; $psi.UseShellExecute=$false
$p=[Diagnostics.Process]::Start($psi)
$h=[IntPtr]::Zero
for($i=0;$i -lt 100;$i++){Start-Sleep -Milliseconds 100;$p.Refresh();if($p.MainWindowHandle -ne 0){$h=$p.MainWindowHandle;break}}
if($h -ne 0){$null=$p.CloseMainWindow()}else{Add-Type @"
using System;using System.Runtime.InteropServices;public class W{ [DllImport("user32.dll")]public static extern bool PostMessage(IntPtr h,uint m,IntPtr w,IntPtr l); }
"@; [void][W]::PostMessage($h,0x0010,[IntPtr]::Zero,[IntPtr]::Zero)}
$exited=$p.WaitForExit(5000)
Chk 'WM_CLOSE during regress exits within 5s' $exited ("exited=$exited code=$(if($exited){$p.ExitCode}else{'running'})")
if(-not $exited){Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue}
# 2) multi-monitor
$screens=[System.Windows.Forms.Screen]::AllScreens.Count
if($screens -ge 2){Chk 'multi-monitor available' $true "screens=$screens"}else{Write-Host "SKIP | multi-monitor move | screens=$screens"}
# 3) sleep/resume
Write-Host 'SKIP | sleep/resume | requires power API/admin; not executed'
if($checks -contains $false){Write-Host '[RESULT] FAIL';exit 1}
Write-Host '[RESULT] PASS'
exit 0