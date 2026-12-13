# 一键编译 + 打包 Windows 桌面版（含全部超分模型）。
#
# 用法（仓库根目录或任意目录都可）：
#   powershell -ExecutionPolicy Bypass -File tools\package_windows.ps1
#   powershell -ExecutionPolicy Bypass -File tools\package_windows.ps1 -Verify
#   powershell -ExecutionPolicy Bypass -File tools\package_windows.ps1 -Clean -NoZip
#
# 做的事：
#   1. 必要时配置 CMake（默认复用已有 build 目录，CMakeLists 改动由 ninja 自动重配）
#   2. ninja 编译 jmcomic_qml
#   3. 清空输出目录 → 拷 exe → windeployqt 收集 Qt 运行时/插件/QML 模块
#      → 拷 onnxruntime.dll、OpenSSL、sr_models 下全部 .onnx
#   4. 核对「引擎目录里的每个模型文件都在包里」，缺一个就失败
#   5. 7-Zip 打 zip（没有 7z 时退回 Compress-Archive）
#   6. -Verify：用最小 PATH 跑一遍打包后的 --regress，证明脱离开发环境也能跑
#
# 产物：
#   dist\JMComic-qt-win64\      可直接双击运行的目录
#   dist\JMComic-qt-win64.zip   便携压缩包
param(
    [string]$QtDir = 'C:\Qt\6.12.0\mingw_64',
    [string]$MingwDir = 'C:\Qt\Tools\mingw1310_64',
    [string]$CMake = 'C:\Qt\Tools\CMake_64\bin\cmake.exe',
    [string]$Ninja = 'C:\Qt\Tools\Ninja\ninja.exe',
    [string]$QuicRoot = 'C:\Users\WQ159\jmcomic-build\deps\quic-mingw',
    [string]$OpenSslRoot = 'C:\Users\WQ159\jmcomic-build\deps\openssl41-mingw',
    [string]$BuildDir = '',
    [string]$OutDir = '',
    [switch]$SkipBuild,
    [switch]$Clean,
    [switch]$NoZip,
    [switch]$Verify
)

$ErrorActionPreference = 'Stop'

$RepoRoot = Split-Path -Parent $PSScriptRoot
$SrcDir = Join-Path $RepoRoot 'cpp\shell\qmlui'
if (-not $BuildDir) { $BuildDir = Join-Path $SrcDir 'build' }
if (-not $OutDir) { $OutDir = Join-Path $RepoRoot 'dist\JMComic-qt-win64' }
$ZipPath = "$OutDir.zip"
$WinDeployQt = Join-Path $QtDir 'bin\windeployqt.exe'

function Step([string]$text) { Write-Host "`n==> $text" -ForegroundColor Cyan }
function Fail([string]$text) { throw "[x] $text" }

function Remove-TreeSafely([string]$target) {
    if ([string]::IsNullOrWhiteSpace($target)) { Fail 'Empty deletion target' }
    $full = [System.IO.Path]::GetFullPath($target)
    if ($full -eq [System.IO.Path]::GetPathRoot($full)) { Fail 'Root deletion target' }
    if (Test-Path -LiteralPath $full) { Remove-Item -LiteralPath $full -Recurse -Force }
}

# ---------------------------------------------------------------- 前置检查
Step '检查工具链'
foreach ($p in @($QtDir, $MingwDir, $CMake, $Ninja, $WinDeployQt)) {
    if (-not (Test-Path -LiteralPath $p)) { Fail "找不到 $p" }
}
if (-not (Test-Path -LiteralPath $SrcDir)) { Fail "找不到源码目录 $SrcDir" }
Write-Host "仓库根: $RepoRoot"
Write-Host "构建目录: $BuildDir"
Write-Host "输出目录: $OutDir"

$env:PATH = "$MingwDir\bin;$QtDir\bin;$env:PATH"

# ---------------------------------------------------------------- 编译
if ($SkipBuild) {
    Step '跳过编译（-SkipBuild）'
} else {
    if ($Clean) {
        Step '清理构建目录（-Clean）'
        Remove-TreeSafely $BuildDir
    }
    if (-not (Test-Path -LiteralPath (Join-Path $BuildDir 'build.ninja'))) {
        Step '配置 CMake'
        & $CMake -S $SrcDir -B $BuildDir -G Ninja `
            -DCMAKE_BUILD_TYPE=Release `
            -DCMAKE_PREFIX_PATH=$QtDir `
            -DCMAKE_C_COMPILER="$MingwDir\bin\gcc.exe" `
            -DCMAKE_CXX_COMPILER="$MingwDir\bin\g++.exe" `
            -DCMAKE_MAKE_PROGRAM=$Ninja `
            -DJM_WITH_QUIC=ON `
            -DJM_QUIC_ROOT=$QuicRoot `
            -DJM_OPENSSL41_ROOT=$OpenSslRoot
        if ($LASTEXITCODE -ne 0) { Fail 'CMake 配置失败' }
    }
    Step '编译'
    & $Ninja -C $BuildDir
    if ($LASTEXITCODE -ne 0) { Fail '编译失败' }
}

$exe = Join-Path $BuildDir 'jmcomic_qml.exe'
if (-not (Test-Path -LiteralPath $exe)) { Fail "没有编译产物 $exe" }

# ---------------------------------------------------------------- 打包
Step '清空输出目录'
# 输出目录里的 exe 还在跑时，它的 DLL 会被锁住，删不掉：一键脚本先把它们结束掉。
$running = @(Get-Process -Name 'jmcomic_qml' -ErrorAction SilentlyContinue |
    Where-Object { $_.Path -and $_.Path.StartsWith($OutDir, [System.StringComparison]::OrdinalIgnoreCase) })
if ($running.Count -gt 0) {
    Write-Host ("  结束占用输出目录的进程：" + (($running | ForEach-Object { $_.Id }) -join ', ')) -ForegroundColor Yellow
    $running | Stop-Process -Force
    Start-Sleep -Milliseconds 800
}
Remove-TreeSafely $OutDir
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

Step '拷贝主程序'
Copy-Item -LiteralPath $exe -Destination $OutDir -Force

Step 'windeployqt 收集 Qt 运行时'
& $WinDeployQt --release --compiler-runtime --no-translations `
    --qmldir (Join-Path $SrcDir 'qml') (Join-Path $OutDir 'jmcomic_qml.exe') | Out-Null
if ($LASTEXITCODE -ne 0) { Fail 'windeployqt 失败' }

Step '拷贝超分运行时与模型'
foreach ($dll in @('onnxruntime.dll', 'libssl-4-x64.dll', 'libcrypto-4-x64.dll')) {
    $src = Join-Path $BuildDir $dll
    if (Test-Path -LiteralPath $src) {
        Copy-Item -LiteralPath $src -Destination $OutDir -Force
    } else {
        Write-Host "  (跳过 $dll：构建目录里没有)" -ForegroundColor Yellow
    }
}
$modelSrc = Join-Path $BuildDir 'sr_models'
$modelDst = Join-Path $OutDir 'sr_models'
if (-not (Test-Path -LiteralPath $modelSrc)) { Fail "构建目录里没有 sr_models：$modelSrc" }
New-Item -ItemType Directory -Force -Path $modelDst | Out-Null
Copy-Item -Path (Join-Path $modelSrc '*.onnx') -Destination $modelDst -Force

# ---------------------------------------------------------------- 模型完整性
Step '核对超分模型是否齐全'
$engine = Join-Path $RepoRoot 'cpp\shell\sr_engine.cpp'
$catalog = [regex]::Matches((Get-Content -LiteralPath $engine -Raw), '"([A-Za-z0-9_\.]+\.onnx)"') |
    ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique
$packaged = (Get-ChildItem -LiteralPath $modelDst -Filter '*.onnx' -File |
    Select-Object -ExpandProperty Name) | Sort-Object -Unique
$missing = @($catalog | Where-Object { $packaged -notcontains $_ })
if ($missing.Count -gt 0) { Fail ("缺少超分模型：" + ($missing -join ', ')) }
Write-Host "  目录项 $($catalog.Count) 个，包内 $($packaged.Count) 个，缺 $($missing.Count) 个"

# ---------------------------------------------------------------- 压缩
if ($NoZip) {
    Step '跳过压缩（-NoZip）'
} else {
    Step '打 zip'
    $sevenZip = @('C:\Program Files\7-Zip\7z.exe', 'C:\Program Files (x86)\7-Zip\7z.exe') |
        Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
    if (Test-Path -LiteralPath $ZipPath) { Remove-Item -LiteralPath $ZipPath -Force }
    if ($sevenZip) {
        & $sevenZip a -tzip -mx=3 $ZipPath $OutDir | Out-Null
        if ($LASTEXITCODE -ne 0) { Fail '7-Zip 打包失败' }
    } else {
        Write-Host '  (没有 7-Zip，退回 Compress-Archive，速度较慢)' -ForegroundColor Yellow
        Compress-Archive -Path $OutDir -DestinationPath $ZipPath -Force
    }
}

# ---------------------------------------------------------------- 验证
if ($Verify) {
    Step '验证打包结果（最小 PATH 跑 --regress）'
    $oldPath = $env:PATH
    try {
        # 只留系统目录：证明不依赖开发机的 Qt / MinGW
        $env:PATH = 'C:\Windows\System32;C:\Windows'
        $env:JM_REPO_ROOT = $RepoRoot
        & (Join-Path $OutDir 'jmcomic_qml.exe') --regress
        if ($LASTEXITCODE -ne 0) { Fail '打包后的门禁没有通过' }
    } finally {
        $env:PATH = $oldPath
        Remove-Item Env:\JM_REPO_ROOT -ErrorAction SilentlyContinue
    }
}

# ---------------------------------------------------------------- 汇总
Step '完成'
$files = Get-ChildItem -LiteralPath $OutDir -Recurse -File
$sizeMb = [math]::Round((($files | Measure-Object Length -Sum).Sum / 1MB), 1)
Write-Host ("目录: {0}  ({1} 个文件, {2} MB)" -f $OutDir, $files.Count, $sizeMb)
if (-not $NoZip -and (Test-Path -LiteralPath $ZipPath)) {
    $zipMb = [math]::Round(((Get-Item -LiteralPath $ZipPath).Length / 1MB), 1)
    Write-Host ("压缩包: {0}  ({1} MB)" -f $ZipPath, $zipMb)
}
Write-Host '直接双击 jmcomic_qml.exe 即可运行（无需安装 Qt / MinGW）。'
