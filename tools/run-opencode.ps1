# run-opencode.ps1 - drive OpenCode CLI with a hard external timeout + quota detection.
# Moved out of tools/e2e/ (2026-12-15, B-09 / P3-20): this is a dev assistant driver,
# NOT a test asset; it is not invoked by tests/desktop/run_all.ps1 or regress_matrix.ps1.
# Usage: -RunId phase1 -Model opencode/deepseek-v4.1-flash-free -TimeoutMin 60 [-Probe]
# Exit codes: 0 OK; 124 TIMEOUT; 75 QUOTA; 1 EMPTY / NO-FINAL-TEXT / opencode nonzero exit.
param(
    [Parameter(Mandatory = $true)][string]$RunId,
    [string]$Model = 'opencode/deepseek-v4.1-flash-free',
    [int]$TimeoutMin = 60,
    [switch]$Probe,
    [string]$Message = '',
    [string]$Repo = '',
    [string]$OpenCode = '',
    [string]$LogFile = '',
    [switch]$KillExisting
)
$ErrorActionPreference = 'Stop'
function Write-TextUtf8([string]$p, [string]$s) { $enc = New-Object System.Text.UTF8Encoding($false); [System.IO.File]::WriteAllText($p, $s, $enc) }

if ([string]::IsNullOrWhiteSpace($Repo)) {
    # tools/run-opencode.ps1 -> repository root (no hard-coded user path; P3-20)
    $Repo = Split-Path -Parent $PSScriptRoot
}
$repo = (Resolve-Path -LiteralPath $Repo).Path
if ([string]::IsNullOrWhiteSpace($OpenCode)) {
    $cmd = Get-Command 'opencode' -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($cmd -and $cmd.Source) { $OpenCode = $cmd.Source }
    else { $OpenCode = Join-Path $env:APPDATA 'npm\opencode.cmd' }
}
if (-not (Test-Path -LiteralPath $OpenCode)) {
    Write-Output ("opencode not found: " + $OpenCode + " (pass -OpenCode <path>)")
    exit 1
}
if ([string]::IsNullOrWhiteSpace($LogFile)) {
    $LogFile = Join-Path $env:USERPROFILE '.local\share\opencode\log\opencode.log'
}
$dir = Join-Path $repo ('.workbuddy\e2e\oc\' + $RunId)
New-Item -ItemType Directory -Force -Path $dir | Out-Null
$out = Join-Path $dir 'out.ndjson'
$err = Join-Path $dir 'err.txt'
$resFile = Join-Path $dir 'result.json'
if ($KillExisting) {
    # Opt-in only: old behavior killed every opencode process (P3-20 误杀); now off by default.
    Get-Process opencode -ErrorAction SilentlyContinue | Stop-Process -Force
}
if (Test-Path $out) { Remove-Item $out -Force }
if (Test-Path $err) { Remove-Item $err -Force }

if (-not $Message) {
    if ($Probe) { $Message = 'Reply with OK only.' }
    else { $Message = 'Execute the instructions in .workbuddy/e2e/PHASE1_PROMPT.md exactly. Test only; never modify source code, harness scripts, or test data.' }
}
$argStr = 'run --auto --format json --model ' + $Model + ' --dir "' + $repo + '" "' + $Message + '"'
Write-Output ("opencode start model={0} timeoutMin={1}" -f $Model, $TimeoutMin)
$sw = [Diagnostics.Stopwatch]::StartNew()
$proc = Start-Process -FilePath $OpenCode -ArgumentList $argStr -PassThru -RedirectStandardOutput $out -RedirectStandardError $err -WindowStyle Hidden
# Windows PowerShell 5.1: ExitCode is null unless the handle was touched.
$null = $proc.Handle
$timedOut = $false
while (-not $proc.HasExited) {
    if ($sw.Elapsed.TotalMinutes -gt $TimeoutMin) { $timedOut = $true; break }
    Start-Sleep -Seconds 10
}
if ($timedOut) {
    Write-Output 'opencode TIMEOUT - killing process tree'
    try { taskkill /PID $proc.Id /T /F 2>&1 | Out-Null } catch { }
    Start-Sleep -Seconds 2
    try { if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue } } catch { }
}
$outLen = 0
if (Test-Path $out) { $outLen = (Get-Item $out).Length }
$errLen = 0
if (Test-Path $err) { $errLen = (Get-Item $err).Length }
$quota = $false
$quotaLine = ''
$modelShort = ($Model -split '/')[-1]
if (Test-Path $LogFile) {
    $tail = Get-Content $LogFile -Tail 600 -ErrorAction SilentlyContinue
    $tail = @($tail | Where-Object { $_ -match 'timestamp=' })
    $hit = $tail | Where-Object {
        ($_ -match 'Free usage limit reached' -and $_ -match [regex]::Escape($modelShort)) -or
        ($_ -match 'stream error' -and $_ -match ('modelID=' + [regex]::Escape($modelShort)))
    } | Select-Object -Last 1
    if ($hit) { $quota = $true; $quotaLine = [string]$hit }
}
$finalText = ''
if (Test-Path $out) {
    $lines = Get-Content $out -Encoding UTF8 -ErrorAction SilentlyContinue
    foreach ($ln in $lines) {
        if (-not $ln) { continue }
        try {
            $o = $ln | ConvertFrom-Json
            if ($o.type -eq 'text' -and $o.part -and $o.part.text) { $finalText = [string]$o.part.text }
        } catch { }
    }
}
if ($finalText.Length -gt 0) { Write-TextUtf8 (Join-Path $dir 'final.txt') $finalText }
$exitCode = $null
try { $exitCode = $proc.ExitCode } catch { }
$status = 'OK'
if ($timedOut) { $status = 'TIMEOUT' }
if ($quota) { $status = 'QUOTA' }
if (-not $quota -and -not $timedOut -and $outLen -eq 0) { $status = 'EMPTY' }
if (-not $timedOut -and -not $quota -and $finalText.Trim().Length -eq 0) { $status = 'NO-FINAL-TEXT' }
$result = @{
    runId = $RunId; model = $Model; status = $status; quotaLine = $quotaLine
    timedOut = $timedOut; outBytes = $outLen; errBytes = $errLen; exitCode = $exitCode
    wallSec = [math]::Round($sw.Elapsed.TotalSeconds, 1)
    outPath = $out; errPath = $err; finalPath = (Join-Path $dir 'final.txt'); resultPath = $resFile
}
$result | ConvertTo-Json -Depth 5 | Out-File $resFile -Encoding UTF8
Write-Output ("opencode done status={0} wall={1}s outBytes={2} errBytes={3}" -f $status, $result.wallSec, $outLen, $errLen)
if ($quotaLine) { Write-Output ("quota-line: " + $quotaLine) }
if ($finalText.Length -gt 0) { Write-Output '--- final text tail ---'; Write-Output ($finalText.Substring([math]::Max(0, $finalText.Length - 2500))) }

# P3-20: non-OK statuses must not exit 0.
$exit = 0
if ($status -eq 'TIMEOUT') { $exit = 124 }
elseif ($status -eq 'QUOTA') { $exit = 75 }
elseif ($status -ne 'OK') { $exit = 1 }
elseif ($null -ne $exitCode -and [int]$exitCode -ne 0) { $exit = 1 }
if ($exit -ne 0) { Write-Output ("opencode failed status={0} exit={1}" -f $status, $exit) }
exit $exit
