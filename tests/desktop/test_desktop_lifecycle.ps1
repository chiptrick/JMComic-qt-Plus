#requires -version 5.1
<#
.SYNOPSIS
  Desktop lifecycle / stability gate for jmcomic_qml.exe (Windows, PowerShell 5.1).

.DESCRIPTION
  Pure-ASCII script saved as UTF-8 with BOM. It exercises the Windows desktop
  binary cpp\shell\qmlui\build\jmcomic_qml.exe.

  Cases:
    1. Cold start (--page home); wait MainWindowHandle != 0 (30s); record elapsed.
    2. 5 rounds of force-kill then restart; each launch asserts alive + window.
    3. Crash scan: each round redirects stderr to a unique log; assert it does
       not contain FATAL EXCEPTION / terminate called / Access violation /
       Assertion failed / 0xC0000005.
    4. Resource sampling per round: WorkingSet64, PrivateMemorySize64,
       HandleCount; assert > 0, WS < 2GB, Handles < 10000 (runaway guards, NOT
       performance targets); print min/max.
    5. Concurrency: 3 instances, each with its own JM_UI_CONFIG and JM_DATA_DIR
       (temp dirs); wait windows; assert all 3 alive; force-kill all.
       NOTE: single-instance is NOT implemented in this app, so uniqueness of
       the instance is NOT asserted here.
    6. Resize while running via user32 SetWindowPos to 800x600 then 1280x800;
       assert MainWindowHandle stays non-zero and the process stays alive.
    7. DPI: QT_SCALE_FACTOR=1.5; assert the window appears and process alive.

  Cleanup (finally): force-kill every pid this script started, delete temp
  config/data dirs, restore environment. Logs are kept under
  tests\desktop\_artifacts\<unique>\.

  Exit codes: 0 = all assertions passed; 1 = an assertion failed;
              2 = environment missing (exe or Qt/MinGW bin dirs).

.PARAMETER ExePath
  Path to jmcomic_qml.exe. Defaults to
  <repo>\cpp\shell\qmlui\build\jmcomic_qml.exe.

.PARAMETER WindowTimeoutSec
  Timeout for the main window to appear. Default 30.
#>
[CmdletBinding()]
param(
    [string]$ExePath = "",
    [int]$WindowTimeoutSec = 30,
    [string]$QtBin = "C:\Qt\6.12.0\mingw_64\bin",
    [string]$MingwBin = "C:\Qt\Tools\mingw1310_64\bin"
)

# ---------------------------------------------------------------------------
# State
# ---------------------------------------------------------------------------
$script:PassCount = 0
$script:FailCount = 0
$script:AnyFail = $false
$script:Pids = New-Object System.Collections.ArrayList
$script:CrashPatterns = @(
    'FATAL EXCEPTION',
    'terminate called',
    'Access violation',
    'Assertion failed',
    '0xC0000005'
)
$script:TwoGB = [int64]2147483648

# ---------------------------------------------------------------------------
# Small helpers
# ---------------------------------------------------------------------------
function Write-Info {
    param([string]$Message)
    Write-Host ("[INFO] " + $Message)
}

function Write-Note {
    param([string]$Message)
    Write-Host ("[NOTE] " + $Message)
}

function Assert-True {
    param(
        [bool]$Condition,
        [string]$Name,
        [string]$Actual
    )
    if ([string]::IsNullOrEmpty($Actual)) { $Actual = "<empty>" }
    if ($Condition) {
        $script:PassCount++
        Write-Host ("[PASS] " + $Name + " | actual=" + $Actual)
    } else {
        $script:FailCount++
        $script:AnyFail = $true
        Write-Host ("[FAIL] " + $Name + " | actual=" + $Actual)
    }
    return
}

function Set-EnvOrClear {
    param([string]$Name, [string]$Value)
    if ($null -eq $Value) {
        Remove-Item -LiteralPath ("Env:\" + $Name) -ErrorAction SilentlyContinue
    } else {
        Set-Item -LiteralPath ("Env:\" + $Name) -Value $Value
    }
}

function Get-ProcSafe {
    param([int]$ProcId)
    try { return (Get-Process -Id $ProcId -ErrorAction Stop) }
    catch { return $null }
}

function Test-Alive {
    param([int]$ProcId)
    $p = Get-ProcSafe $ProcId
    if ($null -eq $p) { return $false }
    try { $p.Refresh(); return (-not $p.HasExited) }
    catch { return $false }
}

function Get-WindowHandle {
    param([int]$ProcId)
    $p = Get-ProcSafe $ProcId
    if ($null -eq $p) { return [int64]0 }
    try { $p.Refresh() } catch { return [int64]0 }
    return [int64]$p.MainWindowHandle.ToInt64()
}

function Wait-Window {
    param([int]$ProcId, [int]$TimeoutSec)
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $handle = [int64]0
    while ($sw.Elapsed.TotalSeconds -lt $TimeoutSec) {
        if (-not (Test-Alive $ProcId)) { break }
        $handle = Get-WindowHandle $ProcId
        if ($handle -ne 0) { break }
        Start-Sleep -Milliseconds 150
    }
    $sw.Stop()
    $alive = Test-Alive $ProcId
    if ($alive -and $handle -eq 0) { $handle = Get-WindowHandle $ProcId }
    return [pscustomobject]@{
        Handle    = [int64]$handle
        ElapsedMs = [int]$sw.ElapsedMilliseconds
        Alive     = [bool]$alive
    }
}

function Start-App {
    param(
        [string[]]$Arguments,
        [string]$StdErrPath,
        [string]$StdOutPath
    )
    if ($null -eq $Arguments) { $Arguments = @() }
    try {
        $p = Start-Process -FilePath $script:ExeFile `
            -ArgumentList $Arguments `
            -WorkingDirectory $script:ExeDir `
            -PassThru `
            -RedirectStandardError $StdErrPath `
            -RedirectStandardOutput $StdOutPath `
            -ErrorAction Stop
    } catch {
        $script:FailCount++
        $script:AnyFail = $true
        Write-Host ("[FAIL] start-process threw | actual=" + $_.Exception.Message)
        return $null
    }
    if ($null -eq $p) {
        $script:FailCount++
        $script:AnyFail = $true
        Write-Host "[FAIL] start-process returned null | actual=null"
        return $null
    }
    [void]$script:Pids.Add([int]$p.Id)
    return $p
}

function Stop-AppForce {
    param([int]$ProcId, [int]$WaitMs = 8000)
    if (-not (Test-Alive $ProcId)) { return $true }
    try { Stop-Process -Id $ProcId -Force -ErrorAction SilentlyContinue } catch { }
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $WaitMs) {
        if (-not (Test-Alive $ProcId)) { return $true }
        Start-Sleep -Milliseconds 100
    }
    return (-not (Test-Alive $ProcId))
}

function Stop-AppGraceful {
    param([int]$ProcId, [int]$WaitMs = 8000)
    if (-not (Test-Alive $ProcId)) { return $true }
    try { Stop-Process -Id $ProcId -ErrorAction SilentlyContinue } catch { }
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $WaitMs) {
        if (-not (Test-Alive $ProcId)) { return $true }
        Start-Sleep -Milliseconds 100
    }
    # Escalate if Stop-Process did not take effect.
    try { Stop-Process -Id $ProcId -Force -ErrorAction SilentlyContinue } catch { }
    Start-Sleep -Milliseconds 300
    return (-not (Test-Alive $ProcId))
}

function Test-CrashLog {
    param([string]$Path)
    if (-not (Test-Path -LiteralPath $Path)) {
        return [pscustomobject]@{ Count = 1; Detail = "LOG_MISSING"; Path = $Path }
    }
    $details = New-Object System.Collections.ArrayList
    foreach ($pat in $script:CrashPatterns) {
        try {
            $m = Select-String -LiteralPath $Path -Pattern $pat -SimpleMatch -ErrorAction Stop
        } catch {
            return [pscustomobject]@{ Count = 1; Detail = "LOG_UNREADABLE"; Path = $Path }
        }
        if ($m) { [void]$details.Add($pat + " x" + @($m).Count) }
    }
    $count = $details.Count
    $detail = "none"
    if ($count -gt 0) { $detail = ($details -join "; ") }
    return [pscustomobject]@{ Count = $count; Detail = $detail; Path = $Path }
}

function Sample-Proc {
    param([int]$ProcId)
    $p = Get-ProcSafe $ProcId
    if ($null -eq $p) { return $null }
    try { $p.Refresh() } catch { return $null }
    return [pscustomobject]@{
        WS      = [int64]$p.WorkingSet64
        Private = [int64]$p.PrivateMemorySize64
        Handles = [int]$p.HandleCount
    }
}

# ---------------------------------------------------------------------------
# Resolve paths and snapshot environment
# ---------------------------------------------------------------------------
$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if ([string]::IsNullOrWhiteSpace($ExePath)) {
    $ExePath = Join-Path $repoRoot "cpp\shell\qmlui\build\jmcomic_qml.exe"
}
$script:ExeFile = [System.IO.Path]::GetFullPath($ExePath)
$script:ExeDir = Split-Path -Parent $script:ExeFile

$snapCfg = $env:JM_UI_CONFIG
$snapData = $env:JM_DATA_DIR
$snapScale = $env:QT_SCALE_FACTOR
$script:OrigPath = $env:PATH

# A desktop run needs the Qt and MinGW bin dirs on PATH.
$env:PATH = "$QtBin;$MingwBin;$env:PATH"

# ---------------------------------------------------------------------------
# Environment gate (exit 2 when missing)
# ---------------------------------------------------------------------------
$envFail = $false
if (Test-Path -LiteralPath $script:ExeFile) {
    Write-Host ("[PASS] env: exe present | actual=" + $script:ExeFile)
} else {
    Write-Host ("[FAIL] env: exe present | actual=missing " + $script:ExeFile)
    $envFail = $true
}
foreach ($d in @($QtBin, $MingwBin)) {
    if (Test-Path -LiteralPath $d) {
        Write-Host ("[PASS] env: bin dir present | actual=" + $d)
    } else {
        Write-Host ("[FAIL] env: bin dir present | actual=missing " + $d)
        $envFail = $true
    }
}
if ($envFail) {
    Write-Host "[INFO] Exit code 2: environment missing (exe or Qt/MinGW bin dirs)."
    exit 2
}

# ---------------------------------------------------------------------------
# Artifacts and temp dirs
# ---------------------------------------------------------------------------
$artifactRoot = Join-Path $PSScriptRoot "_artifacts"
$unique = (Get-Date -Format "yyyyMMdd_HHmmss_fff") + "_" + $PID
$artifactDir = Join-Path $artifactRoot $unique
New-Item -ItemType Directory -Force -Path $artifactDir | Out-Null
$tmpRoot = Join-Path ([System.IO.Path]::GetTempPath()) ("jmdesk_lifecycle_" + $unique)
New-Item -ItemType Directory -Force -Path $tmpRoot | Out-Null

Write-Info ("repoRoot   = " + $repoRoot)
Write-Info ("exe        = " + $script:ExeFile)
Write-Info ("artifacts  = " + $artifactDir)
Write-Info ("temp root  = " + $tmpRoot)
Write-Info ("timeout    = " + $WindowTimeoutSec + "s")

# ---------------------------------------------------------------------------
# Win32 resize helper (user32 SetWindowPos)
# ---------------------------------------------------------------------------
$win32Src = @"
using System;
using System.Runtime.InteropServices;
public static class JmWin32Lifecycle
{
    [StructLayout(LayoutKind.Sequential)]
    public struct RECT { public int Left; public int Top; public int Right; public int Bottom; }

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool SetWindowPos(IntPtr hWnd, IntPtr hWndInsertAfter,
                                           int X, int Y, int cx, int cy, uint uFlags);

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool GetClientRect(IntPtr hWnd, out RECT lpRect);
}
"@
if (-not ("JmWin32Lifecycle" -as [type])) {
    try { Add-Type -TypeDefinition $win32Src -ErrorAction Stop }
    catch { Write-Info ("Add-Type note: " + $_.Exception.Message) }
}

$script:TranscriptOn = $false
$script:ExitCode = 1

try {
    try {
        Start-Transcript -Path (Join-Path $artifactDir "transcript.txt") -Force -ErrorAction Stop | Out-Null
        $script:TranscriptOn = $true
    } catch {
        Write-Info ("transcript disabled: " + $_.Exception.Message)
    }

    try {
        # ===================================================================
        # CASE 1: cold start
        # ===================================================================
        Write-Host ""
        Write-Host "===== CASE 1: cold start (--page home) ====="
        $c1Err = Join-Path $artifactDir "c1_cold.stderr.log"
        $c1Out = Join-Path $artifactDir "c1_cold.stdout.log"
        $p1 = Start-App -Arguments @("--page", "home") -StdErrPath $c1Err -StdOutPath $c1Out
        if ($null -eq $p1) {
            Assert-True $false "case1: process started" "process=null"
        } else {
            $w1 = Wait-Window -ProcId $p1.Id -TimeoutSec $WindowTimeoutSec
            $alive1 = Test-Alive $p1.Id
            Assert-True $alive1 "case1: process alive when window poll finished" ("alive=" + $alive1 + ";elapsedMs=" + $w1.ElapsedMs)
            Assert-True ($w1.Handle -ne 0) "case1: MainWindowHandle != 0" ("handle=" + $w1.Handle + ";elapsedMs=" + $w1.ElapsedMs)
            Assert-True ($w1.ElapsedMs -lt ($WindowTimeoutSec * 1000)) "case1: window appeared within timeout" ("elapsedMs=" + $w1.ElapsedMs + ";limitMs=" + ($WindowTimeoutSec * 1000))
            Write-Info ("case1 cold-start elapsedMs = " + $w1.ElapsedMs)
            Start-Sleep -Milliseconds 200
            $scan1 = Test-CrashLog $c1Err
            Assert-True ($scan1.Count -eq 0) "case1: stderr has no crash markers" ("hits=" + $scan1.Detail)
            $stopped1 = Stop-AppGraceful $p1.Id
            Assert-True $stopped1 "case1: Stop-Process terminated instance" ("exited=" + $stopped1)
        }

        # ===================================================================
        # CASE 2: 5 rounds start -> wait -> force-kill -> restart
        # ===================================================================
        Write-Host ""
        Write-Host "===== CASE 2: 5 rounds force-kill then restart ====="
        $c2Err0 = Join-Path $artifactDir "c2_round0.stderr.log"
        $c2Out0 = Join-Path $artifactDir "c2_round0.stdout.log"
        $cur = Start-App -Arguments @("--page", "home") -StdErrPath $c2Err0 -StdOutPath $c2Out0
        if ($null -ne $cur) {
            $w = Wait-Window -ProcId $cur.Id -TimeoutSec $WindowTimeoutSec
            Assert-True ((Test-Alive $cur.Id) -and ($w.Handle -ne 0)) "case2: round0 initial launch alive with window" ("alive=" + (Test-Alive $cur.Id) + ";handle=" + $w.Handle)

            for ($r = 1; $r -le 5; $r++) {
                $killed = Stop-AppForce $cur.Id
                Assert-True $killed ("case2: round$r force-kill terminated instance") ("exited=" + $killed)
                Start-Sleep -Milliseconds 300
                $e = Join-Path $artifactDir ("c2_round" + $r + ".stderr.log")
                $o = Join-Path $artifactDir ("c2_round" + $r + ".stdout.log")
                $p = Start-App -Arguments @("--page", "home") -StdErrPath $e -StdOutPath $o
                if ($null -eq $p) {
                    Assert-True $false ("case2: round$r restart started") "process=null"
                    break
                }
                $w = Wait-Window -ProcId $p.Id -TimeoutSec $WindowTimeoutSec
                $alive = Test-Alive $p.Id
                Assert-True $alive ("case2: round$r restarted process alive") ("alive=" + $alive + ";elapsedMs=" + $w.ElapsedMs)
                Assert-True ($w.Handle -ne 0) ("case2: round$r restarted MainWindowHandle != 0") ("handle=" + $w.Handle + ";elapsedMs=" + $w.ElapsedMs)
                Start-Sleep -Milliseconds 200
                $scan = Test-CrashLog $e
                Assert-True ($scan.Count -eq 0) ("case2: round$r stderr has no crash markers") ("hits=" + $scan.Detail)
                $cur = $p
            }
            $finalKill = Stop-AppForce $cur.Id
            Assert-True $finalKill "case2: final cleanup kill terminated instance" ("exited=" + $finalKill)
        } else {
            Assert-True $false "case2: initial launch started" "process=null"
        }

        # ===================================================================
        # CASE 3: crash scan over 3 clean rounds, unique stderr per round
        # ===================================================================
        Write-Host ""
        Write-Host "===== CASE 3: crash scan (3 rounds) ====="
        for ($r = 1; $r -le 3; $r++) {
            $e = Join-Path $artifactDir ("c3_round" + $r + ".stderr.log")
            $o = Join-Path $artifactDir ("c3_round" + $r + ".stdout.log")
            $p = Start-App -Arguments @("--page", "home") -StdErrPath $e -StdOutPath $o
            if ($null -eq $p) {
                Assert-True $false ("case3: round$r started") "process=null"
                continue
            }
            $w = Wait-Window -ProcId $p.Id -TimeoutSec $WindowTimeoutSec
            $alive = Test-Alive $p.Id
            Assert-True $alive ("case3: round$r process alive") ("alive=" + $alive + ";elapsedMs=" + $w.ElapsedMs)
            Assert-True ($w.Handle -ne 0) ("case3: round$r MainWindowHandle != 0") ("handle=" + $w.Handle)
            $stopped = Stop-AppGraceful $p.Id
            Assert-True $stopped ("case3: round$r Stop-Process terminated instance") ("exited=" + $stopped)
            Start-Sleep -Milliseconds 200
            $scan = Test-CrashLog $e
            Assert-True ($scan.Count -eq 0) ("case3: round$r stderr has no crash markers") ("hits=" + $scan.Detail)
        }

        # ===================================================================
        # CASE 4: resource sampling (runaway guards, not perf targets)
        # ===================================================================
        Write-Host ""
        Write-Host "===== CASE 4: resource sampling (5 rounds) ====="
        Write-Note "WS<2GB and Handles<10000 here are RUNAWAY GUARDS, not performance targets."
        $wsList = New-Object System.Collections.ArrayList
        $privList = New-Object System.Collections.ArrayList
        $hList = New-Object System.Collections.ArrayList
        for ($r = 1; $r -le 5; $r++) {
            $e = Join-Path $artifactDir ("c4_round" + $r + ".stderr.log")
            $o = Join-Path $artifactDir ("c4_round" + $r + ".stdout.log")
            $p = Start-App -Arguments @("--page", "home") -StdErrPath $e -StdOutPath $o
            if ($null -eq $p) {
                Assert-True $false ("case4: round$r started") "process=null"
                continue
            }
            $w = Wait-Window -ProcId $p.Id -TimeoutSec $WindowTimeoutSec
            Assert-True ((Test-Alive $p.Id) -and ($w.Handle -ne 0)) ("case4: round$r alive with window") ("alive=" + (Test-Alive $p.Id) + ";handle=" + $w.Handle)
            $s = Sample-Proc $p.Id
            if ($null -eq $s) {
                Assert-True $false ("case4: round$r sample obtained") "sample=null"
            } else {
                [void]$wsList.Add([int64]$s.WS)
                [void]$privList.Add([int64]$s.Private)
                [void]$hList.Add([int]$s.Handles)
                Assert-True ($s.WS -gt 0) ("case4: round$r WorkingSet64 > 0") ("wsBytes=" + $s.WS)
                Assert-True ($s.Private -gt 0) ("case4: round$r PrivateMemorySize64 > 0") ("privateBytes=" + $s.Private)
                Assert-True ($s.Handles -gt 0) ("case4: round$r HandleCount > 0") ("handles=" + $s.Handles)
                Assert-True ($s.WS -lt $script:TwoGB) ("case4: round$r WorkingSet64 < 2GB guard") ("wsBytes=" + $s.WS + ";limitBytes=" + $script:TwoGB)
                Assert-True ($s.Handles -lt 10000) ("case4: round$r HandleCount < 10000 guard") ("handles=" + $s.Handles + ";limit=10000")
            }
            $stopped = Stop-AppGraceful $p.Id
            Assert-True $stopped ("case4: round$r Stop-Process terminated instance") ("exited=" + $stopped)
        }
        if ($wsList.Count -gt 0) {
            $wsMin = ($wsList | Measure-Object -Minimum).Minimum
            $wsMax = ($wsList | Measure-Object -Maximum).Maximum
            $pvMin = ($privList | Measure-Object -Minimum).Minimum
            $pvMax = ($privList | Measure-Object -Maximum).Maximum
            $hMin = ($hList | Measure-Object -Minimum).Minimum
            $hMax = ($hList | Measure-Object -Maximum).Maximum
            Write-Info ("case4 WorkingSet64 bytes: min=" + $wsMin + " max=" + $wsMax)
            Write-Info ("case4 PrivateMemorySize64 bytes: min=" + $pvMin + " max=" + $pvMax)
            Write-Info ("case4 HandleCount: min=" + $hMin + " max=" + $hMax)
        } else {
            Write-Info "case4 no samples collected; min/max unavailable."
        }

        # ===================================================================
        # CASE 5: concurrent launch (3 instances, isolated config/data)
        # ===================================================================
        Write-Host ""
        Write-Host "===== CASE 5: concurrent launch (3 instances) ====="
        Write-Note "Single-instance is NOT implemented; uniqueness of the instance is NOT asserted."
        $conc = New-Object System.Collections.ArrayList
        for ($i = 1; $i -le 3; $i++) {
            $cfg = Join-Path $tmpRoot ("conc" + $i + "\cfg")
            $dat = Join-Path $tmpRoot ("conc" + $i + "\data")
            New-Item -ItemType Directory -Force -Path $cfg | Out-Null
            New-Item -ItemType Directory -Force -Path $dat | Out-Null
            $env:JM_UI_CONFIG = $cfg
            $env:JM_DATA_DIR = $dat
            $e = Join-Path $artifactDir ("c5_inst" + $i + ".stderr.log")
            $o = Join-Path $artifactDir ("c5_inst" + $i + ".stdout.log")
            $p = Start-App -Arguments @("--page", "home") -StdErrPath $e -StdOutPath $o
            # Restore immediately after spawn; the child already inherited the values.
            Set-EnvOrClear "JM_UI_CONFIG" $snapCfg
            Set-EnvOrClear "JM_DATA_DIR" $snapData
            if ($null -eq $p) {
                Assert-True $false ("case5: instance$i spawned") "process=null"
                continue
            }
            [void]$conc.Add([pscustomobject]@{ Index = $i; Proc = $p; Pid = [int]$p.Id; Err = $e })
        }
        foreach ($c in $conc) {
            if (Test-Alive $c.Pid) {
                $w = Wait-Window -ProcId $c.Pid -TimeoutSec $WindowTimeoutSec
                Assert-True ((Test-Alive $c.Pid) -and ($w.Handle -ne 0)) ("case5: instance" + $c.Index + " alive with window") ("alive=" + (Test-Alive $c.Pid) + ";handle=" + $w.Handle)
            } else {
                Assert-True $false ("case5: instance" + $c.Index + " alive with window") "alive=False;handle=0"
            }
        }
        $aliveCount = 0
        foreach ($c in $conc) { if (Test-Alive $c.Pid) { $aliveCount++ } }
        Assert-True ($aliveCount -eq 3) "case5: all 3 processes alive concurrently" ("alive=" + $aliveCount + "/3")
        $concKills = 0
        foreach ($c in $conc) { if (Stop-AppForce $c.Pid) { $concKills++ } }
        Assert-True ($concKills -eq $conc.Count) "case5: all concurrent instances force-killed" ("killed=" + $concKills + "/" + $conc.Count)

        # ===================================================================
        # CASE 6: resize while running (user32 SetWindowPos)
        # ===================================================================
        Write-Host ""
        Write-Host "===== CASE 6: resize while running ====="
        $c6Err = Join-Path $artifactDir "c6_resize.stderr.log"
        $c6Out = Join-Path $artifactDir "c6_resize.stdout.log"
        $p6 = Start-App -Arguments @("--page", "home") -StdErrPath $c6Err -StdOutPath $c6Out
        if ($null -eq $p6) {
            Assert-True $false "case6: process started" "process=null"
        } else {
            $w6 = Wait-Window -ProcId $p6.Id -TimeoutSec $WindowTimeoutSec
            Assert-True ((Test-Alive $p6.Id) -and ($w6.Handle -ne 0)) "case6: alive with window before resize" ("alive=" + (Test-Alive $p6.Id) + ";handle=" + $w6.Handle)
            $hwnd = [IntPtr]([int64]$w6.Handle)
            $flags = [uint32]([uint32]2 -bor [uint32]4 -bor [uint32]16)  # SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE
            $ok800 = $false
            $ok1280 = $false
            if ($hwnd -ne [IntPtr]::Zero) {
                $ok800 = [JmWin32Lifecycle]::SetWindowPos($hwnd, [IntPtr]::Zero, 0, 0, 800, 600, $flags)
            }
            Start-Sleep -Milliseconds 500
            $h800 = Get-WindowHandle $p6.Id
            $alive800 = Test-Alive $p6.Id
            $rect800 = New-Object 'JmWin32Lifecycle+RECT'
            $got800 = $false
            if ($hwnd -ne [IntPtr]::Zero) { $got800 = [JmWin32Lifecycle]::GetClientRect($hwnd, [ref]$rect800) }
            $cw800 = 0; $ch800 = 0
            if ($got800) { $cw800 = $rect800.Right - $rect800.Left; $ch800 = $rect800.Bottom - $rect800.Top }
            Assert-True $ok800 "case6: SetWindowPos 800x600 returned true" ("ok=" + $ok800)
            Assert-True $alive800 "case6: process alive after 800x600 resize" ("alive=" + $alive800)
            Assert-True ($h800 -ne 0) "case6: MainWindowHandle != 0 after 800x600" ("handle=" + $h800)
            Write-Info ("case6 after 800x600: client=" + $cw800 + "x" + $ch800)

            if ($hwnd -ne [IntPtr]::Zero) {
                $ok1280 = [JmWin32Lifecycle]::SetWindowPos($hwnd, [IntPtr]::Zero, 0, 0, 1280, 800, $flags)
            }
            Start-Sleep -Milliseconds 500
            $h1280 = Get-WindowHandle $p6.Id
            $alive1280 = Test-Alive $p6.Id
            $rect1280 = New-Object 'JmWin32Lifecycle+RECT'
            $got1280 = $false
            if ($hwnd -ne [IntPtr]::Zero) { $got1280 = [JmWin32Lifecycle]::GetClientRect($hwnd, [ref]$rect1280) }
            $cw1280 = 0; $ch1280 = 0
            if ($got1280) { $cw1280 = $rect1280.Right - $rect1280.Left; $ch1280 = $rect1280.Bottom - $rect1280.Top }
            Assert-True $ok1280 "case6: SetWindowPos 1280x800 returned true" ("ok=" + $ok1280)
            Assert-True $alive1280 "case6: process alive after 1280x800 resize" ("alive=" + $alive1280)
            Assert-True ($h1280 -ne 0) "case6: MainWindowHandle != 0 after 1280x800" ("handle=" + $h1280)
            Write-Info ("case6 after 1280x800: client=" + $cw1280 + "x" + $ch1280)

            Start-Sleep -Milliseconds 200
            $scan6 = Test-CrashLog $c6Err
            Assert-True ($scan6.Count -eq 0) "case6: stderr has no crash markers" ("hits=" + $scan6.Detail)
            $stopped6 = Stop-AppGraceful $p6.Id
            Assert-True $stopped6 "case6: Stop-Process terminated instance" ("exited=" + $stopped6)
        }

        # ===================================================================
        # CASE 7: DPI (QT_SCALE_FACTOR=1.5)
        # ===================================================================
        Write-Host ""
        Write-Host "===== CASE 7: DPI QT_SCALE_FACTOR=1.5 ====="
        $c7Err = Join-Path $artifactDir "c7_dpi.stderr.log"
        $c7Out = Join-Path $artifactDir "c7_dpi.stdout.log"
        $env:QT_SCALE_FACTOR = "1.5"
        $p7 = Start-App -Arguments @("--page", "home") -StdErrPath $c7Err -StdOutPath $c7Out
        Set-EnvOrClear "QT_SCALE_FACTOR" $snapScale
        if ($null -eq $p7) {
            Assert-True $false "case7: process started" "process=null"
        } else {
            $w7 = Wait-Window -ProcId $p7.Id -TimeoutSec $WindowTimeoutSec
            $alive7 = Test-Alive $p7.Id
            Assert-True $alive7 "case7: process alive with QT_SCALE_FACTOR=1.5" ("alive=" + $alive7 + ";elapsedMs=" + $w7.ElapsedMs)
            Assert-True ($w7.Handle -ne 0) "case7: MainWindowHandle != 0 at 1.5 scale" ("handle=" + $w7.Handle)
            Start-Sleep -Milliseconds 200
            $scan7 = Test-CrashLog $c7Err
            Assert-True ($scan7.Count -eq 0) "case7: stderr has no crash markers" ("hits=" + $scan7.Detail)
            $stopped7 = Stop-AppGraceful $p7.Id
            Assert-True $stopped7 "case7: Stop-Process terminated instance" ("exited=" + $stopped7)
        }
    } catch {
        $script:FailCount++
        $script:AnyFail = $true
        Write-Host ("[FAIL] unexpected error | actual=" + $_.Exception.Message)
    } finally {
        # -------------------------------------------------------------------
        # Cleanup: force-kill all tracked pids, delete temp dirs, restore env.
        # -------------------------------------------------------------------
        Write-Host ""
        Write-Info "cleanup: force-killing any remaining tracked pids"
        foreach ($tracked in $script:Pids) {
            if (Test-Alive ([int]$tracked)) {
                try { Stop-Process -Id ([int]$tracked) -Force -ErrorAction SilentlyContinue } catch { }
            }
        }
        Start-Sleep -Milliseconds 300

        Set-EnvOrClear "JM_UI_CONFIG" $snapCfg
        Set-EnvOrClear "JM_DATA_DIR" $snapData
        Set-EnvOrClear "QT_SCALE_FACTOR" $snapScale
        if ($null -ne $script:OrigPath) { $env:PATH = $script:OrigPath }

        if (Test-Path -LiteralPath $tmpRoot) {
            try { Remove-Item -LiteralPath $tmpRoot -Recurse -Force -ErrorAction Stop }
            catch { Write-Info ("cleanup: could not remove temp root: " + $_.Exception.Message) }
        }
    }

    Write-Host ""
    Write-Host ("[SUMMARY] pass=" + $script:PassCount + " fail=" + $script:FailCount + " artifacts=" + $artifactDir)
    if ($script:AnyFail) { $script:ExitCode = 1 } else { $script:ExitCode = 0 }
} finally {
    if ($script:TranscriptOn) {
        try { Stop-Transcript | Out-Null } catch { }
    }
}

exit $script:ExitCode