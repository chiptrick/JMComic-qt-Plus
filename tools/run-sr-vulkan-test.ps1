# 实际跑通 Vulkan 超分路径的测试脚本。
#
# 它做三件事：
#   1. 构建 cpp/shell/host_tests 的 test_sr_vulkan 目标（Ninja + MinGW）；
#   2. 补齐运行时环境（着色器 qsb / 模型 / onnxruntime.dll 三个目录）；
#   3. 运行测试并把退出码原样传出来。
#
# 退出码（A-04 统一语义，与 run_host_tests.sh 一致）：
#   0 = PASS（VK-00..VK-E02 全部真实执行并通过）
#   1 = FAIL（断言失败 / 构建失败）
#   3 = ENV / SKIP（缺 qmlui 产物目录 / 缺 exe / 缺 ninja / 测试自身 SKIP：
#       环境不足导致未验证，非通过）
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
    if (-not (Test-Path $p)) {
        # 测试资产缺失属于环境不足（ENV），不是被测逻辑失败：返回 3，不计通过。
        Write-Host "[env] 缺少目录：$p（先构建 cpp/shell/qmlui）"
        Write-Host "[env] SKIP：环境不足，未验证 Vulkan 超分路径"
        exit 3
    }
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
    if (-not (Get-Command ninja -ErrorAction SilentlyContinue)) {
        Write-Host "[env] 找不到 ninja（把 Ninja 加入 PATH，或用 -NoBuild 直接运行已有 exe）"
        exit 3
    }
    & ninja -C $BuildDir test_sr_vulkan
    if ($LASTEXITCODE -ne 0) {
        # 编译/链接失败是真实失败，不能归为环境不足。
        Write-Host "[fail] 构建失败（exit=$LASTEXITCODE）"
        exit 1
    }
}

$exe = Join-Path $repo "$BuildDir/test_sr_vulkan.exe"
if (-not (Test-Path $exe)) {
    # 缺 exe 属于环境/构建产物缺失（没构建过），按 ENV 返回，不得当作通过。
    Write-Host "[env] 找不到 $exe（先构建 test_sr_vulkan，或去掉 -NoBuild）"
    exit 3
}

Write-Host "`n-- 运行 --"
& $exe
$code = $LASTEXITCODE
$label = switch ($code) {
    0 { "PASS" }
    1 { "FAIL" }
    3 { "ENV/SKIP（环境不足，未验证）" }
    default { "UNKNOWN" }
}
Write-Host "`nexit code = $code ($label)"
exit $code
