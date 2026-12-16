# Desktop window events gate: WM_CLOSE during --regress and normal launch.
# Exits: 0 = PASS, 1 = FAIL, 2 = ENV (missing exe / Qt / no window).
param(
    [string]$Exe = '',
    [string]$QtDir = $env:QTDIR,
    [int]$TimeoutMs = 20000
)
$ErrorActionPreference = 'Stop'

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
public class WinEv {
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr h);
}
"@

$checks = @()
function Chk([string]$n, [bool]$c, [string]$a) {
    Write-Host (("{0} | {1} | {2}" -f $(if ($c) { 'PASS' } else { 'FAIL' }), $n, $a))
    $script:checks += $c
}

$root = Join-Path $env:USERPROFILE ('AppData\LocalLow\jmcomic-winev-' + [guid]::NewGuid().ToString('N'))
$cfg = Join-Path $root 'cfg'
$data = Join-Path $root 'data'
$cache = Join-Path $root 'cache'
New-Item -ItemType Directory -Force $cfg, $data, $cache | Out-Null
$procs = @()

function Start-Isolated([string]$argsText) {
    $psi = New-Object Diagnostics.ProcessStartInfo
    $psi.FileName = $Exe
    $psi.Arguments = $argsText
    $psi.UseShellExecute = $false
    $psi.EnvironmentVariables['JM_UI_CONFIG'] = $cfg
    $psi.EnvironmentVariables['JM_DATA_DIR'] = $data
    $psi.EnvironmentVariables['JM_CACHE_DIR'] = $cache
    return [Diagnostics.Process]::Start($psi)
}

function Wait-MainWindow($p, [int]$ms) {
    $deadline = [DateTime]::UtcNow.AddMilliseconds($ms)
    while ([DateTime]::UtcNow -lt $deadline -and -not $p.HasExited) {
        $p.Refresh()
        if ($p.MainWindowHandle -ne [IntPtr]::Zero) { return $p.MainWindowHandle }
        Start-Sleep -Milliseconds 100
    }
    return [IntPtr]::Zero
}

try {
    # 1) WM_CLOSE during --regress: window closes within timeout and exits 0.
    $p1 = Start-Isolated '--regress --size 1280x800'
    $procs += $p1
    $h1 = Wait-MainWindow $p1 $TimeoutMs
    if ($h1 -eq [IntPtr]::Zero) {
        Chk 'WM_CLOSE during regress: window handle obtained' $false ("exited=$($p1.HasExited)")
    } else {
        $posted = [WinEv]::PostMessage($h1, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
        $exited = $p1.WaitForExit(10000)
        $code = if ($exited) { $p1.ExitCode } else { -1 }
        Chk 'WM_CLOSE during regress exits within 10s with ExitCode=0' ($posted -and $exited -and $code -eq 0) ("posted=$posted exited=$exited code=$code")
    }
    if (-not $p1.HasExited) { Stop-Process -Id $p1.Id -Force -ErrorAction SilentlyContinue }

    # 2) Normal launch: graceful CloseMainWindow() (WM_CLOSE) exits 0.
    # Use --regress --page home so config/data stay isolated and network is blocked
    # (local dead port only); the window/close path is the normal one.
    $p2 = Start-Isolated '--regress --page home'
    $procs += $p2
    $h2 = Wait-MainWindow $p2 $TimeoutMs
    if ($h2 -eq [IntPtr]::Zero) {
        Chk 'normal launch: window handle obtained' $false ("exited=$($p2.HasExited)")
    } else {
        $closeReq = $p2.CloseMainWindow()
        $exited2 = $p2.WaitForExit(10000)
        $code2 = if ($exited2) { $p2.ExitCode } else { -1 }
        Chk 'normal window close exits within 10s with ExitCode=0' ($closeReq -and $exited2 -and $code2 -eq 0) ("closeReq=$closeReq exited=$exited2 code=$code2")
    }
    if (-not $p2.HasExited) { Stop-Process -Id $p2.Id -Force -ErrorAction SilentlyContinue }
} finally {
    foreach ($p in $procs) {
        if ($p -and -not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    }
    Start-Sleep -Milliseconds 300
    Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
}

if ($checks.Count -eq 0) { Write-Host '[ENV FAIL] no checks executed'; exit 2 }
if ($checks -contains $false) { Write-Host '[RESULT] FAIL'; exit 1 }
Write-Host '[RESULT] PASS'
exit 0
