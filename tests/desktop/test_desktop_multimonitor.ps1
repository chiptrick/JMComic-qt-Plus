# Multi-monitor placement gate: move the main window onto the second monitor and
# verify with GetWindowRect + MonitorFromWindow (not just SetWindowPos's return value).
# Exits: 0 = PASS, 1 = FAIL, 2 = ENV (missing exe/Qt or <2 monitors).
param(
    [string]$Exe = '',
    [string]$QtDir = $env:QTDIR,
    [int]$TimeoutMs = 20000
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms
$screens = [System.Windows.Forms.Screen]::AllScreens
if ($screens.Count -lt 2) {
    Write-Host ("[ENV FAIL] multi-monitor requires >=2 screens; got {0}" -f $screens.Count)
    exit 2
}

$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if (-not $Exe) { $Exe = Join-Path $repo 'cpp\shell\qmlui\build\jmcomic_qml.exe' }
if (-not (Test-Path -LiteralPath $Exe)) {
    Write-Host ("[ENV FAIL] exe missing: {0} (set -Exe)" -f $Exe)
    exit 2
}

function Resolve-QtBin([string]$pref) {
    $cands = @()
    if ($pref) {
        $cands += (Join-Path $pref 'bin')
        $cands += $pref
    }
    $cands += 'C:\Qt\6.12.0\mingw_64\bin'
    foreach ($c in $cands) {
        if ($c -and (Test-Path -LiteralPath (Join-Path $c 'Qt6Core.dll'))) {
            return (Resolve-Path -LiteralPath $c).Path
        }
    }
    return ''
}
$qtBin = Resolve-QtBin $QtDir
if (-not $qtBin) {
    Write-Host '[ENV FAIL] Qt6 bin not found (set QTDIR or -QtDir)'
    exit 2
}
$env:PATH = "$qtBin;$env:PATH"
foreach ($mb in @('C:\Qt\Tools\mingw1310_64\bin')) {
    if (Test-Path -LiteralPath $mb) { $env:PATH = "$mb;$env:PATH" }
}

Add-Type @"
using System;
using System.Runtime.InteropServices;
public struct RECT { public int Left, Top, Right, Bottom; }
public struct POINT { public int X, Y; }
public class MmWin {
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int w, int hgt, uint f);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern IntPtr MonitorFromWindow(IntPtr h, uint f);
    [DllImport("user32.dll")] public static extern IntPtr MonitorFromPoint(POINT p, uint f);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
}
"@

$checks = @()
function Chk([string]$n, [bool]$c, [string]$a) {
    Write-Host (("{0} | {1} | {2}" -f $(if ($c) { 'PASS' } else { 'FAIL' }), $n, $a))
    $script:checks += $c
}

$root = Join-Path $env:USERPROFILE ('AppData\LocalLow\jmcomic-multimon-' + [guid]::NewGuid().ToString('N'))
$cfg = Join-Path $root 'cfg'
$data = Join-Path $root 'data'
$cache = Join-Path $root 'cache'
New-Item -ItemType Directory -Force $cfg, $data, $cache | Out-Null
$p = $null
try {
    $psi = New-Object Diagnostics.ProcessStartInfo
    $psi.FileName = $Exe
    $psi.Arguments = '--page home'
    $psi.UseShellExecute = $false
    $psi.EnvironmentVariables['JM_UI_CONFIG'] = $cfg
    $psi.EnvironmentVariables['JM_DATA_DIR'] = $data
    $psi.EnvironmentVariables['JM_CACHE_DIR'] = $cache
    $p = [Diagnostics.Process]::Start($psi)
    $h = [IntPtr]::Zero
    $deadline = [DateTime]::UtcNow.AddMilliseconds($TimeoutMs)
    while ([DateTime]::UtcNow -lt $deadline -and -not $p.HasExited) {
        $p.Refresh()
        if ($p.MainWindowHandle -ne [IntPtr]::Zero) { $h = $p.MainWindowHandle; break }
        Start-Sleep -Milliseconds 100
    }
    if ($h -eq [IntPtr]::Zero) {
        Chk 'window found' $false ("exited=$($p.HasExited)")
    } else {
        $b = $screens[1].Bounds
        $w = [Math]::Min(900, [Math]::Max(400, $b.Width - 100))
        $hgt = [Math]::Min(700, [Math]::Max(300, $b.Height - 100))
        $tx = $b.X + 50
        $ty = $b.Y + 50
        $ok = [MmWin]::SetWindowPos($h, [IntPtr]::Zero, $tx, $ty, $w, $hgt, 0x0040)
        Start-Sleep -Milliseconds 800
        $p.Refresh()
        $alive = -not $p.HasExited
        $rect = New-Object RECT
        $gotRect = [MmWin]::GetWindowRect($h, [ref]$rect)
        $onSecond = $gotRect -and ($rect.Left -ge ($b.X - 8)) -and ($rect.Left -lt ($b.Right)) -and ($rect.Top -ge ($b.Y - 8)) -and ($rect.Top -lt ($b.Bottom))
        $monWin = [MmWin]::MonitorFromWindow($h, 2)
        $pt = New-Object POINT
        $pt.X = [int](($rect.Left + $rect.Right) / 2)
        $pt.Y = [int](($rect.Top + $rect.Bottom) / 2)
        $monPt = [MmWin]::MonitorFromPoint($pt, 2)
        $monMatch = ($monWin -ne [IntPtr]::Zero) -and ($monWin -eq $monPt)
        Chk 'SetWindowPos to second monitor' ($ok -and $alive) ("ok=$ok alive=$alive")
        Chk 'window rect lies on second monitor' $onSecond ("rect=({0},{1})-({2},{3}) second=({4},{5})-({6},{7})" -f $rect.Left, $rect.Top, $rect.Right, $rect.Bottom, $b.X, $b.Y, $b.Right, $b.Bottom)
        Chk 'MonitorFromWindow matches second monitor' $monMatch ("monWin={0} monPoint={1}" -f $monWin, $monPt)
    }
} finally {
    if ($p -and -not $p.HasExited) {
        $p.Refresh()
        if ($p.MainWindowHandle -ne [IntPtr]::Zero) {
            [void][MmWin]::PostMessage($p.MainWindowHandle, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
            [void]$p.WaitForExit(3000)
        }
        if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    }
    Start-Sleep -Milliseconds 300
    Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
}

if ($checks.Count -eq 0) { Write-Host '[ENV FAIL] no checks executed'; exit 2 }
if ($checks -contains $false) { Write-Host '[RESULT] FAIL'; exit 1 }
Write-Host '[RESULT] PASS'
exit 0
