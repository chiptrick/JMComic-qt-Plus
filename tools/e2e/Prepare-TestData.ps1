# Prepare-TestData.ps1 - build deterministic test data for the desktop E2E plan.
# ASCII only. Requires the bundled python (Pillow + numpy) from load_workspace_dependencies.
param(
    [string]$Python = '',
    [string]$RealPages = 'C:\Users\WQ159\AppData\LocalLow\JMComic\JMComic\chapters\313833'
)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$out = Join-Path $here 'testdata'

if (-not $Python) {
    $cand = Get-Command python -ErrorAction SilentlyContinue
    if ($cand) { $Python = $cand.Source }
}
if (-not $Python -or -not (Test-Path $Python)) {
    throw 'python not found; pass -Python <path to bundled python.exe>'
}
Write-Output "python: $Python"
Write-Output "out: $out"
& $Python (Join-Path $here 'gen_testdata.py') --out $out --real-pages $RealPages
if ($LASTEXITCODE -ne 0) { throw "gen_testdata.py failed: $LASTEXITCODE" }
Get-ChildItem $out -Directory | ForEach-Object {
    $n = @(Get-ChildItem $_.FullName -File).Count
    $mb = [math]::Round((Get-ChildItem $_.FullName -File | Measure-Object Length -Sum).Sum / 1MB, 1)
    Write-Output ("{0}: {1} files {2} MB" -f $_.Name, $n, $mb)
}
Write-Output 'Prepare-TestData: OK'
