# ComicGrid layout gate: computed columns vs actual first-row delegates.
# Runs the desktop binary in --gridcheck mode (isolated config, network blocked).
# Exits: 0 = PASS, 1 = FAIL, 2 = ENV (missing exe / Qt).
param(
    [string]$ExePath = '',
    [string]$QtDir = $env:QTDIR,
    [int]$TimeoutMs = 180000
)
$ErrorActionPreference = 'Stop'

$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if (-not $ExePath) {
    $ExePath = Join-Path $repo 'cpp\shell\qmlui\build\jmcomic_qml.exe'
}

# Qt DLLs for the local build: QTDIR/param first, then probe common installs.
$qtBin = ''
$cands = @()
if ($QtDir) {
    $cands += (Join-Path $QtDir 'bin')
    $cands += $QtDir
}
$cands += 'C:\Qt\6.12.0\mingw_64\bin'
foreach ($c in $cands) {
    if ($c -and (Test-Path -LiteralPath (Join-Path $c 'Qt6Core.dll'))) {
        $qtBin = (Resolve-Path -LiteralPath $c).Path
        break
    }
}
if (-not $qtBin) {
    Write-Host '[ENV FAIL] Qt6 bin not found (set QTDIR or -QtDir)' -ForegroundColor Red
    exit 2
}
$env:PATH = "$qtBin;$env:PATH"
foreach ($mb in @('C:\Qt\Tools\mingw1310_64\bin')) {
    if (Test-Path -LiteralPath $mb) { $env:PATH = "$mb;$env:PATH" }
}

if (-not (Test-Path -LiteralPath $ExePath)) {
    Write-Host "[fail] exe not found: $ExePath" -ForegroundColor Red
    exit 2
}

Write-Host "==> $ExePath --gridcheck"
$tmpOut = [IO.Path]::GetTempFileName()
$tmpErr = [IO.Path]::GetTempFileName()
$code = -1
try {
    # Start-Process with explicit timeout so a stuck run cannot wedge the gate.
    $ErrorActionPreference = 'Continue'
    $p = Start-Process -FilePath $ExePath -ArgumentList '--gridcheck' -NoNewWindow -PassThru `
                       -RedirectStandardOutput $tmpOut -RedirectStandardError $tmpErr
    # Windows PowerShell 5.1: ExitCode is null unless the process handle was touched.
    $null = $p.Handle
    if (-not $p.WaitForExit($TimeoutMs)) {
        try { $p.Kill() } catch { }
        Write-Host ("[fail] gridcheck timeout after {0}ms" -f $TimeoutMs) -ForegroundColor Red
        exit 1
    }
    $code = $p.ExitCode
    $ErrorActionPreference = 'Stop'
    $out = @(Get-Content -LiteralPath $tmpOut -ErrorAction SilentlyContinue) +
           @(Get-Content -LiteralPath $tmpErr -ErrorAction SilentlyContinue)
} finally {
    Remove-Item -LiteralPath $tmpOut, $tmpErr -Force -ErrorAction SilentlyContinue
}
$out | ForEach-Object { Write-Host $_ }

$grid = @($out | Where-Object { $_ -match '\[GRID\]' })
$fail = @($grid | Where-Object { $_ -match '^\s*FAIL' })
$ok = @($grid | Where-Object { $_ -match '^\s*ok' })
$summary = @($out | Where-Object { $_ -match '^PASS \d+ / FAIL \d+' })

if ($grid.Count -eq 0) {
    Write-Host '[fail] no [GRID] checks were emitted' -ForegroundColor Red
    exit 1
}
if ($fail.Count -gt 0) {
    Write-Host ("[fail] {0} grid check(s) failed" -f $fail.Count) -ForegroundColor Red
    exit 1
}
if ($summary.Count -eq 0 -or $code -ne 0) {
    Write-Host ("[fail] regression exit={0}, summary={1}" -f $code, ($summary -join ';')) -ForegroundColor Red
    exit 1
}
Write-Host ("[ok] {0} grid checks passed ({1})" -f $ok.Count, $summary[0]) -ForegroundColor Green
exit 0
