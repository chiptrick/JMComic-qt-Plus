# 实际跑通 Vulkan 超分路径的测试脚本。
#
# 它做三件事：
#   1. 构建 cpp/shell/host_tests 的 test_sr_vulkan 目标（Ninja + MinGW）；
#   2. 补齐运行时环境（着色器 qsb / 模型 / onnxruntime.dll 三个目录）；
#   3. 运行测试并把退出码原样传出来（非 0 = 有 FAIL）。
#
# 用法：
#   powershell -ExecutionPolicy Bypass -File tools\run-sr-vulkan-test.ps1
#   powershell -ExecutionPolicy Bypass -File tools\run-sr-vulkan-test.ps1 -Backend vulkan
#   powershell -ExecutionPolicy Bypass -File tools\run-sr-vulkan-test.ps1 -NoBuild
#
# 前置条件：
#   * 已配置过 cpp/shell/host_tests/build-win（cmake -S cpp/shell/host_tests -B ... -G Ninja）
#   * cpp/shell/qmlui/build 已构建过（着色器 qsb、sr_models、onnxruntime.dll 都在那里）
#   * 机器有可用 Vulkan 驱动（vulkan-1.dll + ICD）

[CmdletBinding()]
param(
    [string]$Backend = "",          # 留空 = 不覆盖；可填 vulkan / cpu / auto
    [string]$BuildDir = "cpp/shell/host_tests/build-win",
    [string]$AppBuildDir = "cpp/shell/qmlui/build",
    [switch]$NoBuild
)

$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
Set-Location $repo

$qtBin = "C:\Qt\6.12.0\mingw_64\bin"
$mingwBin = "C:\Qt\Tools\mingw1310_64\bin"
$env:PATH = "$qtBin;$mingwBin;$env:PATH"

# ---- 环境：着色器 / 模型 / ORT ----
# 着色器必须显式给目录：host_tests 不链接 qrc，LoadShaderBytes 只剩 JM_VK_SHADER_DIR
# 这一条路；不给就会"缺少着色器 xxx.qsb"并静默退回 CPU（看起来像 Vulkan 坏了）。
$shaderDir = Join-Path $repo "$AppBuildDir/generated/vkshaders"
$modelDir = Join-Path $repo "$AppBuildDir/sr_models"
$ortDir = Join-Path $repo $AppBuildDir

foreach ($p in @($shaderDir, $modelDir, $ortDir)) {
    if (-not (Test-Path $p)) { throw "缺少目录：$p（先构建 cpp/shell/qmlui）" }
}
$env:JM_VK_SHADER_DIR = $shaderDir
$env:JM_SR_MODEL_DIR = $modelDir
$env:JM_ORT_DIR = $ortDir
if ($Backend) { $env:JM_SR_BACKEND = $Backend } else { Remove-Item Env:\JM_SR_BACKEND -ErrorAction SilentlyContinue }

Write-Host "== Vulkan 超分路径实测 =="
Write-Host "shader dir : $shaderDir"
Write-Host "model  dir : $modelDir"
Write-Host "ort    dir : $ortDir"
if ($Backend) { Write-Host "backend    : $Backend (JM_SR_BACKEND)" }

if (-not $NoBuild) {
    Write-Host "`n-- 构建 test_sr_vulkan --"
    & ninja -C $BuildDir test_sr_vulkan
    if ($LASTEXITCODE -ne 0) { throw "构建失败（exit=$LASTEXITCODE）" }
}

$exe = Join-Path $repo "$BuildDir/test_sr_vulkan.exe"
if (-not (Test-Path $exe)) { throw "找不到 $exe" }

Write-Host "`n-- 运行 --"
& $exe
$code = $LASTEXITCODE
Write-Host "`nexit code = $code"
exit $code
