#requires -version 5.1
<#
.SYNOPSIS
  Desktop single-instance / concurrent-instance gate for jmcomic_qml.exe.

.DESCRIPTION
  产品已实现单实例（main.cpp: SingleInstance::TryActivateExisting / StartServer，
  single_instance.cpp: pipe 名由 AppPaths::ConfigDir() 的 SHA1 前 12 位决定：
  "jmcomic-" + sha1(QDir(ConfigDir()).absolutePath() 正斜杠规范化).left(12)）。

  本脚本验证真实单实例行为（不再依赖 sleep 竞态）：
    1. 首个实例使用唯一隔离配置（JM_UI_CONFIG/JM_DATA_DIR/JM_CACHE_DIR 位于
       %USERPROFILE%\AppData\LocalLow\jmdesk-concurrent-*；不能用 %TEMP%，
       ProbeWritable 可能拒绝导致回退真实配置），等待窗口出现且单实例 named pipe
       \\.\pipe\jmcomic-<sha1前12位> 就绪（确定性等待，不是 sleep）。
    2. (a) 同配置启动第二实例：必须很快自行 exit 0（不是被强杀），stderr 含
       "single-instance" 提示；首个实例仍存活、窗口仍有效/可见；隔离配置未被写坏
       （无 *.corrupt-*，ui.ini 字节/取值不变，v1 迁移只发生一次且落在隔离目录）。
    3. (b) 另一隔离配置目录再启一个实例：两个实例（不同单实例 pipe）可并存，
       均存活、窗口有效。
    4. 清理所有进程与临时目录；断言失败 exit 1；缺 exe/Qt/MinGW/隔离目录不可写 exit 2。

  隔离生效判据（与应用真实行为绑定，不靠猜）：
    - 配置目录：预置 v1 ui.ini（无 meta/schemaVersion）→ DataMigrator 在隔离目录内
      写入 schemaVersion=2 并生成 backup\v1\ui.ini，且原 themeMode=dark 保留。
    - 数据目录：预置未完成下载任务 meta（state=queued）→ 启动时 LoadPersisted 在
      隔离 data 目录内把它改写为 state=interrupted。

  编码：UTF-8 with BOM（PowerShell 5.1 需要 BOM 才能正确解析中文）。
  退出码：0 = 全部通过；1 = 断言失败；2 = 环境缺失（exe / Qt / MinGW / 隔离根）。
#>
[CmdletBinding()]
param(
    [string]$ExePath = "",
    [string]$QtBin = "",
    [string]$MingwBin = "",
    [int]$WindowTimeoutSec = 30,
    [int]$PipeTimeoutSec = 15,
    [int]$ExitTimeoutSec = 15
)

$ErrorActionPreference = 'Stop'
$script:PassCount = 0
$script:FailCount = 0
$script:Apps = New-Object System.Collections.ArrayList
$script:TwoGB = [int64]2147483648

# ---------------------------------------------------------------------------
# 环境解析：exe / Qt / MinGW（参数 > 环境变量 > 自动探测；缺失 exit 2）
# ---------------------------------------------------------------------------
$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if ([string]::IsNullOrWhiteSpace($ExePath)) {
    $ExePath = Join-Path $repoRoot "cpp\shell\qmlui\build\jmcomic_qml.exe"
}
$script:ExeFile = [IO.Path]::GetFullPath($ExePath)
$script:ExeDir = Split-Path -Parent $script:ExeFile

$qtCandidates = New-Object System.Collections.ArrayList
if (-not [string]::IsNullOrWhiteSpace($env:QTDIR)) { [void]$qtCandidates.Add((Join-Path $env:QTDIR "bin")) }
[void]$qtCandidates.Add("C:\Qt\6.12.0\mingw_64\bin")
if (Test-Path -LiteralPath "C:\Qt") {
    Get-ChildItem -LiteralPath "C:\Qt" -Directory -ErrorAction SilentlyContinue |
        Sort-Object Name -Descending |
        ForEach-Object { [void]$qtCandidates.Add((Join-Path $_.FullName "mingw_64\bin")) }
}
$resolvedQt = $null
if (-not [string]::IsNullOrWhiteSpace($QtBin)) {
    if (Test-Path -LiteralPath (Join-Path $QtBin "Qt6Core.dll") -PathType Leaf) {
        $resolvedQt = [IO.Path]::GetFullPath($QtBin)
    }
} else {
    foreach ($c in $qtCandidates) {
        if (-not [string]::IsNullOrWhiteSpace($c) -and (Test-Path -LiteralPath (Join-Path $c "Qt6Core.dll") -PathType Leaf)) {
            $resolvedQt = [IO.Path]::GetFullPath($c)
            break
        }
    }
}

$mingwCandidates = New-Object System.Collections.ArrayList
if (-not [string]::IsNullOrWhiteSpace($env:QTDIR)) {
    $qtRoot = Split-Path -Parent (Split-Path -Parent $env:QTDIR)
    if (-not [string]::IsNullOrWhiteSpace($qtRoot)) {
        [void]$mingwCandidates.Add((Join-Path $qtRoot "Tools\mingw1310_64\bin"))
    }
}
[void]$mingwCandidates.Add("C:\Qt\Tools\mingw1310_64\bin")
if (Test-Path -LiteralPath "C:\Qt\Tools") {
    Get-ChildItem -LiteralPath "C:\Qt\Tools" -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -like "mingw*" } |
        Sort-Object Name -Descending |
        ForEach-Object { [void]$mingwCandidates.Add((Join-Path $_.FullName "bin")) }
}
$resolvedMingw = $null
if (-not [string]::IsNullOrWhiteSpace($MingwBin)) {
    if (Test-Path -LiteralPath (Join-Path $MingwBin "libstdc++-6.dll") -PathType Leaf) {
        $resolvedMingw = [IO.Path]::GetFullPath($MingwBin)
    }
} else {
    foreach ($c in $mingwCandidates) {
        if (-not [string]::IsNullOrWhiteSpace($c) -and (Test-Path -LiteralPath (Join-Path $c "libstdc++-6.dll") -PathType Leaf)) {
            $resolvedMingw = [IO.Path]::GetFullPath($c)
            break
        }
    }
}

$envFail = $false
if (-not (Test-Path -LiteralPath $script:ExeFile -PathType Leaf)) {
    Write-Host ("[ENV FAIL] exe missing: " + $script:ExeFile)
    $envFail = $true
}
if ($null -eq $resolvedQt) {
    if (-not [string]::IsNullOrWhiteSpace($QtBin)) {
        Write-Host ("[ENV FAIL] -QtBin invalid (Qt6Core.dll not found): " + $QtBin)
    } else {
        Write-Host ("[ENV FAIL] Qt bin not found (need Qt6Core.dll; set QTDIR or -QtBin; tried: " + ($qtCandidates -join "; ") + ")")
    }
    $envFail = $true
}
if ($null -eq $resolvedMingw) {
    if (-not [string]::IsNullOrWhiteSpace($MingwBin)) {
        Write-Host ("[ENV FAIL] -MingwBin invalid (libstdc++-6.dll not found): " + $MingwBin)
    } else {
        Write-Host ("[ENV FAIL] MinGW bin not found (need libstdc++-6.dll; set -MingwBin; tried: " + ($mingwCandidates -join "; ") + ")")
    }
    $envFail = $true
}

$userProfile = [Environment]::GetFolderPath('UserProfile')
if ([string]::IsNullOrWhiteSpace($userProfile)) { $userProfile = $env:USERPROFILE }
$localLow = $null
if (-not [string]::IsNullOrWhiteSpace($userProfile)) {
    $localLow = Join-Path $userProfile "AppData\LocalLow"
    if (-not (Test-Path -LiteralPath $localLow)) {
        try { [void](New-Item -ItemType Directory -Force -Path $localLow -ErrorAction Stop) }
        catch { Write-Host ("[ENV FAIL] cannot create LocalLow root: " + $localLow + " (" + $_.Exception.Message + ")"); $envFail = $true }
    }
} else {
    Write-Host "[ENV FAIL] cannot resolve user profile for LocalLow isolation root"
    $envFail = $true
}
if ($envFail) { exit 2 }

$origPath = $env:PATH
$env:PATH = $resolvedQt + ";" + $resolvedMingw + ";" + $env:PATH

# ---------------------------------------------------------------------------
# 小工具
# ---------------------------------------------------------------------------
function Write-Info {
    param([string]$Message)
    Write-Host ("[INFO] " + $Message)
}

function Assert-True {
    param([bool]$Condition, [string]$Name, [string]$Actual)
    if ([string]::IsNullOrEmpty($Actual)) { $Actual = "<empty>" }
    if ($Condition) {
        $script:PassCount++
        Write-Host ("[PASS] " + $Name + " | actual=" + $Actual)
    } else {
        $script:FailCount++
        Write-Host ("[FAIL] " + $Name + " | actual=" + $Actual)
    }
}

function Get-ExitCodeDesc {
    param($Code)
    if ($null -eq $Code) { return "<unknown>" }
    $i = 0
    try { $i = [int]$Code } catch { return ("<invalid " + $Code + ">") }
    if ($i -eq 0) { return "0 (normal)" }
    $u = [BitConverter]::ToUInt32([BitConverter]::GetBytes($i), 0)
    $hex = $u.ToString("X8")
    $names = @{
        'C0000005' = 'ACCESS_VIOLATION'
        'C0000409' = 'STACK_BUFFER_OVERRUN'
        'C00000FD' = 'STACK_OVERFLOW'
        'C0000374' = 'HEAP_CORRUPTION'
        'C0000135' = 'DLL_NOT_FOUND'
        'C0000139' = 'ENTRYPOINT_NOT_FOUND'
        'C0000008' = 'INVALID_HANDLE'
        'E06D7363' = 'UNHANDLED_CPP_EXCEPTION'
    }
    if ($names.ContainsKey($hex)) { return ("" + $i + " (0x" + $hex + " " + $names[$hex] + ")") }
    return ("" + $i + " (0x" + $hex + ")")
}

function Test-AliveProc {
    param($Proc)
    if ($null -eq $Proc) { return $false }
    try { $Proc.Refresh(); return (-not $Proc.HasExited) } catch { return $false }
}

function Read-TextFileSafe {
    param([string]$Path, [int]$Retries = 10)
    for ($i = 0; $i -lt $Retries; $i++) {
        try {
            if (Test-Path -LiteralPath $Path -PathType Leaf) {
                return [IO.File]::ReadAllText($Path, [Text.Encoding]::UTF8)
            }
        } catch { }
        Start-Sleep -Milliseconds 100
    }
    return ""
}

function Get-FileHashSafe {
    param([string]$Path)
    try {
        if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $null }
        return (Get-FileHash -LiteralPath $Path -Algorithm SHA256 -ErrorAction Stop).Hash
    } catch { return $null }
}

# ---------------------------------------------------------------------------
# Win32（窗口有效性 / 可见性 / 关闭）
# ---------------------------------------------------------------------------
$win32Src = @"
using System;
using System.Runtime.InteropServices;
public static class JmWin32Concurrent
{
    [StructLayout(LayoutKind.Sequential)]
    public struct RECT { public int Left; public int Top; public int Right; public int Bottom; }

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool PostMessage(IntPtr hWnd, uint Msg, IntPtr wParam, IntPtr lParam);

    [DllImport("user32.dll")]
    public static extern bool IsWindow(IntPtr hWnd);

    [DllImport("user32.dll")]
    public static extern bool IsWindowVisible(IntPtr hWnd);

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool GetWindowRect(IntPtr hWnd, out RECT lpRect);
}
"@
if (-not ("JmWin32Concurrent" -as [type])) {
    try { Add-Type -TypeDefinition $win32Src -ErrorAction Stop }
    catch {
        Write-Host ("[ENV FAIL] Add-Type failed: " + $_.Exception.Message)
        exit 2
    }
}

# ---------------------------------------------------------------------------
# 隔离目录与探针
# ---------------------------------------------------------------------------
$unique = (Get-Date -Format "yyyyMMdd_HHmmss_fff") + "_" + $PID
$artifactRoot = Join-Path $PSScriptRoot "_artifacts"
$artifactDir = Join-Path $artifactRoot ("concurrent-" + $unique)
$isoRoot = Join-Path $localLow ("jmdesk-concurrent-" + $unique)
New-Item -ItemType Directory -Force -Path $artifactDir | Out-Null
try {
    New-Item -ItemType Directory -Force -Path $isoRoot -ErrorAction Stop | Out-Null
} catch {
    Write-Host ("[ENV FAIL] cannot create isolation root: " + $isoRoot + " (" + $_.Exception.Message + ")")
    exit 2
}

function New-IsolatedCase {
    param([string]$Name)
    $root = Join-Path $isoRoot $Name
    $cfg = Join-Path $root "cfg"
    $data = Join-Path $root "data"
    $cache = Join-Path $root "cache"
    New-Item -ItemType Directory -Force -Path $cfg, $data, $cache | Out-Null
    # v1 ui.ini（无 schemaVersion）：DataMigrator 会在隔离 cfg 内迁移并备份。
    $ini = "[ui]`r`nthemeMode=dark`r`n`r`n[proxy]`r`nmode=1`r`nproxyHost=127.0.0.1`r`nproxyPort=1`r`nhttp3On=false`r`ndohOn=false`r`nenableEch=false`r`n"
    [IO.File]::WriteAllText((Join-Path $cfg "ui.ini"), $ini, (New-Object System.Text.ASCIIEncoding))
    # 数据目录探针：未完成下载任务 meta 启动时会被改写为 interrupted。
    $metaDir = Join-Path $data "download\iso-probe\iso-probe"
    New-Item -ItemType Directory -Force -Path $metaDir | Out-Null
    $metaPath = Join-Path $metaDir ".jm-download.json"
    [IO.File]::WriteAllText($metaPath, '{"albumId":"iso-probe","chapterId":"iso-probe","albumTitle":"iso","chapterName":"probe","total":1,"done":0,"state":"queued"}')
    return [pscustomobject]@{ Name = $Name; Root = $root; Cfg = $cfg; Data = $data; Cache = $cache; MetaPath = $metaPath }
}

function Get-IsoEnv {
    param([object]$Iso)
    return @{
        'JM_UI_CONFIG' = $Iso.Cfg
        'JM_DATA_DIR' = $Iso.Data
        'JM_CACHE_DIR' = $Iso.Cache
        'QT_FORCE_STDERR_LOGGING' = '1'
        'QT_SCALE_FACTOR' = $null
    }
}

function Start-App {
    param(
        [string[]]$Arguments,
        [string]$StdErrPath,
        [string]$StdOutPath,
        [hashtable]$Env,
        [string]$Tag
    )
    if ($null -eq $Arguments) { $Arguments = @() }
    try {
        # 用 ProcessStartInfo 直接启动（不用 Start-Process -Redirect*：PS 5.1 下
        # 该组合读到的 ExitCode 会失真，0xC000013A），stderr/stdout 异步读取避免管道阻塞。
        $psi = New-Object System.Diagnostics.ProcessStartInfo
        $psi.FileName = $script:ExeFile
        $psi.Arguments = ($Arguments -join ' ')
        $psi.WorkingDirectory = $script:ExeDir
        $psi.UseShellExecute = $false
        $psi.RedirectStandardOutput = $true
        $psi.RedirectStandardError = $true
        $psi.StandardOutputEncoding = [Text.Encoding]::UTF8
        $psi.StandardErrorEncoding = [Text.Encoding]::UTF8
        foreach ($k in @($Env.Keys)) {
            if ($null -eq $Env[$k]) {
                if ($psi.EnvironmentVariables.ContainsKey($k)) { $psi.EnvironmentVariables.Remove($k) }
            } else {
                $psi.EnvironmentVariables[$k] = [string]$Env[$k]
            }
        }
        $p = [System.Diagnostics.Process]::Start($psi)
        $outTask = $p.StandardOutput.ReadToEndAsync()
        $errTask = $p.StandardError.ReadToEndAsync()
        $app = [pscustomobject]@{
            Proc = $p
            OutTask = $outTask
            ErrTask = $errTask
            ErrPath = $StdErrPath
            OutPath = $StdOutPath
            Tag = $Tag
        }
        [void]$script:Apps.Add($app)
        return $app
    } catch {
        Assert-True $false ($Tag + " process started") ("start threw: " + $_.Exception.Message)
        return $null
    }
}

function Save-AppLogs {
    param($App)
    $outText = ""
    $errText = ""
    try { if ($App.OutTask.Wait(3000)) { $outText = [string]$App.OutTask.Result } } catch { }
    try { if ($App.ErrTask.Wait(3000)) { $errText = [string]$App.ErrTask.Result } } catch { }
    $utf8 = New-Object System.Text.UTF8Encoding($false)
    try { if (-not [string]::IsNullOrEmpty($App.OutPath)) { [IO.File]::WriteAllText($App.OutPath, $outText, $utf8) } } catch { }
    try { if (-not [string]::IsNullOrEmpty($App.ErrPath)) { [IO.File]::WriteAllText($App.ErrPath, $errText, $utf8) } } catch { }
    return [pscustomobject]@{ Stdout = $outText; Stderr = $errText }
}

function Wait-Window {
    param($Proc, [int]$TimeoutSec)
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $handle = [int64]0
    $exitedEarly = $false
    while ($sw.Elapsed.TotalSeconds -lt $TimeoutSec) {
        try { $Proc.Refresh() } catch { }
        if ($Proc.HasExited) { $exitedEarly = $true; break }
        try {
            $h = [int64]$Proc.MainWindowHandle.ToInt64()
            if ($h -ne 0) { $handle = $h; break }
        } catch { }
        Start-Sleep -Milliseconds 100
    }
    $sw.Stop()
    try { $Proc.Refresh() } catch { }
    $alive = -not $Proc.HasExited
    if ($alive -and $handle -eq 0) {
        try { $handle = [int64]$Proc.MainWindowHandle.ToInt64() } catch { }
    }
    $exitCode = $null
    if ($exitedEarly -or (-not $alive)) {
        try { $exitCode = $Proc.ExitCode } catch { }
    }
    return [pscustomobject]@{
        Handle = [int64]$handle
        ElapsedMs = [int]$sw.ElapsedMilliseconds
        Alive = [bool]$alive
        ExitedEarly = [bool]$exitedEarly
        ExitCode = $exitCode
    }
}

function Test-WindowValid {
    param([int64]$Handle, [string]$Label)
    $hwnd = [IntPtr]([int64]$Handle)
    $isWin = $false
    $visible = $false
    $w = 0; $h = 0
    if ($hwnd -ne [IntPtr]::Zero) {
        $isWin = [JmWin32Concurrent]::IsWindow($hwnd)
        if ($isWin) {
            $visible = [JmWin32Concurrent]::IsWindowVisible($hwnd)
            $rect = New-Object 'JmWin32Concurrent+RECT'
            if ([JmWin32Concurrent]::GetWindowRect($hwnd, [ref]$rect)) {
                $w = $rect.Right - $rect.Left
                $h = $rect.Bottom - $rect.Top
            }
        }
    }
    Assert-True ($isWin -and $visible -and $w -gt 0 -and $h -gt 0) ($Label + " window valid and visible") `
        ("isWindow=" + $isWin + ";visible=" + $visible + ";w=" + $w + ";h=" + $h + ";handle=" + $Handle)
}

# ---------------------------------------------------------------------------
# 单实例 pipe 名（与 cpp/shell/ui/single_instance.cpp:15-20 一致）
# ---------------------------------------------------------------------------
function Get-SingleInstancePipeName {
    param([string]$ConfigDir)
    $norm = (([IO.Path]::GetFullPath($ConfigDir)).TrimEnd('\')) -replace '\\', '/'
    $sha1 = [System.Security.Cryptography.SHA1]::Create()
    try {
        $bytes = $sha1.ComputeHash([Text.Encoding]::UTF8.GetBytes($norm))
    } finally {
        $sha1.Dispose()
    }
    $hex = -join ($bytes | ForEach-Object { $_.ToString('x2') })
    return "jmcomic-" + $hex.Substring(0, 12)
}

function Test-PipeExists {
    param([string]$PipeName)
    try {
        $all = [System.IO.Directory]::GetFiles('\\.\pipe\')
        $exact = '\\.\pipe\' + $PipeName
        foreach ($p in $all) {
            if ($p -eq $exact) { return $true }
        }
    } catch { }
    return $false
}

function Wait-SingleInstancePipe {
    param([string]$ConfigDir, [int]$TimeoutSec)
    $name = Get-SingleInstancePipeName $ConfigDir
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt $TimeoutSec) {
        if (Test-PipeExists $name) {
            $sw.Stop()
            return [pscustomobject]@{ Name = $name; Ready = $true; ElapsedMs = [int]$sw.ElapsedMilliseconds }
        }
        Start-Sleep -Milliseconds 100
    }
    $sw.Stop()
    return [pscustomobject]@{ Name = $name; Ready = $false; ElapsedMs = [int]$sw.ElapsedMilliseconds }
}

function Test-IsolationEffective {
    param([string]$Label, [object]$Iso)
    # 1) ConfigDir：v1 迁移写入隔离 cfg（schemaVersion=2 + backup/v1/ui.ini + themeMode=dark 保留）
    $uiPath = Join-Path $Iso.Cfg "ui.ini"
    $uiText = Read-TextFileSafe $uiPath 1
    $schemaOk = ($uiText -match '(?m)^schemaVersion=2\s*$')
    $backupOk = Test-Path -LiteralPath (Join-Path $Iso.Cfg "backup\v1\ui.ini") -PathType Leaf
    $themeOk = ($uiText -match '(?m)^themeMode=dark\s*$')
    Assert-True ($schemaOk -and $backupOk -and $themeOk) ($Label + " isolation: ConfigDir used isolated cfg (migration in-place, theme preserved)") `
        ("schema2=" + $schemaOk + ";backupV1=" + $backupOk + ";themeDark=" + $themeOk + ";cfg=" + $Iso.Cfg)
    # 2) DataDir：待续传 meta 在隔离 data 目录内被改写为 interrupted
    $metaOk = $false
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt 5) {
        if (Test-Path -LiteralPath $Iso.MetaPath -PathType Leaf) {
            $m = Read-TextFileSafe $Iso.MetaPath 1
            if ($m -match '"state"\s*:\s*"interrupted"') { $metaOk = $true; break }
        }
        Start-Sleep -Milliseconds 100
    }
    $sw.Stop()
    Assert-True $metaOk ($Label + " isolation: DataDir used isolated data (queued meta -> interrupted)") `
        ("interrupted=" + $metaOk + ";meta=" + $Iso.MetaPath)
    # 3) 隔离 cfg 内无损坏隔离文件
    $corrupt = @(Get-ChildItem -LiteralPath $Iso.Cfg -Filter "*.corrupt-*" -Force -ErrorAction SilentlyContinue)
    Assert-True ($corrupt.Count -eq 0) ($Label + " isolation: no .corrupt-* in isolated cfg") ("count=" + $corrupt.Count)
}

# ---------------------------------------------------------------------------
# 主流程
# ---------------------------------------------------------------------------
$script:ExitCode = 1
try {
    $iso1 = New-IsolatedCase "primary"
    $log1Err = Join-Path $artifactDir "instance1.stderr.log"
    $log1Out = Join-Path $artifactDir "instance1.stdout.log"
    $env1 = Get-IsoEnv $iso1

    Write-Host ""
    Write-Host "===== STEP 0: first instance (isolated config) -> window + single-instance pipe ====="
    $app1 = Start-App -Arguments @("--page", "home") -StdErrPath $log1Err -StdOutPath $log1Out -Env $env1 -Tag "instance1"
    $h1 = [int64]0
    $p1 = $null
    if ($null -ne $app1) {
        $p1 = $app1.Proc
        $w1 = Wait-Window -Proc $p1 -TimeoutSec $WindowTimeoutSec
        $h1 = [int64]$w1.Handle
        Assert-True ($w1.Alive -and $w1.Handle -ne 0) "instance1 alive with window" `
            ("alive=" + $w1.Alive + ";handle=" + $w1.Handle + ";elapsedMs=" + $w1.ElapsedMs + ";exitCode=" + (Get-ExitCodeDesc $w1.ExitCode))
        if ($w1.Handle -ne 0) { Test-WindowValid $w1.Handle "instance1" }
        if ($w1.Alive) { Test-IsolationEffective "instance1" $iso1 }

        # 确定性：等单实例 server pipe 就绪后再启动第二实例（StartServer 在 loadFromModule 之后）。
        $pipe1 = Wait-SingleInstancePipe -ConfigDir $iso1.Cfg -TimeoutSec $PipeTimeoutSec
        Assert-True $pipe1.Ready "instance1 single-instance pipe ready before second launch" `
            ("pipe=" + $pipe1.Name + ";ready=" + $pipe1.Ready + ";elapsedMs=" + $pipe1.ElapsedMs + ";expectedSha1Input=" + ((([IO.Path]::GetFullPath($iso1.Cfg)).TrimEnd('\')) -replace '\\', '/'))
    } else {
        Assert-True $false "instance1 started" "process=null"
        $pipe1 = [pscustomobject]@{ Name = (Get-SingleInstancePipeName $iso1.Cfg); Ready = $false; ElapsedMs = 0 }
    }

    # -----------------------------------------------------------------------
    # (a) 同配置启动第二实例：被单实例守卫拦截，自行 exit 0 + 提示；首实例不受影响；配置未写坏
    # -----------------------------------------------------------------------
    Write-Host ""
    Write-Host "===== STEP A: second instance with SAME isolated config ====="
    $uiPath1 = Join-Path $iso1.Cfg "ui.ini"
    $uiHashBefore = Get-FileHashSafe $uiPath1
    $corruptBefore = @(Get-ChildItem -LiteralPath $iso1.Cfg -Filter "*.corrupt-*" -Force -ErrorAction SilentlyContinue).Count

    $log2Err = Join-Path $artifactDir "instance2_samecfg.stderr.log"
    $log2Out = Join-Path $artifactDir "instance2_samecfg.stdout.log"
    $p2 = $null
    $app2 = $null
    if ($pipe1.Ready) {
        $app2 = Start-App -Arguments @("--page", "home") -StdErrPath $log2Err -StdOutPath $log2Out -Env $env1 -Tag "instance2"
        if ($null -ne $app2) { $p2 = $app2.Proc }
    }
    if ($null -ne $p2) {
        $exited2 = $false
        try { $exited2 = $p2.WaitForExit($ExitTimeoutSec * 1000) } catch { $exited2 = $false }
        $code2 = $null
        if ($exited2) { try { $code2 = $p2.ExitCode } catch { } }
        Assert-True $exited2 "instance2 (same cfg) exited on its own within timeout" ("exited=" + $exited2 + ";timeoutMs=" + ($ExitTimeoutSec * 1000))
        Assert-True ($exited2 -and $code2 -eq 0) "instance2 (same cfg) exit code == 0 (single-instance guard, not killed)" ("exitCode=" + (Get-ExitCodeDesc $code2))
        $logs2 = Save-AppLogs $app2
        $err2Text = $logs2.Stderr
        Assert-True ($err2Text -match 'single-instance') "instance2 stderr mentions single-instance activation" ("matched=" + ($err2Text -match 'single-instance') + ";log=" + $log2Err)
        if (-not $exited2) {
            try { Stop-Process -Id $p2.Id -Force -ErrorAction SilentlyContinue } catch { }
            try { [void]$p2.WaitForExit(3000) } catch { }
        }
    } else {
        Assert-True $false "instance2 (same cfg) started" "process=null or pipe not ready"
    }

    if ($null -ne $p1) {
        $alive1 = Test-AliveProc $p1
        Assert-True $alive1 "instance1 still alive after instance2 activation request" ("alive=" + $alive1)
        if ($h1 -ne 0) { Test-WindowValid $h1 "instance1 after show request" }
        $pipe1Still = Test-PipeExists $pipe1.Name
        Assert-True $pipe1Still "instance1 single-instance pipe still listening after activation" ("pipe=" + $pipe1.Name + ";exists=" + $pipe1Still)
    } else {
        Assert-True $false "instance1 alive check" "instance1 process=null"
    }

    $corruptAfter = @(Get-ChildItem -LiteralPath $iso1.Cfg -Filter "*.corrupt-*" -Force -ErrorAction SilentlyContinue).Count
    $uiHashAfter = Get-FileHashSafe $uiPath1
    $uiTextAfter = Read-TextFileSafe $uiPath1
    Assert-True ($corruptBefore -eq 0 -and $corruptAfter -eq 0) "same-cfg activation left no .corrupt-* files" ("before=" + $corruptBefore + ";after=" + $corruptAfter)
    Assert-True (($null -ne $uiHashBefore) -and ($uiHashBefore -eq $uiHashAfter)) "same-cfg activation did not modify ui.ini" ("beforeHash=" + $uiHashBefore + ";afterHash=" + $uiHashAfter)
    Assert-True (($uiTextAfter -match '(?m)^themeMode=dark\s*$') -and ($uiTextAfter -match '(?m)^schemaVersion=2\s*$')) "ui.ini still parseable with original themeMode=dark/schema2" `
        ("themeModeDark=" + ($uiTextAfter -match '(?m)^themeMode=dark\s*$') + ";schema2=" + ($uiTextAfter -match '(?m)^schemaVersion=2\s*$'))

    # -----------------------------------------------------------------------
    # (b) 另一隔离配置目录再启一个实例：不同单实例 pipe，可并存
    # -----------------------------------------------------------------------
    Write-Host ""
    Write-Host "===== STEP B: third instance with a DIFFERENT isolated config ====="
    $iso2 = New-IsolatedCase "secondary"
    $env2 = Get-IsoEnv $iso2
    $log3Err = Join-Path $artifactDir "instance3_othercfg.stderr.log"
    $log3Out = Join-Path $artifactDir "instance3_othercfg.stdout.log"
    $app3 = Start-App -Arguments @("--page", "home") -StdErrPath $log3Err -StdOutPath $log3Out -Env $env2 -Tag "instance3"
    $h3 = [int64]0
    $p3 = $null
    if ($null -ne $app3) {
        $p3 = $app3.Proc
        $w3 = Wait-Window -Proc $p3 -TimeoutSec $WindowTimeoutSec
        $h3 = [int64]$w3.Handle
        Assert-True ($w3.Alive -and $w3.Handle -ne 0) "instance3 (different cfg) alive with window" `
            ("alive=" + $w3.Alive + ";handle=" + $w3.Handle + ";elapsedMs=" + $w3.ElapsedMs + ";exitCode=" + (Get-ExitCodeDesc $w3.ExitCode))
        if ($w3.Handle -ne 0) { Test-WindowValid $w3.Handle "instance3" }
        $pipe2 = Wait-SingleInstancePipe -ConfigDir $iso2.Cfg -TimeoutSec $PipeTimeoutSec
        Assert-True $pipe2.Ready "instance3 single-instance pipe ready" ("pipe=" + $pipe2.Name + ";ready=" + $pipe2.Ready + ";elapsedMs=" + $pipe2.ElapsedMs)
        Assert-True ($pipe2.Ready -and $pipe2.Name -ne $pipe1.Name) "different configs use different single-instance pipes" `
            ("pipe1=" + $pipe1.Name + ";pipe2=" + $pipe2.Name)
        if ($w3.Alive) { Test-IsolationEffective "instance3" $iso2 }
    } else {
        Assert-True $false "instance3 (different cfg) started" "process=null"
    }

    $aliveCount = 0
    if ($null -ne $p1) { if (Test-AliveProc $p1) { $aliveCount++ } }
    if ($null -ne $p3) { if (Test-AliveProc $p3) { $aliveCount++ } }
    Assert-True ($aliveCount -eq 2) "both instances (different isolated configs) coexist alive" ("alive=" + $aliveCount + "/2")
    $bothPipes = (Test-PipeExists $pipe1.Name) -and (Test-PipeExists (Get-SingleInstancePipeName $iso2.Cfg))
    Assert-True $bothPipes "both single-instance pipes coexist" ("pipe1Exists=" + (Test-PipeExists $pipe1.Name) + ";pipe2Exists=" + (Test-PipeExists (Get-SingleInstancePipeName $iso2.Cfg)))

    # 优雅关闭（WM_CLOSE）两个实例，验证退出码 0
    foreach ($pair in @(@{ Tag = "instance1"; App = $app1; Proc = $p1; Handle = $h1 }, @{ Tag = "instance3"; App = $app3; Proc = $p3; Handle = $h3 })) {
        $pp = $pair.Proc
        if ($null -eq $pp) { continue }
        if (-not (Test-AliveProc $pp)) { continue }
        if ($pair.Handle -ne 0) {
            [void][JmWin32Concurrent]::PostMessage([IntPtr]([int64]$pair.Handle), 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
        }
        $gone = $false
        try { $gone = $pp.WaitForExit(8000) } catch { $gone = $false }
        $codeAfter = $null
        if ($gone) { try { $codeAfter = $pp.ExitCode } catch { } }
        if (-not $gone) {
            try { Stop-Process -Id $pp.Id -Force -ErrorAction SilentlyContinue } catch { }
            try { [void]$pp.WaitForExit(3000) } catch { }
        }
        Assert-True ($gone -and $codeAfter -eq 0) ($pair.Tag + " WM_CLOSE graceful exit code == 0") ("gone=" + $gone + ";exitCode=" + (Get-ExitCodeDesc $codeAfter))
        if ($null -ne $pair.App) { [void](Save-AppLogs $pair.App) }
    }
} catch {
    $script:FailCount++
    Write-Host ("[FAIL] unexpected error | actual=" + $_.Exception.Message)
} finally {
    Write-Info "cleanup: force-killing tracked processes and removing isolation root"
    foreach ($app in @($script:Apps)) {
        try {
            if ($null -ne $app -and $null -ne $app.Proc) {
                $app.Proc.Refresh()
                if (-not $app.Proc.HasExited) { Stop-Process -Id $app.Proc.Id -Force -ErrorAction SilentlyContinue }
            }
        } catch { }
    }
    Start-Sleep -Milliseconds 400
    $env:PATH = $origPath
    if (Test-Path -LiteralPath $isoRoot) {
        $fullIso = [IO.Path]::GetFullPath($isoRoot)
        $fullLocalLow = [IO.Path]::GetFullPath($localLow).TrimEnd('\')
        if ($fullIso.StartsWith($fullLocalLow + '\', [StringComparison]::OrdinalIgnoreCase) -and (Split-Path -Leaf $fullIso) -like 'jmdesk-concurrent-*') {
            try { Remove-Item -LiteralPath $fullIso -Recurse -Force -ErrorAction SilentlyContinue } catch { }
        } else {
            Write-Info ("cleanup refused unexpected path: " + $fullIso)
        }
    }
}

Write-Host ""
Write-Host ("[SUMMARY] pass=" + $script:PassCount + " fail=" + $script:FailCount + " artifacts=" + $artifactDir)
if ($script:FailCount -gt 0) {
    Write-Host "[RESULT] FAIL"
    exit 1
}
Write-Host "[RESULT] PASS"
exit 0
