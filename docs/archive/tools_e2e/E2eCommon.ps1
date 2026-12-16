# ARCHIVED 2026-12-15 (B-09): 本文件已退役归档，仅作历史参考，禁止作为测试资产运行。
# 退役原因与残留问题见 docs/archive/tools_e2e/README.md。

# E2eCommon.ps1 - shared harness for JMComic-qt desktop E2E stability tests.
# ASCII only. PowerShell 5.1 compatible.
$ErrorActionPreference = 'Stop'

$script:E2eRepo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$script:E2eExe  = Join-Path $script:E2eRepo 'cpp\shell\ui\build\jmcomic_ui.exe'
# RETIRED TARGET GUARD (2026-12-10): cpp/shell/ui was deleted in fe75526 and the
# remaining jmcomic_ui.exe is a zombie binary. Running this plan would still
# rewrite the user's real ui.ini (font size / proxy node / download dir), so
# refuse unless the operator explicitly opts in. The supported gate is
# `jmcomic_qml.exe --regress` plus tools/regress_matrix.ps1.
if (-not $env:JM_E2E_ALLOW_ZOMBIE) {
    throw "tools/e2e is retired: cpp/shell/ui was deleted. Use --regress / regress_matrix.ps1. Set JM_E2E_ALLOW_ZOMBIE=1 only for forensic replay."
}
$script:E2eUtil = Join-Path $script:E2eRepo 'tools\e2e'
$script:E2eData = Join-Path $script:E2eUtil 'testdata'
$script:E2eRuns = Join-Path $script:E2eRepo '.workbuddy\e2e\run'
$script:QtBin   = 'C:\Qt\6.12.0\mingw_64\bin'
$script:MingwBin= 'C:\Qt\Tools\mingw1310_64\bin'

Add-Type -AssemblyName System.Drawing -ErrorAction SilentlyContinue

if (-not ('E2eWin32Helper' -as [type])) {
    Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
using System.Text;

public class E2eWin32Helper {
    public delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumWindowsProc cb, IntPtr lParam);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr hWnd, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hWnd);
    [DllImport("user32.dll", SetLastError = true)] public static extern IntPtr SendMessageTimeoutW(IntPtr hWnd, uint msg, IntPtr w, IntPtr l, uint flags, uint timeout, out IntPtr result);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr hWnd, uint msg, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr hWnd, out RECT r);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);
    [DllImport("user32.dll")] public static extern IntPtr SetFocus(IntPtr hWnd);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left; public int Top; public int Right; public int Bottom; }

    public static IntPtr FindWindowForProcess(uint pid) {
        IntPtr found = IntPtr.Zero;
        EnumWindows(delegate(IntPtr h, IntPtr l) {
            uint p; GetWindowThreadProcessId(h, out p);
            if (p != pid) return true;
            var sb = new StringBuilder(512); GetWindowTextW(h, sb, 512);
            string t = sb.ToString();
            if (t.IndexOf("JMComic") >= 0) { found = h; return false; }
            // 只把"可见窗口"当候选：Qt 会创建隐藏的内部消息窗口，CLI 用例里
            // 把那种窗口当主窗口去 ping 会得到超时，被误判成 UI 卡顿。
            if (IsWindowVisible(h) && found == IntPtr.Zero) found = h;
            return true;
        }, IntPtr.Zero);
        return found;
    }
    public static long PingLatency(IntPtr h, uint timeoutMs) {
        if (h == IntPtr.Zero) return -2;
        IntPtr res;
        var sw = System.Diagnostics.Stopwatch.StartNew();
        IntPtr ok = SendMessageTimeoutW(h, 0x0000, IntPtr.Zero, IntPtr.Zero, 0x0003, timeoutMs, out res);
        sw.Stop();
        if (ok == IntPtr.Zero) return -1;
        return sw.ElapsedMilliseconds;
    }
    public static int[] ClientSize(IntPtr h) {
        RECT r;
        if (!GetClientRect(h, out r)) return new int[] { 0, 0 };
        return new int[] { r.Right - r.Left, r.Bottom - r.Top };
    }
    public static bool Click(IntPtr h, int x, int y) {
        IntPtr lp = (IntPtr)((y << 16) | (x & 0xFFFF));
        bool a = PostMessageW(h, 0x0201, (IntPtr)1, lp);
        System.Threading.Thread.Sleep(12);
        bool b = PostMessageW(h, 0x0202, IntPtr.Zero, lp);
        return a && b;
    }
    public static bool KeyPress(IntPtr h, int vk) {
        bool a = PostMessageW(h, 0x0100, (IntPtr)vk, (IntPtr)1);
        System.Threading.Thread.Sleep(8);
        bool b = PostMessageW(h, 0x0101, (IntPtr)vk, (IntPtr)unchecked((int)0xC0000001));
        return a && b;
    }
    public static bool Activate(IntPtr h) {
        if (h == IntPtr.Zero) return false;
        ShowWindow(h, 5);
        SetForegroundWindow(h);
        SetFocus(h);
        return true;
    }
    public static bool CloseWindow(IntPtr h) { return PostMessageW(h, 0x0010, IntPtr.Zero, IntPtr.Zero); }
}
"@ -Language CSharp | Out-Null
}

function Ensure-E2eDirs {
    if (-not (Test-Path $script:E2eRuns)) { New-Item -ItemType Directory -Force -Path $script:E2eRuns | Out-Null }
}

function Read-TextUtf8([string]$path) {
    if (-not (Test-Path $path)) { return '' }
    try { return [System.IO.File]::ReadAllText($path, [System.Text.Encoding]::UTF8) } catch { return '' }
}

function Write-TextUtf8([string]$path, [string]$text) {
    $enc = New-Object System.Text.UTF8Encoding($false)
    [System.IO.File]::WriteAllText($path, $text, $enc)
}

function Stop-E2eStale {
    $procs = @(Get-Process -Name 'jmcomic_ui' -ErrorAction SilentlyContinue)
    foreach ($p in $procs) {
        try { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue } catch { }
    }
    if ($procs.Count -gt 0) { Start-Sleep -Milliseconds 800 }
    return $procs.Count
}

function Get-NvGpuSample {
    $out = @{ Util = -1.0; MemMB = -1.0 }
    try {
        $raw = & nvidia-smi --query-gpu=utilization.gpu,memory.used --format=csv,noheader,nounits -i 0 2>$null
        if ($raw) {
            $parts = ($raw -join '') -split ','
            if ($parts.Count -ge 2) {
                $out.Util = [double]($parts[0].Trim())
                $out.MemMB = [double]($parts[1].Trim())
            }
        }
    } catch { }
    return $out
}

function ConvertTo-Percentile([double[]]$values, [double]$p) {
    if ($values.Count -eq 0) { return -1.0 }
    $sorted = @($values | Sort-Object)
    if ($sorted.Count -eq 1) { return $sorted[0] }
    $idx = [int][math]::Floor(($sorted.Count - 1) * $p)
    return [double]$sorted[$idx]
}

function Get-LinearSlope([double[]]$tSec, [double[]]$y) {
    $n = $tSec.Count
    if ($n -lt 5) { return 0.0 }
    $sumX = 0.0; $sumY = 0.0; $sumXY = 0.0; $sumXX = 0.0
    for ($i = 0; $i -lt $n; $i++) {
        $sumX += $tSec[$i]; $sumY += $y[$i]
        $sumXY += $tSec[$i] * $y[$i]; $sumXX += $tSec[$i] * $tSec[$i]
    }
    $den = ($n * $sumXX) - ($sumX * $sumX)
    if ([math]::Abs($den) -lt 0.000001) { return 0.0 }
    return (($n * $sumXY) - ($sumX * $sumY)) / $den
}

function Get-LogAnalysis([string]$text) {
    $r = @{
        FatalCount = 0; ErrorCount = 0; WarnCount = 0
        CrashMarkers = @(); PassFailLines = @(); KeyLines = @()
        Lines = 0
    }
    if ([string]::IsNullOrEmpty($text)) { return $r }
    $lines = $text -split '\r?\n'
    $r.Lines = $lines.Count
    $crashRe = 'FATAL|terminate called|std::bad_alloc|bad_alloc|Access violation|Assertion failed|assertion .* failed|pure virtual|QThread: Destroyed|SIGSEGV|SEGV'
    $pfRe = 'PASS|FAIL|pass=|fail=|done|zoom=|exit='
    foreach ($ln in $lines) {
        if ($ln -match $crashRe) { $r.CrashMarkers += $ln.Trim() }
        if ($ln -match '\sE\s') { $r.ErrorCount++ }
        elseif ($ln -match '\sW\s') { $r.WarnCount++ }
        if ($ln -match $crashRe) { $r.FatalCount++ }
        if ($ln -match $pfRe) { if ($r.PassFailLines.Count -lt 200) { $r.PassFailLines += $ln.Trim() } }
        if ($ln -match 'sr-backend:|sr-upscale:|sr-bench:|backend=|reader-sr:|homeRows|reader-touch done|reader-parity done|progressive-selftest: pass') {
            if ($r.KeyLines.Count -lt 100) { $r.KeyLines += $ln.Trim() }
        }
    }
    return $r
}

function Test-PngNonBlank([string]$path) {
    $r = @{ Exists = $false; Bytes = 0; Ok = $false; StdDev = -1.0; Colors = 0; Msg = '' }
    if (-not (Test-Path $path)) { $r.Msg = 'missing'; return $r }
    $r.Exists = $true
    $r.Bytes = (Get-Item $path).Length
    if ($r.Bytes -lt 1500) { $r.Msg = 'too-small'; return $r }
    try {
        $bmp = New-Object System.Drawing.Bitmap($path)
        $w = $bmp.Width; $h = $bmp.Height
        $vals = New-Object System.Collections.ArrayList
        $colors = @{}
        $stepX = [math]::Max(1, [int]($w / 24)); $stepY = [math]::Max(1, [int]($h / 24))
        for ($y = 0; $y -lt $h; $y += $stepY) {
            for ($x = 0; $x -lt $w; $x += $stepX) {
                $c = $bmp.GetPixel($x, $y)
                $lum = 0.299 * $c.R + 0.587 * $c.G + 0.114 * $c.B
                [void]$vals.Add($lum)
                $key = "$($c.R),$($c.G),$($c.B)"
                $colors[$key] = 1
            }
        }
        $bmp.Dispose()
        $r.Colors = $colors.Count
        $mean = ($vals | Measure-Object -Average).Average
        $sq = 0.0
        foreach ($v in $vals) { $sq += ($v - $mean) * ($v - $mean) }
        $r.StdDev = [math]::Round([math]::Sqrt($sq / [math]::Max(1, $vals.Count)), 2)
        $r.Ok = ($r.Colors -ge 8) -and ($r.StdDev -ge 3.0)
        if (-not $r.Ok) { $r.Msg = 'low-variance' }
    } catch {
        $r.Msg = "decode-error: $($_.Exception.Message)"
    }
    return $r
}

function Get-CrashEvents([datetime]$start, [string]$exeName) {
    $list = New-Object System.Collections.ArrayList
    try {
        $ev = Get-WinEvent -FilterHashtable @{ LogName = 'Application'; StartTime = $start; Id = 1000, 1001 } -ErrorAction SilentlyContinue
        foreach ($e in $ev) {
            $m = $e.Message
            if ($m -and ($m -match [regex]::Escape($exeName))) {
                [void]$list.Add([pscustomobject]@{ Id = $e.Id; Time = $e.TimeCreated.ToString('s'); Provider = $e.ProviderName })
            }
        }
    } catch { }
    return $list.ToArray()
}

function New-E2eCaseResult {
    return @{
        name = ''; group = ''; runId = ''; args = @(); env = @{}
        startedAt = ''; endedAt = ''; wallSec = 0.0
        exitCode = $null; expectedExitCodes = @(); timedOut = $false; hung = $false
        killed = $false; gracefulClose = $false; forcedKill = $false
        crashed = $false; crashEvents = @(); crashExit = $false
        samples = 0; cpuAvg = -1.0; cpuPeak = -1.0; cpuP95 = -1.0; cpuTailAvg = -1.0
        rssAvgMb = -1.0; rssPeakMb = -1.0; privPeakMb = -1.0
        threadsPeak = 0; handlesPeak = 0
        uiP50 = -1.0; uiP95 = -1.0; uiMax = -1.0; uiStalls = 0
        gpuUtilAvg = -1.0; gpuUtilPeak = -1.0; gpuMemPeakMb = -1.0
        gpuMemBeforeMb = -1.0; gpuMemAfterMb = -1.0
        rssSlopeMbPerMin = 0.0
        stressSteps = 0; stressP95 = -1.0; stressMax = -1.0; stressStallRatio = -1.0
        fatalCount = 0; errorCount = 0; warnCount = 0; crashMarkers = @(); passFailLines = @(); keyLines = @()
        shotPath = ''; shotOk = $false; shotBytes = 0; shotStdDev = -1.0
        verdict = 'FAIL'; reasons = @(); metricsNote = ''
        logTail = ''
        artifacts = @()
    }
}

function Invoke-E2eCase {
    param(
        [Parameter(Mandatory = $true)][string]$Name,
        [string]$Group = 'misc',
        [string[]]$AppArgs = @(),
        [hashtable]$Env = @{},
        [int]$TimeoutSec = 120,
        [int]$SampleMs = 500,
        [int[]]$ExpectedExitCodes = @(0),
        [string]$RequireLogRegex = '',
        [string]$ShotPath = '',
        [switch]$RequireShot,
        [double]$MaxUiP95 = -1,
        [double]$MaxUiMax = -1,
        [double]$MinUiSamples = 1,
        [double]$MaxRssPeakMb = -1,
        [double]$MaxRssSlope = -1,
        [double]$RssSlopeWarmupFrac = 0.2,
        [double]$MaxCpuAvg = -1,
        [double]$MaxCpuTailAvg = -1,
        [double]$MaxStressP95 = -1,
        [double]$MaxStressMaxMs = -1,
        [double]$MaxStressStallRatio = -1,
        [double]$CpuWarmupFrac = 0.0,
        [int]$UiWarmupMs = 3000,
        [string]$Action = 'none',
        [int[]]$ActionKeys = @(0x22),
        [int]$ActionIntervalMs = 60,
        [int]$ActionCount = 0,
        [int]$ActionStartMs = 1500,
        [int]$KillAtMs = 0,
        [int]$CloseAtMs = 0,
        [switch]$ExpectedKill,
        [string]$RunId = 'adhoc',
        [switch]$SkipGpu
    )
    Ensure-E2eDirs
    if (-not (Test-Path $script:E2eExe)) { throw "missing exe: $($script:E2eExe)" }
    $caseDir = Join-Path (Join-Path $script:E2eRuns $RunId) ('results\' + $Group + '_' + $Name)
    New-Item -ItemType Directory -Force -Path $caseDir | Out-Null
    $errPath = Join-Path $caseDir 'stderr.log'
    $outPath = Join-Path $caseDir 'stdout.log'
    $csvPath = Join-Path $caseDir 'samples.csv'
    $jsonPath = Join-Path $caseDir 'case.json'
    Write-Host ("[case] {0}_{1} start" -f $Group, $Name)

    [void](Stop-E2eStale)
    $res = New-E2eCaseResult
    $res.name = $Name; $res.group = $Group; $res.runId = $RunId
    $res.args = $AppArgs; $res.env = $Env; $res.expectedExitCodes = $ExpectedExitCodes
    $res.shotPath = $ShotPath
    $gpuBefore = @{ Util = -1.0; MemMB = -1.0 }
    if (-not $SkipGpu) { $gpuBefore = Get-NvGpuSample; $res.gpuMemBeforeMb = $gpuBefore.MemMB }

    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $script:E2eExe
    $argLine = ''
    foreach ($a in $AppArgs) {
        if ($a -match '[\s"]') { $argLine += '"' + ($a -replace '"', '\"') + '" ' } else { $argLine += $a + ' ' }
    }
    $psi.Arguments = $argLine.Trim()
    $psi.WorkingDirectory = $script:E2eRepo
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.RedirectStandardError = $true
    $psi.RedirectStandardOutput = $true
    $psi.EnvironmentVariables['PATH'] = $script:QtBin + ';' + $script:MingwBin + ';' + $psi.EnvironmentVariables['PATH']
    foreach ($k in $Env.Keys) { $psi.EnvironmentVariables[$k] = [string]$Env[$k] }

    $startTime = Get-Date
    $res.startedAt = $startTime.ToString('s')
    $proc = New-Object System.Diagnostics.Process
    $proc.StartInfo = $psi
    try {
        [void]$proc.Start()
    } catch {
        $res.reasons += "launch-failed: $($_.Exception.Message)"
        $res.verdict = 'FAIL'
        $res.endedAt = (Get-Date).ToString('s')
        Write-TextUtf8 $jsonPath ($res | ConvertTo-Json -Depth 8)
        return $res
    }
    $errTask = $proc.StandardError.ReadToEndAsync()
    $outTask = $proc.StandardOutput.ReadToEndAsync()

    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $hwnd = [IntPtr]::Zero
    $hwndAttempts = 0
    $samples = New-Object System.Collections.ArrayList
    $actionIndex = 0
    $nextActionAt = $ActionStartMs
    $lastCpu = 0.0
    $lastWall = 0.0
    $cpuVals = New-Object System.Collections.ArrayList
    $rssVals = New-Object System.Collections.ArrayList
    $tVals = New-Object System.Collections.ArrayList
    $uiVals = New-Object System.Collections.ArrayList
    $gpuUtilVals = New-Object System.Collections.ArrayList
    $gpuMemVals = New-Object System.Collections.ArrayList
    $privPeak = 0.0; $handlePeak = 0; $threadPeak = 0
    $timedOut = $false; $killed = $false; $closed = $false
    $tick = 0
    $logicalCpu = [Environment]::ProcessorCount

    while ($true) {
        $exited = $false
        try { $exited = $proc.HasExited } catch { $exited = $true }
        if ($exited) { break }
        $elapsedMs = $sw.ElapsedMilliseconds
        if ($elapsedMs -gt ($TimeoutSec * 1000)) { $timedOut = $true; break }
        if ($KillAtMs -gt 0 -and $elapsedMs -ge $KillAtMs) {
            try { Stop-Process -Id $proc.Id -Force -ErrorAction Stop; $killed = $true } catch { }
            Start-Sleep -Milliseconds 300
            break
        }
        if ($CloseAtMs -gt 0 -and (-not $closed) -and $elapsedMs -ge $CloseAtMs) {
            $closed = $true
            if ($hwnd -eq [IntPtr]::Zero) { $hwnd = [E2eWin32Helper]::FindWindowForProcess([uint32]$proc.Id) }
            if ($hwnd -ne [IntPtr]::Zero) { [void][E2eWin32Helper]::CloseWindow($hwnd) }
            else { try { Stop-Process -Id $proc.Id -Force } catch { }; $killed = $true }
        }
        if ($hwnd -eq [IntPtr]::Zero -and $hwndAttempts -lt 60) {
            $hwndAttempts++
            $hwnd = [E2eWin32Helper]::FindWindowForProcess([uint32]$proc.Id)
        }
        if ($Action -ne 'none' -and $actionCount -gt 0 -and $actionIndex -lt $ActionCount -and $elapsedMs -ge $nextActionAt -and $hwnd -ne [IntPtr]::Zero) {
            if ($actionIndex -eq 0) { [void][E2eWin32Helper]::Activate($hwnd) }
            if ($Action -eq 'click' -or $Action -eq 'mix') {
                if ($Action -eq 'click' -or ($actionIndex % 3) -ne 2) {
                    $sz = [E2eWin32Helper]::ClientSize($hwnd)
                    if ($sz[0] -gt 10 -and $sz[1] -gt 10) {
                        $fx = 0.8
                        if (($actionIndex % 2) -eq 1) { $fx = 0.6 }
                        [void][E2eWin32Helper]::Click($hwnd, [int]($sz[0] * $fx), [int]($sz[1] * 0.5))
                    }
                } else {
                    $vk = $ActionKeys[$actionIndex % $ActionKeys.Count]
                    [void][E2eWin32Helper]::KeyPress($hwnd, $vk)
                }
            } elseif ($Action -eq 'key') {
                $vk = $ActionKeys[$actionIndex % $ActionKeys.Count]
                [void][E2eWin32Helper]::KeyPress($hwnd, $vk)
            }
            $actionIndex++
            $nextActionAt = $elapsedMs + $ActionIntervalMs
        }
        $s = @{ T = [math]::Round($sw.Elapsed.TotalSeconds, 2); Cpu = -1.0; Rss = -1.0; Priv = -1.0; Thr = 0; Hnd = 0; Ui = -2; Gpu = -1.0; GpuMem = -1.0 }
        try {
            $proc.Refresh()
            $cpuMs = $proc.TotalProcessorTime.TotalMilliseconds
            $wallMs = $sw.Elapsed.TotalMilliseconds
            if ($wallMs -gt 100) {
                if ($lastWall -le 0) { $cpuPct = ($cpuMs / $wallMs) * 100.0 / $logicalCpu }
                else { $cpuPct = (($cpuMs - $lastCpu) / ($wallMs - $lastWall)) * 100.0 / $logicalCpu }
                if ($cpuPct -lt 0) { $cpuPct = 0 }
                $s.Cpu = [math]::Round($cpuPct, 2)
                [void]$cpuVals.Add($cpuPct)
            }
            $lastCpu = $cpuMs; $lastWall = $wallMs
            $s.Rss = [math]::Round($proc.WorkingSet64 / 1MB, 1)
            $s.Priv = [math]::Round($proc.PrivateMemorySize64 / 1MB, 1)
            try { $s.Thr = $proc.Threads.Count } catch { }
            try { $s.Hnd = $proc.HandleCount } catch { }
            if ($s.Rss -gt 0) { [void]$rssVals.Add($s.Rss); [void]$tVals.Add($sw.Elapsed.TotalSeconds) }
            if ($s.Priv -gt $privPeak) { $privPeak = $s.Priv }
            if ($s.Thr -gt $threadPeak) { $threadPeak = $s.Thr }
            if ($s.Hnd -gt $handlePeak) { $handlePeak = $s.Hnd }
        } catch { }
        if ($hwnd -ne [IntPtr]::Zero -and $elapsedMs -ge $UiWarmupMs) {
            $ui = [E2eWin32Helper]::PingLatency($hwnd, [uint32]1000)
            $s.Ui = $ui
            if ($ui -ge 0) { [void]$uiVals.Add([double]$ui) }
        }
        if (-not $SkipGpu -and ($tick % 2) -eq 0) {
            $g = Get-NvGpuSample
            $s.Gpu = $g.Util; $s.GpuMem = $g.MemMB
            if ($g.Util -ge 0) { [void]$gpuUtilVals.Add($g.Util) }
            if ($g.MemMB -ge 0) { [void]$gpuMemVals.Add($g.MemMB) }
        }
        [void]$samples.Add([pscustomobject]$s)
        $tick++
        Start-Sleep -Milliseconds $SampleMs
    }

    $res.timedOut = $timedOut
    if ($timedOut) {
        $res.hung = $true
        try { Stop-Process -Id $proc.Id -Force -ErrorAction Stop; $res.forcedKill = $true } catch { }
    }
    if ($killed) { $res.killed = $true }
    if ($closed) { $res.gracefulClose = $true }
    $exitedOk = $false
    try { $exitedOk = $proc.WaitForExit(15000) } catch { $exitedOk = $true }
    if (-not $exitedOk) {
        try { Stop-Process -Id $proc.Id -Force -ErrorAction Stop; $res.forcedKill = $true } catch { }
        try { [void]$proc.WaitForExit(8000) } catch { }
    }
    $res.wallSec = [math]::Round($sw.Elapsed.TotalSeconds, 2)
    $res.endedAt = (Get-Date).ToString('s')
    try { $res.exitCode = $proc.ExitCode } catch { $res.exitCode = $null }
    $stderr = ''
    $stdout = ''
    try { $stderr = $errTask.Result } catch { }
    try { $stdout = $outTask.Result } catch { }
    Write-TextUtf8 $errPath $stderr
    Write-TextUtf8 $outPath $stdout
    $res.logTail = (($stderr -split '\r?\n') | Select-Object -Last 12) -join ([char]10)

    if (-not $SkipGpu) {
        Start-Sleep -Milliseconds 700
        $gpuAfter = Get-NvGpuSample
        $res.gpuMemAfterMb = $gpuAfter.MemMB
    }
    $res.samples = $samples.Count
    if ($samples.Count -gt 0) {
        ($samples | Export-Csv -Path $csvPath -NoTypeInformation -Encoding UTF8)
    }
    if ($cpuVals.Count -gt 0) {
        $arr = [double[]]$cpuVals.ToArray()
        $res.cpuAvg = [math]::Round((($arr | Measure-Object -Average).Average), 2)
        $res.cpuPeak = [math]::Round((($arr | Measure-Object -Maximum).Maximum), 2)
        $res.cpuP95 = [math]::Round((ConvertTo-Percentile $arr 0.95), 2)
        if ($CpuWarmupFrac -gt 0 -and $arr.Count -gt 10) {
            $skip = [int][math]::Floor($arr.Count * $CpuWarmupFrac)
            $tailVals = New-Object System.Collections.ArrayList
            for ($i = $skip; $i -lt $arr.Count; $i++) { [void]$tailVals.Add([double]$arr[$i]) }
            if ($tailVals.Count -ge 3) { $res.cpuTailAvg = [math]::Round((($tailVals.ToArray() | Measure-Object -Average).Average), 2) }
        }
        if ($res.cpuTailAvg -lt 0) { $res.cpuTailAvg = $res.cpuAvg }
    }
    if ($rssVals.Count -gt 0) {
        $arr = [double[]]$rssVals.ToArray()
        $res.rssAvgMb = [math]::Round((($arr | Measure-Object -Average).Average), 1)
        $res.rssPeakMb = [math]::Round((($arr | Measure-Object -Maximum).Maximum), 1)
        $res.privPeakMb = [math]::Round($privPeak, 1)
        $warm = [int][math]::Floor($arr.Count * $RssSlopeWarmupFrac)
        if ($warm -lt 2) { $warm = 0 }
        $tt = New-Object System.Collections.ArrayList
        $yy = New-Object System.Collections.ArrayList
        for ($i = $warm; $i -lt $arr.Count; $i++) { [void]$tt.Add($tVals[$i] / 60.0); [void]$yy.Add($arr[$i]) }
        if ($tt.Count -ge 5 -and $res.wallSec -ge 25) {
            $res.rssSlopeMbPerMin = [math]::Round((Get-LinearSlope ([double[]]$tt.ToArray()) ([double[]]$yy.ToArray())), 2)
        } else {
            $res.rssSlopeMbPerMin = -1   # short runs: no statistical meaning
        }
    }
    $res.threadsPeak = $threadPeak
    $res.handlesPeak = $handlePeak
    # 自适应采样窗口：短用例（<6s）不能用固定 3s 预热 + 2.5s 收尾，否则窗口为空。
    $warmSec = $UiWarmupMs / 1000.0
    $tailSec = 2.5
    if ($res.wallSec -lt 8) {
        # 短用例是"启动主导"：首个窗口可见前的字体/主题/页面构建不计入交互卡顿统计，
        # 否则会把冷启动开销误判成用户交互卡顿（长用例仍按 3s 预热）。
        $warmSec = [math]::Max(3.5, $res.wallSec * 0.45)
        $tailSec = [math]::Max(0.8, $res.wallSec * 0.12)
    }
    $uiFiltered = @($samples | Where-Object {
        [double]$_.T -ge $warmSec -and [double]$_.T -le ($res.wallSec - $tailSec) -and [int]$_.Ui -ne -2
    } | ForEach-Object { [double]$_.Ui })
    if ($uiFiltered.Count -gt 0) {
        $arr = [double[]]$uiFiltered
        $res.uiP50 = [math]::Round((ConvertTo-Percentile $arr 0.5), 1)
        $res.uiP95 = [math]::Round((ConvertTo-Percentile $arr 0.95), 1)
        $res.uiMax = [math]::Round((($arr | Measure-Object -Maximum).Maximum), 1)
    }
    $res.uiStalls = @($uiFiltered | Where-Object { $_ -lt 0 }).Count
    if ($gpuUtilVals.Count -gt 0) {
        $res.gpuUtilAvg = [math]::Round((([double[]]$gpuUtilVals.ToArray() | Measure-Object -Average).Average), 1)
        $res.gpuUtilPeak = [math]::Round((([double[]]$gpuUtilVals.ToArray() | Measure-Object -Maximum).Maximum), 1)
    }
    if ($gpuMemVals.Count -gt 0) { $res.gpuMemPeakMb = [math]::Round((([double[]]$gpuMemVals.ToArray() | Measure-Object -Maximum).Maximum), 0) }

    $logStats = Get-LogAnalysis $stderr
    $res.fatalCount = $logStats.FatalCount
    $res.errorCount = $logStats.ErrorCount
    $res.warnCount = $logStats.WarnCount
    $res.crashMarkers = @($logStats.CrashMarkers)
    $res.passFailLines = @($logStats.PassFailLines)
    $res.keyLines = @($logStats.KeyLines)

    if ($stderr -match 'reader-stress: steps=(\d+) taps=\d+ zooms=\d+ page=\d+->\d+ zoom=\d+% totalMs=(\d+) p50=(\d+)ms p95=(\d+)ms max=(\d+)ms stalls200=(\d+)') {
        $res.stressSteps = [int]$Matches[1]
        $res.stressP95 = [double]$Matches[4]
        $res.stressMax = [double]$Matches[5]
        $stalls = [int]$Matches[6]
        if ($res.stressSteps -gt 0) { $res.stressStallRatio = [math]::Round($stalls / [double]$res.stressSteps, 4) }
    }
    $res.crashEvents = @(Get-CrashEvents $startTime 'jmcomic_ui')
    if ($res.crashEvents.Count -gt 0) { $res.crashed = $true }
    if ($res.exitCode -ne $null) {
        $ec = [int]$res.exitCode
        if ($ec -lt 0 -or $ec -ge 0x80000000) {
            # PowerShell 涓嶈兘鎶?-1 鐩存帴杞?uint32锛氬厛鎸?32 浣嶆棤绗﹀彿瑙ｉ噴
            $u = [uint32]([int64]$ec -band 0xFFFFFFFFL)
            if ($u -eq 0xC0000005 -or $u -eq 0xC0000409 -or $u -eq 0xC0000006 -or $u -eq 0x80000003) { $res.crashExit = $true }
        }
    }

    if ($RequireShot -and $ShotPath -ne '') {
        $shot = Test-PngNonBlank $ShotPath
        $res.shotOk = $shot.Ok; $res.shotBytes = $shot.Bytes; $res.shotStdDev = $shot.StdDev
        if ($shot.Ok) {
            $dst = Join-Path $caseDir ([System.IO.Path]::GetFileName($ShotPath))
            try { Copy-Item $ShotPath $dst -Force } catch { }
        }
    }

    $reasons = New-Object System.Collections.ArrayList
    if ($res.hung -or $res.timedOut) { [void]$reasons.Add("timeout($TimeoutSec s)") }
    if ($res.forcedKill) { [void]$reasons.Add('forced-kill') }
    if ($res.exitCode -eq $null) { [void]$reasons.Add('exit-code-missing') }
    else {
        $ec = [int]$res.exitCode
        if ($ExpectedExitCodes -notcontains $ec) {
            if (-not ($ExpectedKill -and $res.killed)) { [void]$reasons.Add("exit-code=$ec expected=$($ExpectedExitCodes -join '|')") }
        }
    }
    if ($res.crashed) { [void]$reasons.Add("windows-crash-event=$($res.crashEvents.Count)") }
    if ($res.crashExit) { [void]$reasons.Add('crash-exit-code') }
    if ($res.crashMarkers.Count -gt 0) {
        $joined = ($res.crashMarkers -join ' ; ')
        if ($joined -match 'FATAL|terminate called|bad_alloc|Access violation|Assertion failed') { [void]$reasons.Add('fatal-log-marker') }
    }
    if ($RequireLogRegex -ne '') {
        if (-not ($stderr -match $RequireLogRegex)) { [void]$reasons.Add("missing-log:$RequireLogRegex") }
    }
    if ($RequireShot -and $ShotPath -ne '' -and -not $res.shotOk) { [void]$reasons.Add("bad-screenshot(stddev=$($res.shotStdDev),bytes=$($res.shotBytes))") }
    if ($MaxUiP95 -ge 0 -and $res.uiP95 -gt $MaxUiP95) { [void]$reasons.Add("ui-p95=$($res.uiP95)>$MaxUiP95") }
    if ($MaxUiMax -ge 0 -and $res.uiMax -gt $MaxUiMax) { [void]$reasons.Add("ui-max=$($res.uiMax)>$MaxUiMax") }
    if ($res.uiStalls -gt 0) { [void]$reasons.Add("ui-stalls=$($res.uiStalls)") }
    if ($MinUiSamples -gt 0 -and -not $ExpectedKill -and $hwnd -ne [IntPtr]::Zero -and $uiFiltered.Count -lt $MinUiSamples) { [void]$reasons.Add("ui-samples=$($uiFiltered.Count)<$MinUiSamples") }
    if ($MaxRssPeakMb -ge 0 -and $res.rssPeakMb -gt $MaxRssPeakMb) { [void]$reasons.Add("rss-peak=$($res.rssPeakMb)>$MaxRssPeakMb") }
    if ($MaxRssSlope -ge 0 -and $res.rssSlopeMbPerMin -gt $MaxRssSlope) { [void]$reasons.Add("rss-slope=$($res.rssSlopeMbPerMin)>$MaxRssSlope") }
    if ($MaxCpuAvg -ge 0 -and $res.cpuAvg -gt $MaxCpuAvg) { [void]$reasons.Add("cpu-avg=$($res.cpuAvg)>$MaxCpuAvg") }
    if ($MaxCpuTailAvg -ge 0 -and $res.cpuTailAvg -gt $MaxCpuTailAvg) { [void]$reasons.Add("cpu-tail-avg=$($res.cpuTailAvg)>$MaxCpuTailAvg") }
    if ($MaxStressP95 -ge 0 -and ($res.stressP95 -lt 0 -or $res.stressP95 -gt $MaxStressP95)) { [void]$reasons.Add("stress-p95=$($res.stressP95)>$MaxStressP95") }
    if ($MaxStressMaxMs -ge 0 -and ($res.stressMax -lt 0 -or $res.stressMax -gt $MaxStressMaxMs)) { [void]$reasons.Add("stress-max=$($res.stressMax)>$MaxStressMaxMs") }
    if ($MaxStressStallRatio -ge 0 -and ($res.stressStallRatio -lt 0 -or $res.stressStallRatio -gt $MaxStressStallRatio)) { [void]$reasons.Add("stress-stall-ratio=$($res.stressStallRatio)>$MaxStressStallRatio") }
    if ($ExpectedKill -and $res.killed -and $reasons.Count -eq 1 -and $reasons[0] -eq 'forced-kill') { $reasons.Clear() }
    if ($reasons.Count -gt 0) {
        $res.reasons = @($reasons)
        $res.verdict = 'FAIL'
    } else {
        $res.verdict = 'PASS'
    }
    $res.artifacts = @($caseDir)
    Write-TextUtf8 $jsonPath ($res | ConvertTo-Json -Depth 8)
    Write-Host ("[case] {0}_{1} {2} exit={3} wall={4}s rssPeak={5}MB cpuAvg={6}% uiP95={7}ms" -f $Group, $Name, $res.verdict, $res.exitCode, $res.wallSec, $res.rssPeakMb, $res.cpuAvg, $res.uiP95)
    return $res
}

function Get-E2eConfigSnapshot {
    $cands = @(
        (Join-Path $env:APPDATA 'JMComic\JMComic'),
        (Join-Path $env:LOCALAPPDATA 'JMComic\JMComic'),
        (Join-Path $env:LOCALAPPDATA 'JMComic\JMComic\settings'),
        (Join-Path $script:E2eRepo 'cpp\shell\ui\build\config')
    )
    $out = @()
    foreach ($d in $cands) {
        if (Test-Path $d) {
            foreach ($f in @('ui.ini', 'session.ini')) {
                $p = Join-Path $d $f
                if (Test-Path $p) {
                    $out += [pscustomobject]@{ Path = $p; Bytes = (Get-Item $p).Length; Sha = (Get-FileHash $p -Algorithm SHA256).Hash; Modified = (Get-Item $p).LastWriteTime.ToString('s') }
                }
            }
        }
    }
    return $out
}

function Invoke-ParallelSrCase {
    param(
        [string]$RunId = 'adhoc',
        [int]$Count = 4,
        [string]$InputPng = '',
        [int]$TimeoutSec = 300,
        [int]$SampleMs = 1000
    )
    Ensure-E2eDirs
    $caseDir = Join-Path (Join-Path $script:E2eRuns $RunId) 'results\B_B7_parallel_sr'
    New-Item -ItemType Directory -Force -Path $caseDir | Out-Null
    [void](Stop-E2eStale)
    $res = New-E2eCaseResult
    $res.name = 'B7_parallel_sr_x4'; $res.group = 'B'; $res.runId = $RunId
    $res.startedAt = (Get-Date).ToString('s')
    $g0 = Get-NvGpuSample
    $res.gpuMemBeforeMb = $g0.MemMB
    $procs = New-Object System.Collections.ArrayList
    $errTasks = New-Object System.Collections.ArrayList
    $outTasks = New-Object System.Collections.ArrayList
    $exitCodes = New-Object System.Collections.ArrayList
    $logTexts = New-Object System.Collections.ArrayList
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    for ($i = 0; $i -lt $Count; $i++) {
        $outPng = Join-Path $caseDir ("out_$i.png")
        $psi = New-Object System.Diagnostics.ProcessStartInfo
        $psi.FileName = $script:E2eExe
        $psi.Arguments = '--sr-upscale "' + $InputPng + ',' + $outPng + '" --quiet'
        $psi.WorkingDirectory = $script:E2eRepo
        $psi.UseShellExecute = $false
        $psi.CreateNoWindow = $true
        $psi.RedirectStandardError = $true
        $psi.RedirectStandardOutput = $true
        $psi.EnvironmentVariables['PATH'] = $script:QtBin + ';' + $script:MingwBin + ';' + $psi.EnvironmentVariables['PATH']
        $p = New-Object System.Diagnostics.Process
        $p.StartInfo = $psi
        [void]$p.Start()
        [void]$procs.Add($p)
        [void]$errTasks.Add($p.StandardError.ReadToEndAsync())
        [void]$outTasks.Add($p.StandardOutput.ReadToEndAsync())
    }
    $rssVals = New-Object System.Collections.ArrayList
    $gpuUtilVals = New-Object System.Collections.ArrayList
    $gpuMemVals = New-Object System.Collections.ArrayList
    $tVals = New-Object System.Collections.ArrayList
    $timedOut = $false
    $tick = 0
    while ($true) {
        $alive = 0
        $rss = 0.0
        foreach ($p in $procs) {
            if (-not $p.HasExited) { $alive++ }
            try { $rss += $p.WorkingSet64 / 1MB } catch { }
        }
        if ($alive -eq 0) { break }
        if ($sw.ElapsedMilliseconds -gt ($TimeoutSec * 1000)) { $timedOut = $true; break }
        [void]$rssVals.Add($rss); [void]$tVals.Add($sw.Elapsed.TotalSeconds)
        if (($tick % 2) -eq 0) {
            $g = Get-NvGpuSample
            if ($g.Util -ge 0) { [void]$gpuUtilVals.Add($g.Util) }
            if ($g.MemMB -ge 0) { [void]$gpuMemVals.Add($g.MemMB) }
        }
        $tick++
        Start-Sleep -Milliseconds $SampleMs
    }
    if ($timedOut) {
        $res.timedOut = $true; $res.hung = $true
        foreach ($p in $procs) { if (-not $p.HasExited) { try { Stop-Process -Id $p.Id -Force } catch { } } }
    }
    foreach ($p in $procs) {
        $okExit = $false
        try { $okExit = $p.WaitForExit(20000) } catch { $okExit = $true }
        if (-not $okExit) { try { Stop-Process -Id $p.Id -Force; [void]$p.WaitForExit(5000) } catch { } }
    }
    $i = 0
    $nonzero = 0
    $crash = $false
    foreach ($p in $procs) {
        $code = $null
        try { $code = $p.ExitCode } catch { }
        [void]$exitCodes.Add($code)
        $txt = ''
        try { $txt = $errTasks[$i].Result } catch { }
        [void]$logTexts.Add($txt)
        if ($code -ne 0) { $nonzero++ }
        if (-not $timedOut -and $code -ne $null -and [int]$code -eq -1073741819) { $crash = $true }   # 0xC0000005 only
        $i++
    }
    $res.wallSec = [math]::Round($sw.Elapsed.TotalSeconds, 2)
    $res.endedAt = (Get-Date).ToString('s')
    $res.samples = $rssVals.Count
    if ($rssVals.Count -gt 0) {
        $arr = [double[]]$rssVals.ToArray()
        $res.rssPeakMb = [math]::Round((($arr | Measure-Object -Maximum).Maximum), 1)
        $res.rssAvgMb = [math]::Round((($arr | Measure-Object -Average).Average), 1)
        $warm = [int][math]::Floor($arr.Count * 0.2)
        $tt = New-Object System.Collections.ArrayList
        $yy = New-Object System.Collections.ArrayList
        for ($k = $warm; $k -lt $arr.Count; $k++) { [void]$tt.Add($tVals[$k] / 60.0); [void]$yy.Add($arr[$k]) }
        if ($tt.Count -ge 5) { $res.rssSlopeMbPerMin = [math]::Round((Get-LinearSlope ([double[]]$tt.ToArray()) ([double[]]$yy.ToArray())), 2) }
    }
    if ($gpuUtilVals.Count -gt 0) {
        $res.gpuUtilAvg = [math]::Round((([double[]]$gpuUtilVals.ToArray() | Measure-Object -Average).Average), 1)
        $res.gpuUtilPeak = [math]::Round((([double[]]$gpuUtilVals.ToArray() | Measure-Object -Maximum).Maximum), 1)
    }
    if ($gpuMemVals.Count -gt 0) { $res.gpuMemPeakMb = [math]::Round((([double[]]$gpuMemVals.ToArray() | Measure-Object -Maximum).Maximum), 0) }
    Start-Sleep -Milliseconds 700
    $g1 = Get-NvGpuSample
    $res.gpuMemAfterMb = $g1.MemMB
    $res.keyLines = @()
    for ($k = 0; $k -lt $logTexts.Count; $k++) {
        $tail = (($logTexts[$k] -split '\r?\n') | Where-Object { $_ -match 'sr-upscale:|sr: backend=|sr-upscale: FAIL' } | Select-Object -Last 2) -join ' | '
        $res.keyLines += ("proc{0} exit={1} {2}" -f $k, $exitCodes[$k], $tail)
        Write-TextUtf8 (Join-Path $caseDir ("proc{0}.log" -f $k)) $logTexts[$k]
    }
    $reasons = New-Object System.Collections.ArrayList
    if ($timedOut) { [void]$reasons.Add("timeout($TimeoutSec s)") }
    if ($crash) { [void]$reasons.Add('crash-exit-code') }
    if ($nonzero -gt 0 -and $nonzero -lt $Count) { [void]$reasons.Add("partial-failure($nonzero/$Count)") }
    if ($nonzero -eq $Count) {
        foreach ($t in $logTexts) { if (-not ($t -match 'sr-upscale: FAIL')) { [void]$reasons.Add('all-failed-without-clean-error') ; break } }
    }
    if ($res.rssPeakMb -gt 10240) { [void]$reasons.Add("rss-peak=$($res.rssPeakMb)>10240") }
    if ($res.gpuMemAfterMb -gt 0 -and $res.gpuMemBeforeMb -gt 0 -and ($res.gpuMemAfterMb - $res.gpuMemBeforeMb) -gt 512) { [void]$reasons.Add("gpu-mem-retained=$([math]::Round($res.gpuMemAfterMb - $res.gpuMemBeforeMb,0))MB") }
    if ($reasons.Count -gt 0) { $res.reasons = @($reasons); $res.verdict = 'FAIL' } else { $res.verdict = 'PASS' }
    Write-TextUtf8 (Join-Path $caseDir 'case.json') ($res | ConvertTo-Json -Depth 8)
    Write-Host ("[case] B_B7_parallel_sr {0} exits={1} wall={2}s rssPeak={3}MB gpuPeak={4}% gpuMem={5}MB" -f $res.verdict, ($exitCodes -join ','), $res.wallSec, $res.rssPeakMb, $res.gpuUtilPeak, $res.gpuMemPeakMb)
    return $res
}

function Invoke-ExeCase {
    param(
        [string]$RunId = 'adhoc',
        [string]$Name = 'exe',
        [string]$Group = 'B',
        [Parameter(Mandatory = $true)][string]$Exe,
        [string[]]$ExeArgs = @(),
        [int]$TimeoutSec = 120
    )
    Ensure-E2eDirs
    $caseDir = Join-Path (Join-Path $script:E2eRuns $RunId) ('results\' + $Group + '_' + $Name)
    New-Item -ItemType Directory -Force -Path $caseDir | Out-Null
    $res = New-E2eCaseResult
    $res.name = $Name; $res.group = $Group; $res.runId = $RunId
    [void](Stop-E2eStale)
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $Exe
    $psi.Arguments = ($ExeArgs -join ' ')
    $psi.WorkingDirectory = $script:E2eRepo
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.RedirectStandardError = $true
    $psi.RedirectStandardOutput = $true
    $psi.EnvironmentVariables['PATH'] = $script:QtBin + ';' + $script:MingwBin + ';' + $psi.EnvironmentVariables['PATH']
    $res.startedAt = (Get-Date).ToString('s')
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $p = New-Object System.Diagnostics.Process
    $p.StartInfo = $psi
    [void]$p.Start()
    $errTask = $p.StandardError.ReadToEndAsync()
    $outTask = $p.StandardOutput.ReadToEndAsync()
    $ok = $false
    try { $ok = $p.WaitForExit($TimeoutSec * 1000) } catch { $ok = $true }
    if (-not $ok) {
        $res.timedOut = $true; $res.hung = $true; $res.forcedKill = $true
        try { Stop-Process -Id $p.Id -Force } catch { }
        try { [void]$p.WaitForExit(8000) } catch { }
    }
    $res.wallSec = [math]::Round($sw.Elapsed.TotalSeconds, 2)
    $res.endedAt = (Get-Date).ToString('s')
    try { $res.exitCode = $p.ExitCode } catch { }
    $stderr = ''
    try { $stderr = $errTask.Result } catch { }
    Write-TextUtf8 (Join-Path $caseDir 'stderr.log') $stderr
    Write-TextUtf8 (Join-Path $caseDir 'stdout.log') $outTask.Result
    $stats = Get-LogAnalysis $stderr
    $res.fatalCount = $stats.FatalCount
    $res.passFailLines = @($stats.PassFailLines)
    $res.keyLines = @($stats.KeyLines)
    $res.crashMarkers = @($stats.CrashMarkers)
    $res.logTail = (($stderr -split '\r?\n') | Select-Object -Last 10) -join ([char]10)
    $reasons = New-Object System.Collections.ArrayList
    if ($res.timedOut) { [void]$reasons.Add("timeout($TimeoutSec s)") }
    if ($res.exitCode -ne 0) { [void]$reasons.Add("exit-code=$($res.exitCode)") }
    $res.crashEvents = @(Get-CrashEvents ([datetime]$res.startedAt) ([System.IO.Path]::GetFileNameWithoutExtension($Exe)))
    if ($res.crashEvents.Count -gt 0) { [void]$reasons.Add('windows-crash-event') }
    if ($reasons.Count -gt 0) { $res.reasons = @($reasons); $res.verdict = 'FAIL' } else { $res.verdict = 'PASS' }
    Write-TextUtf8 (Join-Path $caseDir 'case.json') ($res | ConvertTo-Json -Depth 8)
    Write-Host ("[case] {0}_{1} {2} exit={3} wall={4}s" -f $Group, $Name, $res.verdict, $res.exitCode, $res.wallSec)
    return $res
}
