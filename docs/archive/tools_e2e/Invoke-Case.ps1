# ARCHIVED 2026-12-15 (B-09): 本文件已退役归档，仅作历史参考，禁止作为测试资产运行。
# 退役原因与残留问题见 docs/archive/tools_e2e/README.md。

# Invoke-Case.ps1 - run one ad-hoc E2E case and print its JSON result.
# Exit code: 0 = PASS, 1 = FAIL.
param(
    [Parameter(Mandatory = $true)][string]$Name,
    [string]$Group = 'adhoc',
    [string[]]$AppArgs = @(),
    [string]$AppArgLine = '',
    [int]$TimeoutSec = 120,
    [int]$SampleMs = 500,
    [int[]]$ExpectedExitCodes = @(0),
    [string]$RequireLogRegex = '',
    [string]$ShotPath = '',
    [switch]$RequireShot,
    [double]$MaxUiP95 = -1,
    [double]$MaxUiMax = -1,
    [double]$MaxRssPeakMb = -1,
    [double]$MaxRssSlope = -1,
    [double]$MaxCpuAvg = -1,
    [double]$MaxCpuTailAvg = -1,
    [double]$MaxStressP95 = -1,
    [double]$MaxStressMaxMs = -1,
    [double]$MaxStressStallRatio = -1,
    [double]$CpuWarmupFrac = 0,
    [string]$Action = 'none',
    [string[]]$ActionKeys = @('34'),
    [int]$ActionStartMs = 1500,
    [int]$ActionIntervalMs = 60,
    [int]$ActionCount = 0,
    [int]$KillAtMs = 0,
    [int]$CloseAtMs = 0,
    [switch]$ExpectedKill,
    [string]$RunId = 'adhoc',
    [string]$EnvJson = ''
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'E2eCommon.ps1')
function Split-ArgLine([string]$s) {
    $out = New-Object System.Collections.ArrayList
    $cur = ''
    $inq = $false
    foreach ($ch in $s.ToCharArray()) {
        if ($ch -eq [char]34) { $inq = -not $inq; continue }
        if ($ch -eq ' ' -and -not $inq) { if ($cur -ne '') { [void]$out.Add($cur); $cur = '' }; continue }
        $cur += $ch
    }
    if ($cur -ne '') { [void]$out.Add($cur) }
    return @($out.ToArray())
}
if ($AppArgLine -ne '') { $AppArgs = Split-ArgLine $AppArgLine }
$envMap = @{}
if ($EnvJson -ne '') {
    $obj = $EnvJson | ConvertFrom-Json
    foreach ($p in $obj.PSObject.Properties) { $envMap[$p.Name] = [string]$p.Value }
}
$keyInts = @()
foreach ($k in $ActionKeys) {
    if ($k -match '^0[xX]') { $keyInts += [Convert]::ToInt32($k.Substring(2), 16) } else { $keyInts += [int]$k }
}
$params = @{
    Name = $Name; Group = $Group; AppArgs = $AppArgs; TimeoutSec = $TimeoutSec; SampleMs = $SampleMs
    ExpectedExitCodes = $ExpectedExitCodes; RequireLogRegex = $RequireLogRegex; ShotPath = $ShotPath
    RequireShot = $RequireShot; MaxUiP95 = $MaxUiP95; MaxUiMax = $MaxUiMax; MaxRssPeakMb = $MaxRssPeakMb
    MaxRssSlope = $MaxRssSlope; MaxCpuAvg = $MaxCpuAvg; MaxCpuTailAvg = $MaxCpuTailAvg
    MaxStressP95 = $MaxStressP95; MaxStressMaxMs = $MaxStressMaxMs; MaxStressStallRatio = $MaxStressStallRatio
    CpuWarmupFrac = $CpuWarmupFrac; Action = $Action; ActionKeys = $keyInts; ActionStartMs = $ActionStartMs
    ActionIntervalMs = $ActionIntervalMs; ActionCount = $ActionCount; KillAtMs = $KillAtMs
    CloseAtMs = $CloseAtMs; ExpectedKill = $ExpectedKill; RunId = $RunId; Env = $envMap
}
$r = Invoke-E2eCase @params
$r | ConvertTo-Json -Depth 8
if ($r.verdict -eq 'PASS') { exit 0 } else { exit 1 }
