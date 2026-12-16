# ARCHIVED 2026-12-15 (B-09): 本文件已退役归档，仅作历史参考，禁止作为测试资产运行。
# 退役原因与残留问题见 docs/archive/tools_e2e/README.md。

# Run-Plan.ps1 - execute the desktop E2E stability plan (groups A / B / smoke / ALL).
# ASCII only. Usage:
#   powershell -ExecutionPolicy Bypass -File tools\e2e\Run-Plan.ps1 -Group A
#   powershell -ExecutionPolicy Bypass -File tools\e2e\Run-Plan.ps1 -Group B -Profile quick
param(
    [ValidateSet('A', 'B', 'ALL', 'smoke')][string]$Group = 'A',
    [string]$RunId = (Get-Date -Format 'yyyyMMdd_HHmmss'),
    [ValidateSet('full', 'quick')][string]$Profile = 'full',
    [string]$Only = '',
    [switch]$Background,
    [string]$Status = ''
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'E2eCommon.ps1')

if ($Status -ne '') {
    $rr = Join-Path $script:E2eRuns $Status
    $running = $false
    $pidFile = Join-Path $rr 'plan.pid'
    if (Test-Path $pidFile) {
        $planPid = [int](Get-Content $pidFile -ErrorAction SilentlyContinue | Select-Object -First 1)
        if ($planPid -gt 0 -and (Get-Process -Id $planPid -ErrorAction SilentlyContinue)) { $running = $true }
    }
    if ($running) { Write-Output 'status=RUNNING' } else { Write-Output 'status=DONE' }
    $logFile = Join-Path $rr 'plan.log'
    if (Test-Path $logFile) { Get-Content $logFile -Tail 10 -Encoding UTF8 }
    $summary = Join-Path $rr 'summary.md'
    if ((Test-Path $summary) -and -not $running) {
        Write-Output '--- SUMMARY ---'
        Get-Content $summary -Encoding UTF8 | Select-Object -First 40
    }
    exit 0
}
if ($Background) {
    $rr = Join-Path $script:E2eRuns $RunId
    New-Item -ItemType Directory -Force -Path $rr | Out-Null
    $logFile = Join-Path $rr 'plan.log'
    $errFile = Join-Path $rr 'plan.err.log'
    $argList = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $PSCommandPath, '-Group', $Group, '-RunId', $RunId, '-Profile', $Profile)
    if ($Only -ne '') { $argList += @('-Only', $Only) }
    $proc = Start-Process -FilePath 'powershell' -ArgumentList $argList -RedirectStandardOutput $logFile -RedirectStandardError $errFile -WindowStyle Hidden -PassThru
    $proc.Id | Out-File (Join-Path $rr 'plan.pid') -Encoding ASCII
    Write-Output ("started pid={0} log={1}" -f $proc.Id, $logFile)
    exit 0
}

$runRoot = Join-Path $script:E2eRuns $RunId
$shotDir = Join-Path $runRoot 'shots'
$sweepDir = Join-Path $runRoot 'sweeps'
New-Item -ItemType Directory -Force -Path $runRoot | Out-Null
New-Item -ItemType Directory -Force -Path $shotDir | Out-Null
New-Item -ItemType Directory -Force -Path $sweepDir | Out-Null
$data = $script:E2eData
$results = New-Object System.Collections.ArrayList

function Shot([string]$n) { return (Join-Path $shotDir ($n + '.png')) }
function Want([string]$n) {
    if ($Only -eq '') { return $true }
    return (($Only -split ',') -contains $n)
}
function Add-CaseResult($r) { [void]$results.Add($r); return $r }
function Add-Failure([string]$name, [string]$group, [string]$msg) {
    $r = New-E2eCaseResult
    $r.name = $name; $r.group = $group; $r.runId = $RunId
    $r.verdict = 'FAIL'; $r.reasons = @("harness-error: $msg")
    $caseDir = Join-Path (Join-Path $script:E2eRuns $RunId) ('results\' + $group + '_' + $name)
    New-Item -ItemType Directory -Force -Path $caseDir | Out-Null
    Write-TextUtf8 (Join-Path $caseDir 'case.json') ($r | ConvertTo-Json -Depth 8)
    Write-Output ("[case] {0}_{1} FAIL harness-error: {2}" -f $group, $name, $msg)
    return Add-CaseResult $r
}
function Run1([hashtable]$p) {
    $p.RunId = $RunId
    if (-not $p.ContainsKey('Group')) { $p.Group = 'misc' }
    try { return Add-CaseResult (Invoke-E2eCase @p) }
    catch { return Add-Failure $p.Name $p.Group $_.Exception.Message }
}

$soakReadSec = 300
$soakIdleSec = 360
if ($Profile -eq 'quick') { $soakReadSec = 60; $soakIdleSec = 60 }

Write-Output ([string]::new('=', 70))
Write-Output "JMComic desktop E2E run"
Write-Output ("runId={0} group={1} profile={2}" -f $RunId, $Group, $Profile)
Write-Output ("repo={0}" -f $script:E2eRepo)
Write-Output ("exe={0}" -f $script:E2eExe)
Write-Output ("data={0}" -f $data)
Write-Output ([string]::new('=', 70))
$exeInfo = Get-Item $script:E2eExe
$exeHash = (Get-FileHash $script:E2eExe -Algorithm SHA256).Hash
$gitRev = ''
try { $gitRev = (git -C $script:E2eRepo rev-parse --short HEAD) } catch { }
Write-Output ("exe-mtime={0} exe-sha256={1} git={2}" -f $exeInfo.LastWriteTime.ToString('s'), $exeHash, $gitRev)
Write-Output ("models: {0}" -f ((Get-ChildItem (Join-Path $data 'pages_standard') -File -ErrorAction SilentlyContinue).Count))
if (-not (Test-Path (Join-Path $data 'pages_standard'))) { throw "testdata missing: run tools\e2e\Prepare-TestData.ps1 first" }
# E-10：页数由夹具 manifest 导出，禁止硬编码 26（gen_testdata.py 写 manifest.json）。
$manifestPath = Join-Path $data 'manifest.json'
if (-not (Test-Path -LiteralPath $manifestPath)) { throw "testdata manifest missing: run tools\e2e\gen_testdata.py --out $data first" }
$e2eManifest = Get-Content -LiteralPath $manifestPath -Raw -Encoding UTF8 | ConvertFrom-Json
$stdPages = [int]$e2eManifest.pages_standard
if ($stdPages -le 0) { throw "manifest.json pages_standard invalid: $stdPages" }

$cfgBefore = @(Get-E2eConfigSnapshot)
$envBefore = [Environment]::GetEnvironmentVariable('JM_SR_BACKEND')

# ---------------------------------------------------------------- group smoke
if ($Group -eq 'smoke') {
    Run1 @{ Name = 'S1_startup'; Group = 'S'; AppArgs = @('--page', 'home', '--shot', (Shot 'S1'), '--shot-delay', '12000', '--quiet', '--no-anim'); TimeoutSec = 40; SampleMs = 1000; ShotPath = (Shot 'S1'); RequireShot = $true; RequireLogRegex = 'homeRows=' } | Out-Null
    Run1 @{ Name = 'S2_reader'; Group = 'S'; AppArgs = @('--reader-dir', (Join-Path $data 'pages_standard'), '--shot', (Shot 'S2'), '--shot-delay', '8000', '--quiet'); TimeoutSec = 40; SampleMs = 800; ShotPath = (Shot 'S2'); RequireShot = $true; RequireLogRegex = 'reader-dir: .*pages=' } | Out-Null
    Run1 @{ Name = 'S3_touch'; Group = 'S'; AppArgs = @('--reader-dir', (Join-Path $data 'pages_standard'), '--reader-touch-selftest', '--shot', (Shot 'S3'), '--shot-delay', '12000', '--quiet'); TimeoutSec = 45; SampleMs = 800; ShotPath = (Shot 'S3'); RequireShot = $true; RequireLogRegex = 'reader-touch done pass=' } | Out-Null
    Run1 @{ Name = 'S4_sr'; Group = 'S'; AppArgs = @('--sr-backend', '--quiet'); TimeoutSec = 90; SampleMs = 800; SkipGpu = $true; RequireLogRegex = 'sr-backend: status=' } | Out-Null
}

# ---------------------------------------------------------------- group A
if ($Group -eq 'A' -or $Group -eq 'ALL') {
    if (Want 'A1') {
        Run1 @{ Name = 'A1_cold_start_home'; Group = 'A'; AppArgs = @('--page', 'home', '--shot', (Shot 'A1'), '--shot-delay', '15000', '--quiet', '--no-anim'); TimeoutSec = 45; SampleMs = 1000; ShotPath = (Shot 'A1'); RequireShot = $true; RequireLogRegex = 'homeRows='; MaxUiP95 = 100; MinUiSamples = 3; MaxRssPeakMb = 4096 } | Out-Null
    }
    if (Want 'A2') {
        Run1 @{ Name = 'A2_local_reader'; Group = 'A'; AppArgs = @('--reader-dir', (Join-Path $data 'pages_standard'), '--shot', (Shot 'A2'), '--shot-delay', '8000', '--quiet'); TimeoutSec = 40; SampleMs = 500; ShotPath = (Shot 'A2'); RequireShot = $true; RequireLogRegex = ('reader-dir: .*pages=' + $stdPages); MaxUiP95 = 120; MinUiSamples = 5; MaxRssPeakMb = 2048 } | Out-Null
    }
    if (Want 'A3') {
        Run1 @{ Name = 'A3_reader_touch_selftest'; Group = 'A'; AppArgs = @('--reader-dir', (Join-Path $data 'pages_standard'), '--reader-touch-selftest', '--shot', (Shot 'A3'), '--shot-delay', '12000', '--quiet'); TimeoutSec = 45; SampleMs = 500; ShotPath = (Shot 'A3'); RequireShot = $true; RequireLogRegex = 'reader-touch done pass=\d+ fail=0'; MaxUiP95 = 150; MaxRssPeakMb = 2048 } | Out-Null
    }
    if (Want 'A4') {
        Run1 @{ Name = 'A4_reader_parity'; Group = 'A'; AppArgs = @('--reader-dir', (Join-Path $data 'pages_standard'), '--reader-parity', '--shot', (Shot 'A4'), '--shot-delay', '12000', '--quiet'); TimeoutSec = 45; SampleMs = 500; ShotPath = (Shot 'A4'); RequireShot = $true; RequireLogRegex = 'reader-parity done pass=\d+ fail=0'; MaxUiP95 = 150; MaxRssPeakMb = 2048 } | Out-Null
    }
    if (Want 'A5') {
        Run1 @{ Name = 'A5_doubletap_zoom'; Group = 'A'; AppArgs = @('--reader-dir', (Join-Path $data 'pages_standard'), '--demo-reader-doubletap', '0.5,0.5', '--shot', (Shot 'A5'), '--shot-delay', '8000', '--quiet'); TimeoutSec = 40; SampleMs = 500; ShotPath = (Shot 'A5'); RequireShot = $true; RequireLogRegex = 'reader-dbltap: zoom to 250%'; MaxUiP95 = 150 } | Out-Null
    }
    if (Want 'A6') {
        Run1 @{ Name = 'A6_progressive_selftest'; Group = 'A'; AppArgs = @('--reader-dir', (Join-Path $data 'pages_standard'), '--reader-progressive', (Join-Path $data 'pages_standard'), '--shot', (Shot 'A6'), '--shot-delay', '10000', '--quiet'); TimeoutSec = 45; SampleMs = 500; ShotPath = (Shot 'A6'); RequireShot = $true; RequireLogRegex = 'progressive-selftest: pass=\d+ fail=0'; MaxUiP95 = 150 } | Out-Null
    }
    if (Want 'A7') {
        $flipCount = [int]([math]::Floor($soakReadSec / 3.0)) - 2
        if ($flipCount -lt 5) { $flipCount = 5 }
        Run1 @{ Name = 'A7_reading_soak'; Group = 'A'; AppArgs = @('--reader-dir', (Join-Path $data 'pages_long'), '--shot', (Shot 'A7'), '--shot-delay', ([string](($soakReadSec + 15) * 1000)), '--quiet'); TimeoutSec = ($soakReadSec + 120); SampleMs = 1000; ShotPath = (Shot 'A7'); RequireShot = $true; RequireLogRegex = 'reader-dir: .*pages=600'; Action = 'click'; ActionIntervalMs = 3000; ActionCount = $flipCount; ActionStartMs = 4000; MaxUiP95 = 100; MaxUiMax = 500; MaxCpuAvg = 60; MaxRssSlope = 1.0; RssSlopeWarmupFrac = 0.3; MaxRssPeakMb = 4096 } | Out-Null
    }
    if (Want 'A8') {
        Run1 @{ Name = 'A8_reader_sr_toggle'; Group = 'A'; AppArgs = @('--reader-dir', (Join-Path $data 'pages_standard'), '--reader-sr', '--reader-sr-status', '--shot', (Shot 'A8'), '--shot-delay', '20000', '--quiet'); TimeoutSec = 60; SampleMs = 500; ShotPath = (Shot 'A8'); RequireShot = $true; RequireLogRegex = 'sr: applied page=|reader-sr: '; MaxUiP95 = 250; MaxUiMax = 600; MaxRssPeakMb = 4096 } | Out-Null
    }
    if (Want 'A9') {
        $in1024 = Join-Path $data 'sr_input_1024.png'
        $backends = @(
            @{ Id = 'cpu'; Label = 'cpu'; Env = @{ JM_SR_BACKEND = 'cpu' } },
            @{ Id = 'vulkan'; Label = 'vulkan'; Env = @{ JM_SR_BACKEND = 'vulkan' } },
            @{ Id = 'xpu'; Label = 'xpu'; Env = @{ JM_SR_BACKEND = 'xpu' } },
            @{ Id = 'ov-npu'; Label = 'npu'; Env = @{ JM_SR_BACKEND = 'ov-npu' } }
        )
        foreach ($b in $backends) {
            $outPng = Join-Path $shotDir ('A9_' + $b.Label + '_out.png')
            Run1 @{ Name = ('A9_backend_' + $b.Label); Group = 'A'; Env = $b.Env; AppArgs = @('--sr-upscale', ($in1024 + ',' + $outPng), '--quiet'); TimeoutSec = 240; SampleMs = 500; RequireLogRegex = 'sr-upscale: 1024x1024 -> '; MaxRssPeakMb = 8192 } | Out-Null
        }
    }
    if (Want 'A10') {
        Run1 @{ Name = 'A10_network_failure'; Group = 'A'; AppArgs = @('--use-node', '10.255.255.1', '--page', 'home', '--shot', (Shot 'A10'), '--shot-delay', '25000', '--quiet'); TimeoutSec = 70; SampleMs = 1000; ShotPath = (Shot 'A10'); RequireShot = $true; RequireLogRegex = 'use-node: ip=10.255.255.1'; MaxUiP95 = 250; MaxUiMax = 800; MaxRssPeakMb = 4096 } | Out-Null
        Run1 @{ Name = 'A10b_network_recovered'; Group = 'A'; AppArgs = @('--page', 'home', '--shot', (Shot 'A10b'), '--shot-delay', '15000', '--quiet'); TimeoutSec = 45; SampleMs = 1000; ShotPath = (Shot 'A10b'); RequireShot = $true; RequireLogRegex = 'homeRows=' } | Out-Null
    }
    if (Want 'A11') {
        $themes = @('dark_teal', 'dark_pink', 'dark_orange', 'light_teal', 'light_pink', 'light_orange')
        $fails = 0
        for ($i = 1; $i -le 30; $i++) {
            $t = $themes[($i - 1) % $themes.Count]
            $fs = 10 + (($i - 1) % 6)
            $r = Run1 @{ Name = ('A11_settings_churn_{0:d2}' -f $i); Group = 'A'; AppArgs = @('--theme', $t, '--font-size', [string]$fs, '--page', 'settings', '--shot', (Shot ('A11_' + $i)), '--shot-delay', '1500', '--quiet'); TimeoutSec = 30; SampleMs = 1000; ShotPath = (Shot ('A11_' + $i)); RequireShot = $true }
            if ($r.verdict -ne 'PASS') { $fails++ }
        }
        Write-Output ("[group] A11 churn runs failed={0}" -f $fails)
        if ($fails -gt 0) { Write-Output '[group] A11 aggregate FAIL' } else { Write-Output '[group] A11 aggregate PASS' }
    }
}

# ---------------------------------------------------------------- group B
if ($Group -eq 'B' -or $Group -eq 'ALL') {
    if (Want 'B1') {
        Run1 @{ Name = 'B1_ultra_high_res'; Group = 'B'; AppArgs = @('--reader-dir', (Join-Path $data 'pages_huge'), '--shot', (Shot 'B1'), '--shot-delay', '25000', '--quiet'); TimeoutSec = 120; SampleMs = 1000; ShotPath = (Shot 'B1'); RequireShot = $true; RequireLogRegex = 'reader-dir: .*pages='; MaxUiP95 = 300; MaxUiMax = 800; MaxRssPeakMb = 8192 } | Out-Null
    }
    if (Want 'B2') {
        Run1 @{ Name = 'B2_long_strip'; Group = 'B'; AppArgs = @('--reader-dir', (Join-Path $data 'pages_strip'), '--shot', (Shot 'B2'), '--shot-delay', '15000', '--quiet'); TimeoutSec = 90; SampleMs = 800; ShotPath = (Shot 'B2'); RequireShot = $true; RequireLogRegex = 'reader-dir: .*pages='; MaxUiP95 = 300; MaxUiMax = 800; MaxRssPeakMb = 6144 } | Out-Null
    }
    if (Want 'B3') {
        Run1 @{ Name = 'B3_long_chapter_600'; Group = 'B'; AppArgs = @('--reader-dir', (Join-Path $data 'pages_long'), '--shot', (Shot 'B3'), '--shot-delay', '20000', '--quiet'); TimeoutSec = 80; SampleMs = 800; ShotPath = (Shot 'B3'); RequireShot = $true; RequireLogRegex = 'reader-dir: .*pages=600'; MaxUiP95 = 150; MaxUiMax = 600; MaxRssPeakMb = 4096 } | Out-Null
    }
    if (Want 'B4') {
        Run1 @{ Name = 'B4_rapid_flip_300'; Group = 'B'; AppArgs = @('--reader-dir', (Join-Path $data 'pages_long'), '--reader-stress', '300', '--shot', (Shot 'B4'), '--shot-delay', '26000', '--quiet'); TimeoutSec = 70; SampleMs = 300; ShotPath = (Shot 'B4'); RequireShot = $true; RequireLogRegex = 'reader-stress: steps=300'; MaxUiP95 = 150; MaxUiMax = 600; MaxStressP95 = 150; MaxStressMaxMs = 800; MaxStressStallRatio = 0.01; MaxRssPeakMb = 4096 } | Out-Null
    }
    if (Want 'B5') {
        Run1 @{ Name = 'B5_rapid_zoom_200'; Group = 'B'; AppArgs = @('--reader-dir', (Join-Path $data 'pages_standard'), '--reader-stress', '400', '--shot', (Shot 'B5'), '--shot-delay', '30000', '--quiet'); TimeoutSec = 75; SampleMs = 300; ShotPath = (Shot 'B5'); RequireShot = $true; RequireLogRegex = 'reader-stress: steps=400'; MaxUiP95 = 150; MaxUiMax = 600; MaxStressP95 = 150; MaxStressMaxMs = 800; MaxStressStallRatio = 0.01; MaxRssPeakMb = 4096 } | Out-Null
    }
    if (Want 'B6') {
        Run1 @{ Name = 'B6_mixed_rapid_600'; Group = 'B'; AppArgs = @('--reader-dir', (Join-Path $data 'pages_long'), '--reader-stress', '600', '--shot', (Shot 'B6'), '--shot-delay', '45000', '--quiet'); TimeoutSec = 100; SampleMs = 400; ShotPath = (Shot 'B6'); RequireShot = $true; RequireLogRegex = 'reader-stress: steps=600'; MaxUiP95 = 200; MaxUiMax = 700; MaxCpuAvg = 95; MaxStressP95 = 200; MaxStressMaxMs = 1000; MaxStressStallRatio = 0.01; MaxRssPeakMb = 4096 } | Out-Null
    }
    if (Want 'B7') {
        $b7 = Invoke-ParallelSrCase -RunId $RunId -Count 4 -InputPng (Join-Path $data 'sr_input_2000x3000.png') -TimeoutSec 420
        Add-CaseResult $b7 | Out-Null
    }
    if (Want 'B8') {
        $sweeps = 1
        if ($Profile -eq 'full') { $sweeps = 2 }
        for ($i = 1; $i -le $sweeps; $i++) {
            Run1 @{ Name = ('B8_model_sweep_' + $i); Group = 'B'; AppArgs = @('--sr-model-test', (Join-Path $sweepDir ('sweep' + $i)), '--sr-probe', '96x96', '--quiet'); TimeoutSec = 360; SampleMs = 1000; RequireLogRegex = 'sr-model-test: models=\d+ pass=\d+ fail=0'; MaxRssPeakMb = 8192; MaxCpuAvg = 95 } | Out-Null
        }
    }
    if (Want 'B9') {
        $backends = @('cpu', 'vulkan', 'xpu', 'ov-npu', 'auto')
        $themes = @('dark_teal', 'dark_pink', 'dark_orange', 'light_teal', 'light_pink', 'light_orange')
        $fails = 0
        for ($i = 1; $i -le 25; $i++) {
            $be = $backends[($i - 1) % $backends.Count]
            $th = $themes[($i - 1) % $themes.Count]
            $r = Run1 @{ Name = ('B9_churn_{0:d2}' -f $i); Group = 'B'; Env = @{ JM_SR_BACKEND = $be }; AppArgs = @('--sr-models', '--theme', $th, '--quiet'); TimeoutSec = 40; SampleMs = 1000; SkipGpu = $true; RequireLogRegex = 'sr-models: total=39' }
            if ($r.verdict -ne 'PASS') { $fails++ }
        }
        Write-Output ("[group] B9 churn failed={0}" -f $fails)
    }
    if (Want 'B10') {
        Run1 @{ Name = 'B10a_missing_model_degrades'; Group = 'B'; AppArgs = @('--sr-model', 'NoSuchModelXYZ', '--sr-model-test', (Join-Path $sweepDir 'missing'), '--quiet'); TimeoutSec = 60; ExpectedExitCodes = @(2); SampleMs = 1000; SkipGpu = $true; RequireLogRegex = 'sr-model-test: models=' } | Out-Null
        Run1 @{ Name = 'B10b_qnn_on_desktop_fallback'; Group = 'B'; Env = @{ JM_SR_BACKEND = 'qnn' }; AppArgs = @('--sr-backend', '--quiet'); TimeoutSec = 90; SampleMs = 1000; SkipGpu = $true; RequireLogRegex = 'qnn=absent|chosen=' } | Out-Null
        $ovep = Join-Path $env:LOCALAPPDATA '..\LocalLow\JMComic\JMComic\sr_backend\ovep'
        $ovep = [System.IO.Path]::GetFullPath($ovep)
        $hidden = $ovep + '.e2e_hidden'
        $moved = $false
        try {
            if (Test-Path $ovep) { Move-Item -Path $ovep -Destination $hidden -Force; $moved = $true }
            Run1 @{ Name = 'B10c_xpu_plugin_missing_fallback'; Group = 'B'; Env = @{ JM_SR_BACKEND = 'xpu' }; AppArgs = @('--sr-backend', '--quiet'); TimeoutSec = 90; SampleMs = 1000; SkipGpu = $true; RequireLogRegex = 'OpenVINO EP unavailable|chosen=vulkan|chosen=cpu' } | Out-Null
        } finally {
            if ($moved -and (Test-Path $hidden) -and -not (Test-Path $ovep)) { Move-Item -Path $hidden -Destination $ovep -Force }
        }
    }
    if (Want 'B11') {
        Run1 @{ Name = 'B11a_kill_reader'; Group = 'B'; AppArgs = @('--reader-dir', (Join-Path $data 'pages_long'), '--quiet'); TimeoutSec = 40; SampleMs = 500; KillAtMs = 3000; ExpectedKill = $true; SkipGpu = $true } | Out-Null
        Run1 @{ Name = 'B11b_kill_sr'; Group = 'B'; AppArgs = @('--sr-upscale', ((Join-Path $data 'sr_input_3000x4000.png') + ',' + (Join-Path $shotDir 'B11b_out.png')), '--quiet'); TimeoutSec = 60; SampleMs = 500; KillAtMs = 5000; ExpectedKill = $true; SkipGpu = $true } | Out-Null
        Run1 @{ Name = 'B11c_kill_download'; Group = 'B'; AppArgs = @('--dl-selftest', '1', '--dl-timeout', '120', '--quiet'); TimeoutSec = 60; SampleMs = 1000; KillAtMs = 5000; ExpectedKill = $true; SkipGpu = $true } | Out-Null
        Run1 @{ Name = 'B11d_restart_after_interrupt'; Group = 'B'; AppArgs = @('--sr-models', '--quiet'); TimeoutSec = 60; SampleMs = 1000; SkipGpu = $true; RequireLogRegex = 'sr-models: total=39' } | Out-Null
        Run1 @{ Name = 'B11e_reader_after_interrupt'; Group = 'B'; AppArgs = @('--reader-dir', (Join-Path $data 'pages_standard'), '--shot', (Shot 'B11e'), '--shot-delay', '8000', '--quiet'); TimeoutSec = 40; SampleMs = 800; ShotPath = (Shot 'B11e'); RequireShot = $true; RequireLogRegex = ('reader-dir: .*pages=' + $stdPages) } | Out-Null
    }
    if (Want 'B12') {
        for ($i = 1; $i -le 20; $i++) {
            Run1 @{ Name = ('B12_launch_quit_{0:d2}' -f $i); Group = 'B'; AppArgs = @('--page', 'settings', '--shot', (Shot ('B12_' + $i)), '--shot-delay', '2000', '--quiet'); TimeoutSec = 40; SampleMs = 700; ExpectedExitCodes = @(0); SkipGpu = $true } | Out-Null
        }
    }
    if (Want 'B13') {
        Run1 @{ Name = 'B13_idle_soak'; Group = 'B'; AppArgs = @('--page', 'home', '--shot', (Shot 'B13'), '--shot-delay', ([string](($soakIdleSec + 15) * 1000)), '--quiet'); TimeoutSec = ($soakIdleSec + 120); SampleMs = 1500; ShotPath = (Shot 'B13'); RequireShot = $true; MaxCpuTailAvg = 3.0; CpuWarmupFrac = 0.2; MaxRssSlope = 1.0; RssSlopeWarmupFrac = 0.3; MaxRssPeakMb = 4096 } | Out-Null
    }
    if (Want 'B14') {
        Run1 @{ Name = 'B14a_plugin_selftest'; Group = 'B'; AppArgs = @('--plugin-selftest', '--quiet'); TimeoutSec = 60; SampleMs = 1000; SkipGpu = $true; RequireLogRegex = 'plugin-selftest: PASS' } | Out-Null
        Run1 @{ Name = 'B14b_rt_report'; Group = 'B'; AppArgs = @('--rt-report', '--quiet'); TimeoutSec = 60; SampleMs = 1000; SkipGpu = $true; RequireLogRegex = 'rt-report: installed=' } | Out-Null
        Run1 @{ Name = 'B14c_plugin_list'; Group = 'B'; AppArgs = @('--plugin-list', '--quiet'); TimeoutSec = 60; SampleMs = 1000; SkipGpu = $true; RequireLogRegex = 'plugin-summary|plugin:' } | Out-Null
        Run1 @{ Name = 'B14d_vk_probe'; Group = 'B'; AppArgs = @('--vk-probe', '--quiet'); TimeoutSec = 90; SampleMs = 1000; RequireLogRegex = 'vk-probe: pass=1' } | Out-Null
        Run1 @{ Name = 'B14e_sr_selftest'; Group = 'B'; AppArgs = @('--sr-selftest', (Join-Path $shotDir 'B14e_sr.png'), '--quiet'); TimeoutSec = 120; SampleMs = 1000; SkipGpu = $true; RequireLogRegex = 'sr-selftest: (OK|UNAVAILABLE)' } | Out-Null
    }
    if (Want 'B15') {
        $hostDir = Join-Path $script:E2eRepo 'cpp\shell\host_tests\build'
        $exes = @('host_test_jm_api.exe', 'host_test_jm_crypto.exe', 'host_test_jm_webp.exe', 'host_test_net_client.exe')
        $i = 0
        foreach ($e in $exes) {
            $i++
            $full = Join-Path $hostDir $e
            if (-not (Test-Path $full)) {
                Add-Failure ('B15_host_{0:d2}' -f $i) 'B' "missing $full" | Out-Null
                continue
            }
            Add-CaseResult (Invoke-ExeCase -RunId $RunId -Name ('B15_host_{0:d2}_{1}' -f $i, [System.IO.Path]::GetFileNameWithoutExtension($e)) -Exe $full -TimeoutSec 120) | Out-Null
        }
    }
}

# ---------------------------------------------------------------- aggregate
Write-Output ([string]::new('=', 70))
$pass = @($results | Where-Object { $_.verdict -eq 'PASS' }).Count
$fail = @($results | Where-Object { $_.verdict -ne 'PASS' }).Count
Write-Output ("RESULT pass={0} fail={1} total={2}" -f $pass, $fail, $results.Count)

$cfgAfter = @(Get-E2eConfigSnapshot)
$rl1 = @($results | Where-Object { $_.hung -or $_.timedOut -or $_.crashed -or $_.crashExit -or $_.fatalCount -gt 0 -or ($_.forcedKill -and -not $_.killed) })
$rl2 = @($results | Where-Object { (($_.reasons | ForEach-Object { [string]$_ }) -join ',') -match 'ui-' })
$rl3 = @($results | Where-Object { (($_.reasons | ForEach-Object { [string]$_ }) -join ',') -match 'rss-' })
$rl4 = @($results | Where-Object { (($_.reasons | ForEach-Object { [string]$_ }) -join ',') -match 'cpu-' })
$gpuLeak = @($results | Where-Object { $_.gpuMemBeforeMb -gt 0 -and $_.gpuMemAfterMb -gt 0 -and ($_.gpuMemAfterMb - $_.gpuMemBeforeMb) -gt 512 })

$lines = New-Object System.Collections.ArrayList
[void]$lines.Add('# E2E run summary - ' + $RunId)
[void]$lines.Add('')
[void]$lines.Add(('- group: {0}   profile: {1}' -f $Group, $Profile))
[void]$lines.Add(('- exe: {0}' -f $script:E2eExe))
[void]$lines.Add(('- exe-sha256: {0}   git: {1}' -f $exeHash, $gitRev))
[void]$lines.Add(('- pass: {0}   fail: {1}   total: {2}' -f $pass, $fail, $results.Count))
[void]$lines.Add('')
[void]$lines.Add('## Cases')
[void]$lines.Add('')
[void]$lines.Add('| case | verdict | exit | wall s | cpu avg % | cpu tail % | rss peak MB | rss slope MB/min | ui p95 ms | ui max ms | gpu avg % | gpu mem peak MB | notes |')
[void]$lines.Add('|------|---------|------|--------|-----------|------------|-------------|------------------|-----------|-----------|-----------|-----------------|-------|')
foreach ($r in $results) {
    $notes = ''
    if ($r.reasons) { $notes = (@($r.reasons) -join '; ') }
    if ($notes.Length -gt 240) { $notes = $notes.Substring(0, 240) }
    [void]$lines.Add(('| {0} | {1} | {2} | {3} | {4} | {5} | {6} | {7} | {8} | {9} | {10} | {11} | {12} |' -f $r.name, $r.verdict, $r.exitCode, $r.wallSec, $r.cpuAvg, $r.cpuTailAvg, $r.rssPeakMb, $r.rssSlopeMbPerMin, $r.uiP95, $r.uiMax, $r.gpuUtilAvg, $r.gpuMemPeakMb, $notes))
}
[void]$lines.Add('')
[void]$lines.Add('## Red-line rollup')
[void]$lines.Add('')
[void]$lines.Add(('- RL1 no-hang/no-crash violations: {0} {1}' -f $rl1.Count, (($rl1 | ForEach-Object { $_.name }) -join ', ')))
[void]$lines.Add(('- RL2 stutter violations: {0} {1}' -f $rl2.Count, (($rl2 | ForEach-Object { $_.name }) -join ', ')))
[void]$lines.Add(('- RL3 memory violations: {0} {1}' -f $rl3.Count, (($rl3 | ForEach-Object { $_.name }) -join ', ')))
[void]$lines.Add(('- RL4 cpu violations: {0} {1}' -f $rl4.Count, (($rl4 | ForEach-Object { $_.name }) -join ', ')))
[void]$lines.Add(('- RL4 GPU-memory-return violations (>512 MB retained): {0} {1}' -f $gpuLeak.Count, (($gpuLeak | ForEach-Object { $_.name }) -join ', ')))
[void]$lines.Add('')
[void]$lines.Add('## Config snapshot')
[void]$lines.Add('')
foreach ($c in $cfgBefore) { [void]$lines.Add(('- before: {0} bytes={1} sha={2}' -f $c.Path, $c.Bytes, $c.Sha)) }
foreach ($c in $cfgAfter) { [void]$lines.Add(('- after:  {0} bytes={1} sha={2}' -f $c.Path, $c.Bytes, $c.Sha)) }
[void]$lines.Add('')
[void]$lines.Add(('- JM_SR_BACKEND before run: {0}' -f $envBefore))
Write-TextUtf8 (Join-Path $runRoot 'summary.md') ($lines -join ([char]10))
Write-TextUtf8 (Join-Path $runRoot 'results.json') (ConvertTo-Json -InputObject @($results) -Depth 8)
$jsonl = ''
foreach ($r in $results) { $jsonl += (ConvertTo-Json -InputObject $r -Compress -Depth 8) + [char]10 }
Write-TextUtf8 (Join-Path $runRoot 'cases.jsonl') $jsonl
Write-Output ("summary: {0}" -f (Join-Path $runRoot 'summary.md'))
if ($fail -gt 0) { exit 1 } else { exit 0 }
