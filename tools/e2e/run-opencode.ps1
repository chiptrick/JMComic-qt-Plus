
# run-opencode.ps1 - drive OpenCode CLI with a hard external timeout + quota detection.
# Usage: -RunId phase1 -Model opencode/deepseek-v4.1-flash-free -TimeoutMin 60 [-Probe]
param(
    [Parameter(Mandatory = $true)][string]$RunId,
    [string]$Model = 'opencode/deepseek-v4.1-flash-free',
    [int]$TimeoutMin = 60,
    [switch]$Probe,
    [string]$Message = ''
)
$ErrorActionPreference = 'Stop'
function Write-TextUtf8([string]$p, [string]$s) { $enc = New-Object System.Text.UTF8Encoding($false); [System.IO.File]::WriteAllText($p, $s, $enc) }

$repo = 'C:\Users\WQ159\source\repos\JMComic-qt'
$oc = Join-Path $env:APPDATA 'npm\opencode.cmd'
$dir = Join-Path $repo ('.workbuddy\e2e\oc\' + $RunId)
New-Item -ItemType Directory -Force -Path $dir | Out-Null
$out = Join-Path $dir 'out.ndjson'
$err = Join-Path $dir 'err.txt'
$resFile = Join-Path $dir 'result.json'
$logFile = Join-Path $env:USERPROFILE '.local\share\opencode\log\opencode.log'
Get-Process opencode -ErrorAction SilentlyContinue | Stop-Process -Force
if (Test-Path $out) { Remove-Item $out -Force }
if (Test-Path $err) { Remove-Item $err -Force }

if (-not $Message) {
    if ($Probe) { $Message = 'Reply with OK only.' }
    else { $Message = 'Execute the instructions in .workbuddy/e2e/PHASE1_PROMPT.md exactly. Test only; never modify source code, harness scripts, or test data.' }
}
$argStr = 'run --auto --format json --model ' + $Model + ' --dir "' + $repo + '" "' + $Message + '"'
Write-Output ("opencode start model={0} timeoutMin={1}" -f $Model, $TimeoutMin)
$sw = [Diagnostics.Stopwatch]::StartNew()
$proc = Start-Process -FilePath $oc -ArgumentList $argStr -PassThru -RedirectStandardOutput $out -RedirectStandardError $err -WindowStyle Hidden
$timedOut = $false
while (-not $proc.HasExited) {
    if ($sw.Elapsed.TotalMinutes -gt $TimeoutMin) { $timedOut = $true; break }
    Start-Sleep -Seconds 10
}
if ($timedOut) {
    Write-Output 'opencode TIMEOUT - killing process tree'
    try { taskkill /PID $proc.Id /T /F 2>&1 | Out-Null } catch { }
    Start-Sleep -Seconds 2
}
$outLen = 0
if (Test-Path $out) { $outLen = (Get-Item $out).Length }
$errLen = 0
if (Test-Path $err) { $errLen = (Get-Item $err).Length }
$quota = $false
$quotaLine = ''
$modelShort = ($Model -split '/')[-1]
if (Test-Path $logFile) {
    $tail = Get-Content $logFile -Tail 600 -ErrorAction SilentlyContinue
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
