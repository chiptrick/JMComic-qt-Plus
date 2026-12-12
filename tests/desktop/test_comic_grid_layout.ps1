# ComicGrid layout gate: computed columns vs actual first-row delegates.
# Runs the desktop binary in --gridcheck mode (isolated config, network blocked).
param(
    [string]$ExePath = ''
)
$ErrorActionPreference = 'Stop'

# Qt DLLs for the local build.
$qtBin = 'C:\Qt\6.12.0\mingw_64\bin'
if (Test-Path -LiteralPath $qtBin) { $env:PATH = "$qtBin;$env:PATH" }

$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if (-not $ExePath) {
    $ExePath = Join-Path $repo 'cpp\shell\qmlui\build\jmcomic_qml.exe'
}
if (-not (Test-Path -LiteralPath $ExePath)) {
    Write-Host "[fail] exe not found: $ExePath" -ForegroundColor Red
    exit 2
}

Write-Host "==> $ExePath --gridcheck"
# This app writes diagnostics to stderr; PS 5.1 must not treat them as fatal.
$ErrorActionPreference = 'Continue'
$out = & $ExePath --gridcheck 2>&1
$code = $LASTEXITCODE
$ErrorActionPreference = 'Stop'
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