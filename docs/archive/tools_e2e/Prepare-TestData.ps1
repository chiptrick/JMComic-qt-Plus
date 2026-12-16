# ARCHIVED 2026-12-15 (B-09): 本文件已退役归档，仅作历史参考，禁止作为测试资产运行。
# 退役原因与残留问题见 docs/archive/tools_e2e/README.md。
#
# Prepare-TestData.ps1 - build deterministic test data for the archived desktop E2E plan.
# E-10 契约：夹具生成器保留在 tools/e2e/gen_testdata.py（固定 26 页 + manifest.json）；
# 本脚本只做转发，且已去掉作者本机绝对路径（原 P2-36 / E-03）。
# Requires the bundled python (Pillow + numpy) from load_workspace_dependencies.
param(
    [string]$Python = '',
    [string]$RealPages = ''
)
$ErrorActionPreference = 'Stop'
# docs/archive/tools_e2e -> 仓库根
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$gen = Join-Path $repo 'tools\e2e\gen_testdata.py'
$out = Join-Path $repo 'tools\e2e\testdata'
if (-not (Test-Path -LiteralPath $gen)) {
    throw "fixture generator missing: $gen"
}

if (-not $Python) {
    $cand = Get-Command python -ErrorAction SilentlyContinue
    if ($cand) { $Python = $cand.Source }
}
if (-not $Python -or -not (Test-Path $Python)) {
    throw 'python not found; pass -Python <path to bundled python.exe>'
}
Write-Output "python: $Python"
Write-Output "out: $out"
$genArgs = @($gen, '--out', $out)
if (-not [string]::IsNullOrWhiteSpace($RealPages)) {
    $genArgs += @('--real-pages', $RealPages)
}
& $Python @genArgs
if ($LASTEXITCODE -ne 0) { throw "gen_testdata.py failed: $LASTEXITCODE" }
Get-ChildItem $out -Directory | ForEach-Object {
    $n = @(Get-ChildItem $_.FullName -File).Count
    $mb = [math]::Round((Get-ChildItem $_.FullName -File | Measure-Object Length -Sum).Sum / 1MB, 1)
    Write-Output ("{0}: {1} files {2} MB" -f $_.Name, $n, $mb)
}
$manifest = Join-Path $out 'manifest.json'
if (Test-Path -LiteralPath $manifest) {
    Write-Output ("manifest: {0} (pages_standard={1})" -f $manifest, ((Get-Content -LiteralPath $manifest -Raw -Encoding UTF8 | ConvertFrom-Json).pages_standard))
}
Write-Output 'Prepare-TestData: OK'
