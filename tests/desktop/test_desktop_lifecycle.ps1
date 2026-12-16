#requires -version 5.1
<#
.SYNOPSIS
  Desktop lifecycle / stability gate for jmcomic_qml.exe (Windows, PowerShell 5.1).

.DESCRIPTION
  Exercises the Windows desktop binary cpp\shell\qmlui\build\jmcomic_qml.exe.
  所有 case 强制使用唯一隔离目录（JM_UI_CONFIG/JM_DATA_DIR/JM_CACHE_DIR 位于
  %USERPROFILE%\AppData\LocalLow\jmdesk-lifecycle-*，禁用 %TEMP%：ProbeWritable
  可能拒绝导致回退真实配置），并断言隔离确实生效；finally 清理临时目录与进程。

  Cases:
    1. Cold start (--page home); wait MainWindowHandle != 0 (30s); window visible
       + non-empty rect; isolation effective; graceful WM_CLOSE -> ExitCode == 0;
       stderr crash scan.
    2. 5 rounds force-kill then restart; each round asserts alive + window; per-round
       stderr crash scan; round0 isolation assertions.
    3. 3 rounds clean start + graceful WM_CLOSE; asserts exit code == 0 and stderr
       crash scan per round (exit code/exception code + stderr).
    4. Resource sampling: ONE long-running process sampled multiple times
       (default 6 samples x 2000ms): WorkingSet64, PrivateMemorySize64, HandleCount;
       assert > 0, WS < 2GB, Handles < 10000 (runaway guards, NOT perf targets);
       window stays valid; graceful close ExitCode == 0; stderr crash scan.
    5. Coexistence: 3 instances, each with its OWN isolated JM_UI_CONFIG /
       JM_DATA_DIR / JM_CACHE_DIR. Single-instance uniqueness is per-ConfigDir
       (pipe name = "jmcomic-" + sha1(ConfigDir).left(12)); different config dirs
       therefore coexist with distinct pipes. Each window valid; WM_CLOSE exit 0;
       per-instance stderr crash scan.
    6. Resize while running via user32 SetWindowPos to 800x600 then 1280x800:
       assert actual outer window size (GetWindowRect, tolerance) and client size
       (GetClientRect, border-subtracted bounds), growth between the two sizes.
    7. DPI: QT_SCALE_FACTOR=1.5; assert GetDpiForWindow > 0, plausible range,
       and consistency with monitor effective DPI (GetDpiForMonitor, per-monitor
       DPI aware process).

  Crash detection: exit code / exception code (non-zero or 0xC0000005 etc.),
  stderr log scan (FATAL EXCEPTION / terminate called / Access violation /
  Assertion failed / 0xC0000005 / Fatal signal / SIGSEGV ...), plus a Win32
  Application event log (WER / Application Error / Application Hang) scan for
  the exe since script start (best-effort if event log accessible).

  Cleanup (finally): force-kill every process this script started, delete the
  LocalLow isolation root, restore environment. Logs/transcript are kept under
  tests\desktop\_artifacts\<unique>\.

  Exit codes: 0 = all assertions passed; 1 = an assertion failed;
              2 = environment missing (exe or Qt/MinGW bin dirs or isolation root).

  Encoding: UTF-8 with BOM (PowerShell 5.1 parses non-ASCII comments correctly
  only with BOM).

.PARAMETER ExePath
  Path to jmcomic_qml.exe. Defaults to
  <repo>\cpp\shell\qmlui\build\jmcomic_qml.exe.

.PARAMETER WindowTimeoutSec
  Timeout for the main window to appear. Default 30.

.PARAMETER QtBin
  Qt bin dir containing Qt6Core.dll. Priority: -QtBin > env QTDIR\bin >
  auto-probe (C:\Qt\6.12.0\mingw_64\bin and other C:\Qt\*\mingw_64\bin).

.PARAMETER MingwBin
  MinGW bin dir containing libstdc++-6.dll. Priority: -MingwBin > auto-probe
  (C:\Qt\Tools\mingw*\bin).
#>
[CmdletBinding()]
param(
    [string]$ExePath = "",
    [int]$WindowTimeoutSec = 30,
    [string]$QtBin = "",
    [string]$MingwBin = "",
    [int]$SampleCount = 6,
    [int]$SampleIntervalMs = 2000
)

# ---------------------------------------------------------------------------
# State
# ---------------------------------------------------------------------------
$script:PassCount = 0
$script:FailCount = 0
$script:AnyFail = $false
$script:Apps = New-Object System.Collections.ArrayList
$script:CrashPatterns = @(
    'FATAL EXCEPTION',
    'terminate called',
    'Access violation',
    'Assertion failed',
    '0xC0000005',
    'Fatal signal',
    'Segmentation fault',
    'SIGSEGV',
    'SIGABRT',
    'Stack overflow',
    'heap corruption'
)
$script:TwoGB = [int64]2147483648
$script:DpiAware = $false

# ---------------------------------------------------------------------------
# Small helpers
# ---------------------------------------------------------------------------
function Write-Info {
    param([string]$Message)
    Write-Host ("[INFO] " + $Message)
}

function Write-Note {
    param([string]$Message)
    Write-Host ("[NOTE] " + $Message)
}

function Assert-True {
    param(
        [bool]$Condition,
        [string]$Name,
        [string]$Actual
    )
    if ([string]::IsNullOrEmpty($Actual)) { $Actual = "<empty>" }
    if ($Condition) {
        $script:PassCount++
        Write-Host ("[PASS] " + $Name + " | actual=" + $Actual)
    } else {
        $script:FailCount++
        $script:AnyFail = $true
        Write-Host ("[FAIL] " + $Name + " | actual=" + $Actual)
    }
    return
}

function Set-EnvOrClear {
    param([string]$Name, [string]$Value)
    if ($null -eq $Value) {
        Remove-Item -LiteralPath ("Env:\" + $Name) -ErrorAction SilentlyContinue
    } else {
        Set-Item -LiteralPath ("Env:\" + $Name) -Value $Value
    }
}

function Get-ProcSafe {
    param([int]$ProcId)
    try { return (Get-Process -Id $ProcId -ErrorAction Stop) }
    catch { return $null }
}

function Test-Alive {
    param([int]$ProcId)
    $p = Get-ProcSafe $ProcId
    if ($null -eq $p) { return $false }
    try { $p.Refresh(); return (-not $p.HasExited) }
    catch { return $false }
}

function Test-AliveProc {
    param($Proc)
    if ($null -eq $Proc) { return $false }
    try { $Proc.Refresh(); return (-not $Proc.HasExited) } catch { return $false }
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
        'C000013A' = 'CONTROL_C_EXIT'
        'E06D7363' = 'UNHANDLED_CPP_EXCEPTION'
    }
    if ($names.ContainsKey($hex)) { return ("" + $i + " (0x" + $hex + " " + $names[$hex] + ")") }
    return ("" + $i + " (0x" + $hex + ")")
}

function Get-WindowHandleOf {
    param($Proc)
    if ($null -eq $Proc) { return [int64]0 }
    try { $Proc.Refresh() } catch { return [int64]0 }
    try {
        if ($Proc.HasExited) { return [int64]0 }
        return [int64]$Proc.MainWindowHandle.ToInt64()
    } catch { return [int64]0 }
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
        # 用 ProcessStartInfo 直接启动：PS 5.1 的 Start-Process -PassThru + 重定向
        # 读到的 ExitCode 不可靠；stderr/stdout 异步读取避免管道写满阻塞。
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
    } catch {
        $script:FailCount++
        $script:AnyFail = $true
        Write-Host ("[FAIL] " + $Tag + " process started | actual=start threw: " + $_.Exception.Message + " [exe=" + $script:ExeFile + ";args=" + ($Arguments -join " ") + ";cwd=" + $script:ExeDir + "]")
        return $null
    }
    if ($null -eq $p) {
        $script:FailCount++
        $script:AnyFail = $true
        Write-Host ("[FAIL] " + $Tag + " process started | actual=start returned null")
        return $null
    }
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

function Stop-AppForce {
    param($Proc, [int]$WaitMs = 8000)
    if ($null -eq $Proc) { return $true }
    if (-not (Test-AliveProc $Proc)) { return $true }
    try { Stop-Process -Id $Proc.Id -Force -ErrorAction SilentlyContinue } catch { }
    try { if ($Proc.WaitForExit($WaitMs)) { return $true } } catch { }
    return (-not (Test-AliveProc $Proc))
}

function Stop-AppGraceful {
    param($Proc, [int64]$Handle = 0, [int]$WaitMs = 8000)
    if ($null -eq $Proc) {
        return [pscustomobject]@{ Gone = $true; Graceful = $false; AlreadyExited = $true; Posted = $false; ExitCode = $null; ElapsedMs = 0 }
    }
    try { $Proc.Refresh() } catch { }
    if ($Proc.HasExited) {
        $code0 = $null
        try { $code0 = $Proc.ExitCode } catch { }
        return [pscustomobject]@{ Gone = $true; Graceful = $false; AlreadyExited = $true; Posted = $false; ExitCode = $code0; ElapsedMs = 0 }
    }
    $hwnd = [IntPtr]([int64]$Handle)
    if ($hwnd -eq [IntPtr]::Zero) { $hwnd = $Proc.MainWindowHandle }
    $posted = $false
    if ($hwnd -ne [IntPtr]::Zero) {
        $posted = [JmWin32Lifecycle]::PostMessage($hwnd, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
    }
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $graceful = $false
    if ($posted) {
        try { $graceful = $Proc.WaitForExit($WaitMs) } catch { $graceful = $false }
    } else {
        try { $graceful = $Proc.WaitForExit(300) } catch { $graceful = $false }
    }
    $gone = $false
    try { $Proc.Refresh(); $gone = $Proc.HasExited } catch { $gone = $false }
    if (-not $gone) {
        try { Stop-Process -Id $Proc.Id -Force -ErrorAction SilentlyContinue } catch { }
        try { $gone = $Proc.WaitForExit(3000) } catch { $gone = (Test-AliveProc $Proc) -eq $false }
    }
    $sw.Stop()
    $code = $null
    try { if ($Proc.HasExited) { $code = $Proc.ExitCode } } catch { }
    return [pscustomobject]@{
        Gone = [bool]$gone
        Graceful = [bool]$graceful
        AlreadyExited = $false
        Posted = [bool]$posted
        ExitCode = $code
        ElapsedMs = [int]$sw.ElapsedMilliseconds
    }
}

function Test-CrashText {
    param([string]$Text)
    if ($null -eq $Text) {
        return [pscustomobject]@{ Count = 1; Detail = "LOG_MISSING" }
    }
    $details = New-Object System.Collections.ArrayList
    foreach ($pat in $script:CrashPatterns) {
        $ms = [regex]::Matches($Text, [regex]::Escape($pat), [System.Text.RegularExpressions.RegexOptions]::IgnoreCase)
        if ($ms.Count -gt 0) { [void]$details.Add($pat + " x" + $ms.Count) }
    }
    $count = $details.Count
    $detail = "none"
    if ($count -gt 0) { $detail = ($details -join "; ") }
    return [pscustomobject]@{ Count = $count; Detail = $detail }
}

function Get-WerEventScan {
    param([datetime]$Since)
    if (-not (Get-Command Get-WinEvent -ErrorAction SilentlyContinue)) {
        return [pscustomobject]@{ Available = $false; Count = 0; Detail = "Get-WinEvent unavailable" }
    }
    try {
        $events = @(Get-WinEvent -FilterHashtable @{ LogName = "Application"; StartTime = $Since; Level = 2 } -ErrorAction Stop)
    } catch {
        if ($_.FullyQualifiedErrorId -like "NoMatchingEventsFound*") {
            return [pscustomobject]@{ Available = $true; Count = 0; Detail = "none" }
        }
        return [pscustomobject]@{ Available = $false; Count = 0; Detail = ("event log query failed: " + $_.Exception.Message) }
    }
    $hits = New-Object System.Collections.ArrayList
    foreach ($ev in $events) {
        $prov = [string]$ev.ProviderName
        $msg = [string]$ev.Message
        if ($prov -match 'Application Error|Windows Error Reporting|Application Hang' -and $msg -match [regex]::Escape($script:ExeLeaf)) {
            [void]$hits.Add($prov + "@" + $ev.TimeCreated.ToString("HH:mm:ss"))
        }
    }
    $detail = "none"
    if ($hits.Count -gt 0) { $detail = ($hits -join "; ") }
    return [pscustomobject]@{ Available = $true; Count = $hits.Count; Detail = $detail }
}

function Sample-Proc {
    param([int]$ProcId)
    $p = Get-ProcSafe $ProcId
    if ($null -eq $p) { return $null }
    try { $p.Refresh() } catch { return $null }
    return [pscustomobject]@{
        WS      = [int64]$p.WorkingSet64
        Private = [int64]$p.PrivateMemorySize64
        Handles = [int]$p.HandleCount
    }
}

function Get-WindowMetrics {
    param([int64]$Handle)
    $hwnd = [IntPtr]([int64]$Handle)
    $isWin = $false; $visible = $false
    $ow = 0; $oh = 0; $cw = 0; $ch = 0
    if ($hwnd -ne [IntPtr]::Zero) {
        $isWin = [JmWin32Lifecycle]::IsWindow($hwnd)
        if ($isWin) {
            $visible = [JmWin32Lifecycle]::IsWindowVisible($hwnd)
            $wr = New-Object 'JmWin32Lifecycle+RECT'
            if ([JmWin32Lifecycle]::GetWindowRect($hwnd, [ref]$wr)) {
                $ow = $wr.Right - $wr.Left
                $oh = $wr.Bottom - $wr.Top
            }
            $cr = New-Object 'JmWin32Lifecycle+RECT'
            if ([JmWin32Lifecycle]::GetClientRect($hwnd, [ref]$cr)) {
                $cw = $cr.Right - $cr.Left
                $ch = $cr.Bottom - $cr.Top
            }
        }
    }
    return [pscustomobject]@{ IsWindow = $isWin; Visible = $visible; OuterW = $ow; OuterH = $oh; ClientW = $cw; ClientH = $ch }
}

# ---------------------------------------------------------------------------
# 隔离环境（C-02）：唯一 LocalLow 目录 + 预置 v1 配置 + 待续传 meta 探针
# ---------------------------------------------------------------------------
function New-IsolatedCase {
    param([string]$CaseName)
    $root = Join-Path $script:IsoRoot $CaseName
    $cfg = Join-Path $root "cfg"
    $data = Join-Path $root "data"
    $cache = Join-Path $root "cache"
    New-Item -ItemType Directory -Force -Path $cfg, $data, $cache | Out-Null
    # v1 ui.ini（无 schemaVersion）：DataMigrator 在隔离 cfg 内迁移并备份
    $ini = "[ui]`r`nthemeMode=dark`r`n`r`n[proxy]`r`nmode=1`r`nproxyHost=127.0.0.1`r`nproxyPort=1`r`nhttp3On=false`r`ndohOn=false`r`nenableEch=false`r`n"
    [IO.File]::WriteAllText((Join-Path $cfg "ui.ini"), $ini, (New-Object System.Text.ASCIIEncoding))
    # 数据目录探针：未完成下载任务 meta 启动时会被改写为 interrupted
    $metaDir = Join-Path $data "download\iso-probe\iso-probe"
    New-Item -ItemType Directory -Force -Path $metaDir | Out-Null
    $metaPath = Join-Path $metaDir ".jm-download.json"
    [IO.File]::WriteAllText($metaPath, '{"albumId":"iso-probe","chapterId":"iso-probe","albumTitle":"iso","chapterName":"probe","total":1,"done":0,"state":"queued"}')
    return [pscustomobject]@{ Name = $CaseName; Root = $root; Cfg = $cfg; Data = $data; Cache = $cache; MetaPath = $metaPath }
}

function Get-IsolatedEnv {
    param([object]$Iso, [hashtable]$Extra)
    $e = @{
        'JM_UI_CONFIG' = $Iso.Cfg
        'JM_DATA_DIR' = $Iso.Data
        'JM_CACHE_DIR' = $Iso.Cache
        'QT_FORCE_STDERR_LOGGING' = '1'
        'QT_SCALE_FACTOR' = $null
    }
    if ($null -ne $Extra) {
        foreach ($k in @($Extra.Keys)) { $e[$k] = $Extra[$k] }
    }
    return $e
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

function Test-IsolationEffective {
    param([string]$Label, [object]$Iso)
    # 1) ConfigDir：v1 迁移写入隔离 cfg（schemaVersion=2 + backup\v1\ui.ini + 原 themeMode=dark 保留）
    $uiPath = Join-Path $Iso.Cfg "ui.ini"
    $uiText = ""
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt 5) {
        $uiText = Read-TextFileSafe $uiPath 1
        if ($uiText -match '(?m)^schemaVersion=2\s*$' -and (Test-Path -LiteralPath (Join-Path $Iso.Cfg "backup\v1\ui.ini") -PathType Leaf)) { break }
        Start-Sleep -Milliseconds 100
    }
    $sw.Stop()
    $schemaOk = ($uiText -match '(?m)^schemaVersion=2\s*$')
    $backupOk = Test-Path -LiteralPath (Join-Path $Iso.Cfg "backup\v1\ui.ini") -PathType Leaf
    $themeOk = ($uiText -match '(?m)^themeMode=dark\s*$')
    Assert-True ($schemaOk -and $backupOk) ($Label + " isolation: ConfigDir is isolated (v1 migration written inside isolated cfg)") `
        ("schema2=" + $schemaOk + ";backupV1=" + $backupOk + ";cfg=" + $Iso.Cfg)
    Assert-True $themeOk ($Label + " isolation: original ui.ini themeMode=dark preserved") ("themeModeDark=" + $themeOk)
    # 2) DataDir：待续传 meta 在隔离 data 目录内被改写为 interrupted
    $metaOk = $false
    $sw2 = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw2.Elapsed.TotalSeconds -lt 5) {
        if (Test-Path -LiteralPath $Iso.MetaPath -PathType Leaf) {
            $m = Read-TextFileSafe $Iso.MetaPath 1
            if ($m -match '"state"\s*:\s*"interrupted"') { $metaOk = $true; break }
        }
        Start-Sleep -Milliseconds 100
    }
    $sw2.Stop()
    Assert-True $metaOk ($Label + " isolation: DataDir is isolated (queued download meta rewritten to interrupted)") `
        ("interrupted=" + $metaOk + ";meta=" + $Iso.MetaPath)
    # 3) 隔离 cfg 内无损坏隔离文件
    $corrupt = @(Get-ChildItem -LiteralPath $Iso.Cfg -Filter "*.corrupt-*" -Force -ErrorAction SilentlyContinue)
    Assert-True ($corrupt.Count -eq 0) ($Label + " isolation: no .corrupt-* in isolated cfg") ("count=" + $corrupt.Count)
}

# ---------------------------------------------------------------------------
# Resolve paths / environment gate（缺 exe/Qt/MinGW/隔离根 -> exit 2）
# ---------------------------------------------------------------------------
$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if ([string]::IsNullOrWhiteSpace($ExePath)) {
    $ExePath = Join-Path $repoRoot "cpp\shell\qmlui\build\jmcomic_qml.exe"
}
$script:ExeFile = [IO.Path]::GetFullPath($ExePath)
$script:ExeDir = Split-Path -Parent $script:ExeFile
$script:ExeLeaf = Split-Path -Leaf $script:ExeFile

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
    if (Test-Path -LiteralPath (Join-Path $QtBin "Qt6Core.dll") -PathType Leaf) { $resolvedQt = [IO.Path]::GetFullPath($QtBin) }
} else {
    foreach ($c in $qtCandidates) {
        if (-not [string]::IsNullOrWhiteSpace($c) -and (Test-Path -LiteralPath (Join-Path $c "Qt6Core.dll") -PathType Leaf)) {
            $resolvedQt = [IO.Path]::GetFullPath($c); break
        }
    }
}

$mingwCandidates = New-Object System.Collections.ArrayList
if (-not [string]::IsNullOrWhiteSpace($env:QTDIR)) {
    $qtRootDir = Split-Path -Parent (Split-Path -Parent $env:QTDIR)
    if (-not [string]::IsNullOrWhiteSpace($qtRootDir)) { [void]$mingwCandidates.Add((Join-Path $qtRootDir "Tools\mingw1310_64\bin")) }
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
    if (Test-Path -LiteralPath (Join-Path $MingwBin "libstdc++-6.dll") -PathType Leaf) { $resolvedMingw = [IO.Path]::GetFullPath($MingwBin) }
} else {
    foreach ($c in $mingwCandidates) {
        if (-not [string]::IsNullOrWhiteSpace($c) -and (Test-Path -LiteralPath (Join-Path $c "libstdc++-6.dll") -PathType Leaf)) {
            $resolvedMingw = [IO.Path]::GetFullPath($c); break
        }
    }
}

$envFail = $false
if (-not (Test-Path -LiteralPath $script:ExeFile -PathType Leaf)) {
    Write-Host ("[ENV FAIL] exe missing: " + $script:ExeFile)
    $envFail = $true
}
if ($null -eq $resolvedQt) {
    if (-not [string]::IsNullOrWhiteSpace($QtBin)) { Write-Host ("[ENV FAIL] -QtBin invalid (Qt6Core.dll not found): " + $QtBin) }
    else { Write-Host ("[ENV FAIL] Qt bin not found (need Qt6Core.dll; set QTDIR or -QtBin; tried: " + ($qtCandidates -join "; ") + ")") }
    $envFail = $true
}
if ($null -eq $resolvedMingw) {
    if (-not [string]::IsNullOrWhiteSpace($MingwBin)) { Write-Host ("[ENV FAIL] -MingwBin invalid (libstdc++-6.dll not found): " + $MingwBin) }
    else { Write-Host ("[ENV FAIL] MinGW bin not found (need libstdc++-6.dll; set -MingwBin; tried: " + ($mingwCandidates -join "; ") + ")") }
    $envFail = $true
}

$userProfile = [Environment]::GetFolderPath('UserProfile')
if ([string]::IsNullOrWhiteSpace($userProfile)) { $userProfile = $env:USERPROFILE }
if ([string]::IsNullOrWhiteSpace($userProfile)) {
    Write-Host "[ENV FAIL] cannot resolve user profile for LocalLow isolation root"
    $envFail = $true
}
if ($envFail) { exit 2 }

$localLow = Join-Path $userProfile "AppData\LocalLow"
if (-not (Test-Path -LiteralPath $localLow)) {
    try { [void](New-Item -ItemType Directory -Force -Path $localLow -ErrorAction Stop) }
    catch { Write-Host ("[ENV FAIL] cannot create LocalLow root: " + $localLow + " (" + $_.Exception.Message + ")"); exit 2 }
}

$snapCfg = $env:JM_UI_CONFIG
$snapData = $env:JM_DATA_DIR
$snapCache = $env:JM_CACHE_DIR
$snapScale = $env:QT_SCALE_FACTOR
$snapStderrLog = $env:QT_FORCE_STDERR_LOGGING
$script:OrigPath = $env:PATH
$env:PATH = $resolvedQt + ";" + $resolvedMingw + ";" + $env:PATH

# ---------------------------------------------------------------------------
# Win32 helpers（每显示器 DPI 感知便于真实尺寸/DPI 断言）
# ---------------------------------------------------------------------------
$win32Src = @"
using System;
using System.Runtime.InteropServices;
public static class JmWin32Lifecycle
{
    [StructLayout(LayoutKind.Sequential)]
    public struct RECT { public int Left; public int Top; public int Right; public int Bottom; }

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool PostMessage(IntPtr hWnd, uint Msg, IntPtr wParam, IntPtr lParam);

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool SetWindowPos(IntPtr hWnd, IntPtr hWndInsertAfter,
                                           int X, int Y, int cx, int cy, uint uFlags);

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool GetClientRect(IntPtr hWnd, out RECT lpRect);

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool GetWindowRect(IntPtr hWnd, out RECT lpRect);

    [DllImport("user32.dll")]
    public static extern bool IsWindow(IntPtr hWnd);

    [DllImport("user32.dll")]
    public static extern bool IsWindowVisible(IntPtr hWnd);

    [DllImport("user32.dll")]
    public static extern uint GetDpiForWindow(IntPtr hWnd);

    [DllImport("user32.dll")]
    public static extern IntPtr MonitorFromWindow(IntPtr hWnd, uint dwFlags);

    [DllImport("shcore.dll")]
    public static extern int GetDpiForMonitor(IntPtr hmonitor, int dpiType, out uint dpiX, out uint dpiY);

    [DllImport("user32.dll")]
    public static extern bool SetProcessDpiAwarenessContext(IntPtr value);
}
"@
if (-not ("JmWin32Lifecycle" -as [type])) {
    try { Add-Type -TypeDefinition $win32Src -ErrorAction Stop }
    catch {
        Write-Host ("[ENV FAIL] Add-Type failed: " + $_.Exception.Message)
        exit 2
    }
}
try { $script:DpiAware = [JmWin32Lifecycle]::SetProcessDpiAwarenessContext([IntPtr](-4)) } catch { $script:DpiAware = $false }
if ($script:DpiAware) { Write-Info "process DPI awareness: PER_MONITOR_AWARE_V2" }
else { Write-Note "SetProcessDpiAwarenessContext failed; DPI cross-check falls back to range assertions only" }

# ---------------------------------------------------------------------------
# Artifacts and isolation root (LocalLow, NOT %TEMP%)
# ---------------------------------------------------------------------------
$artifactRoot = Join-Path $PSScriptRoot "_artifacts"
$unique = (Get-Date -Format "yyyyMMdd_HHmmss_fff") + "_" + $PID
$artifactDir = Join-Path $artifactRoot $unique
$script:IsoRoot = Join-Path $localLow ("jmdesk-lifecycle-" + $unique)
New-Item -ItemType Directory -Force -Path $artifactDir | Out-Null
try {
    New-Item -ItemType Directory -Force -Path $script:IsoRoot -ErrorAction Stop | Out-Null
} catch {
    Write-Host ("[ENV FAIL] cannot create isolation root: " + $script:IsoRoot + " (" + $_.Exception.Message + ")")
    exit 2
}

Write-Info ("repoRoot   = " + $repoRoot)
Write-Info ("exe        = " + $script:ExeFile)
Write-Info ("qtBin      = " + $resolvedQt)
Write-Info ("mingwBin   = " + $resolvedMingw)
Write-Info ("artifacts  = " + $artifactDir)
Write-Info ("iso root   = " + $script:IsoRoot)
Write-Info ("timeout    = " + $WindowTimeoutSec + "s")

$script:RunStart = Get-Date
$script:TranscriptOn = $false
$script:ExitCode = 1

try {
    try {
        Start-Transcript -Path (Join-Path $artifactDir "transcript.txt") -Force -ErrorAction Stop | Out-Null
        $script:TranscriptOn = $true
    } catch {
        Write-Info ("transcript disabled: " + $_.Exception.Message)
    }

    try {
        # ===================================================================
        # CASE 1: cold start + graceful WM_CLOSE exit 0 + isolation
        # ===================================================================
        Write-Host ""
        Write-Host "===== CASE 1: cold start (--page home) ====="
        $iso1 = New-IsolatedCase "case1"
        $c1Err = Join-Path $artifactDir "c1_cold.stderr.log"
        $c1Out = Join-Path $artifactDir "c1_cold.stdout.log"
        $app1 = Start-App -Arguments @("--page", "home") -StdErrPath $c1Err -StdOutPath $c1Out -Env (Get-IsolatedEnv $iso1) -Tag "case1"
        if ($null -eq $app1) {
            Assert-True $false "case1: process started" "process=null"
        } else {
            $p1 = $app1.Proc
            $w1 = Wait-Window -Proc $p1 -TimeoutSec $WindowTimeoutSec
            Assert-True $w1.Alive "case1: process alive when window poll finished" ("alive=" + $w1.Alive + ";elapsedMs=" + $w1.ElapsedMs + ";exitedEarly=" + $w1.ExitedEarly + ";exitCode=" + (Get-ExitCodeDesc $w1.ExitCode))
            Assert-True ($w1.Handle -ne 0 -and $w1.ElapsedMs -lt ($WindowTimeoutSec * 1000)) "case1: main window appeared within timeout" ("handle=" + $w1.Handle + ";elapsedMs=" + $w1.ElapsedMs + ";limitMs=" + ($WindowTimeoutSec * 1000))
            if ($w1.Handle -ne 0) {
                $m1 = Get-WindowMetrics $w1.Handle
                Assert-True ($m1.Visible -and $m1.OuterW -gt 0 -and $m1.OuterH -gt 0) "case1: main window visible with non-empty rect" ("visible=" + $m1.Visible + ";w=" + $m1.OuterW + ";h=" + $m1.OuterH)
            }
            if ($w1.Alive) { Test-IsolationEffective "case1" $iso1 }
            $stop1 = Stop-AppGraceful -Proc $p1 -Handle $w1.Handle
            Assert-True ($stop1.Gone -and $stop1.Graceful) "case1: WM_CLOSE closed app gracefully" ("gone=" + $stop1.Gone + ";graceful=" + $stop1.Graceful + ";alreadyExited=" + $stop1.AlreadyExited + ";posted=" + $stop1.Posted + ";elapsedMs=" + $stop1.ElapsedMs)
            Assert-True ($stop1.Gone -and $stop1.ExitCode -eq 0) "case1: graceful exit code == 0" ("exitCode=" + (Get-ExitCodeDesc $stop1.ExitCode))
            $logs1 = Save-AppLogs $app1
            $scan1 = Test-CrashText $logs1.Stderr
            Assert-True ($scan1.Count -eq 0) "case1: stderr has no crash markers" ("hits=" + $scan1.Detail)
        }

        # ===================================================================
        # CASE 2: 5 rounds start -> wait -> force-kill -> restart
        # ===================================================================
        Write-Host ""
        Write-Host "===== CASE 2: 5 rounds force-kill then restart ====="
        $iso2 = New-IsolatedCase "case2"
        $c2Err0 = Join-Path $artifactDir "c2_round0.stderr.log"
        $c2Out0 = Join-Path $artifactDir "c2_round0.stdout.log"
        $appCur = Start-App -Arguments @("--page", "home") -StdErrPath $c2Err0 -StdOutPath $c2Out0 -Env (Get-IsolatedEnv $iso2) -Tag "case2-round0"
        if ($null -ne $appCur) {
            $w = Wait-Window -Proc $appCur.Proc -TimeoutSec $WindowTimeoutSec
            Assert-True ($w.Alive -and $w.Handle -ne 0) "case2: round0 initial launch alive with window" ("alive=" + $w.Alive + ";handle=" + $w.Handle + ";elapsedMs=" + $w.ElapsedMs + ";exitCode=" + (Get-ExitCodeDesc $w.ExitCode))
            if ($w.Alive) { Test-IsolationEffective "case2" $iso2 }
            $curRound = 0

            for ($r = 1; $r -le 5; $r++) {
                # 强制杀死当前轮实例（本 case 专门验证强杀后重启；stderr 文本在退出后才可读）
                $killed = Stop-AppForce -Proc $appCur.Proc
                Assert-True $killed ("case2: round" + $r + " force-kill terminated instance") ("exited=" + $killed)
                $logsPrev = Save-AppLogs $appCur
                $scanPrev = Test-CrashText $logsPrev.Stderr
                Assert-True ($scanPrev.Count -eq 0) ("case2: round" + $curRound + " stderr has no crash markers") ("hits=" + $scanPrev.Detail)
                Start-Sleep -Milliseconds 300
                $e = Join-Path $artifactDir ("c2_round" + $r + ".stderr.log")
                $o = Join-Path $artifactDir ("c2_round" + $r + ".stdout.log")
                $appNew = Start-App -Arguments @("--page", "home") -StdErrPath $e -StdOutPath $o -Env (Get-IsolatedEnv $iso2) -Tag ("case2-round" + $r)
                if ($null -eq $appNew) {
                    Assert-True $false ("case2: round" + $r + " restart started") "process=null"
                    break
                }
                $w = Wait-Window -Proc $appNew.Proc -TimeoutSec $WindowTimeoutSec
                Assert-True $w.Alive ("case2: round" + $r + " restarted process alive") ("alive=" + $w.Alive + ";elapsedMs=" + $w.ElapsedMs + ";exitCode=" + (Get-ExitCodeDesc $w.ExitCode))
                Assert-True ($w.Handle -ne 0) ("case2: round" + $r + " restarted MainWindowHandle != 0") ("handle=" + $w.Handle + ";elapsedMs=" + $w.ElapsedMs)
                $appCur = $appNew
                $curRound = $r
            }
            $finalKill = Stop-AppForce -Proc $appCur.Proc
            Assert-True $finalKill "case2: final cleanup kill terminated instance" ("exited=" + $finalKill)
            $logsLast = Save-AppLogs $appCur
            $scanLast = Test-CrashText $logsLast.Stderr
            Assert-True ($scanLast.Count -eq 0) ("case2: round" + $curRound + " stderr has no crash markers") ("hits=" + $scanLast.Detail)
        } else {
            Assert-True $false "case2: initial launch started" "process=null"
        }

        # ===================================================================
        # CASE 3: crash scan over 3 clean rounds (graceful WM_CLOSE + exit code)
        # ===================================================================
        Write-Host ""
        Write-Host "===== CASE 3: crash scan (3 rounds, graceful close) ====="
        $iso3 = New-IsolatedCase "case3"
        for ($r = 1; $r -le 3; $r++) {
            $e = Join-Path $artifactDir ("c3_round" + $r + ".stderr.log")
            $o = Join-Path $artifactDir ("c3_round" + $r + ".stdout.log")
            $app3 = Start-App -Arguments @("--page", "home") -StdErrPath $e -StdOutPath $o -Env (Get-IsolatedEnv $iso3) -Tag ("case3-round" + $r)
            if ($null -eq $app3) {
                Assert-True $false ("case3: round" + $r + " started") "process=null"
                continue
            }
            $w = Wait-Window -Proc $app3.Proc -TimeoutSec $WindowTimeoutSec
            Assert-True $w.Alive ("case3: round" + $r + " process alive") ("alive=" + $w.Alive + ";elapsedMs=" + $w.ElapsedMs + ";exitCode=" + (Get-ExitCodeDesc $w.ExitCode))
            Assert-True ($w.Handle -ne 0) ("case3: round" + $r + " MainWindowHandle != 0") ("handle=" + $w.Handle)
            if ($r -eq 1 -and $w.Alive) { Test-IsolationEffective "case3" $iso3 }
            $stop3 = Stop-AppGraceful -Proc $app3.Proc -Handle $w.Handle
            Assert-True ($stop3.Gone -and $stop3.Graceful) ("case3: round" + $r + " WM_CLOSE closed gracefully") ("gone=" + $stop3.Gone + ";graceful=" + $stop3.Graceful + ";elapsedMs=" + $stop3.ElapsedMs)
            Assert-True ($stop3.Gone -and $stop3.ExitCode -eq 0) ("case3: round" + $r + " graceful exit code == 0") ("exitCode=" + (Get-ExitCodeDesc $stop3.ExitCode))
            $logs3 = Save-AppLogs $app3
            $scan3 = Test-CrashText $logs3.Stderr
            Assert-True ($scan3.Count -eq 0) ("case3: round" + $r + " stderr has no crash markers") ("hits=" + $scan3.Detail)
        }

        # ===================================================================
        # CASE 4: resource sampling on ONE long-running process
        # ===================================================================
        Write-Host ""
        Write-Host "===== CASE 4: resource sampling (single process, long run) ====="
        Write-Note "WS<2GB and Handles<10000 here are RUNAWAY GUARDS, not performance targets."
        $iso4 = New-IsolatedCase "case4"
        $c4Err = Join-Path $artifactDir "c4_long.stderr.log"
        $c4Out = Join-Path $artifactDir "c4_long.stdout.log"
        $wsList = New-Object System.Collections.ArrayList
        $privList = New-Object System.Collections.ArrayList
        $hList = New-Object System.Collections.ArrayList
        $app4 = Start-App -Arguments @("--page", "home") -StdErrPath $c4Err -StdOutPath $c4Out -Env (Get-IsolatedEnv $iso4) -Tag "case4"
        if ($null -eq $app4) {
            Assert-True $false "case4: process started" "process=null"
        } else {
            $w4 = Wait-Window -Proc $app4.Proc -TimeoutSec $WindowTimeoutSec
            Assert-True ($w4.Alive -and $w4.Handle -ne 0) "case4: alive with window at start" ("alive=" + $w4.Alive + ";handle=" + $w4.Handle + ";elapsedMs=" + $w4.ElapsedMs + ";exitCode=" + (Get-ExitCodeDesc $w4.ExitCode))
            if ($w4.Alive) { Test-IsolationEffective "case4" $iso4 }
            $samplesTaken = 0
            for ($r = 1; $r -le $SampleCount; $r++) {
                Start-Sleep -Milliseconds $SampleIntervalMs
                $aliveR = Test-AliveProc $app4.Proc
                if (-not $aliveR) {
                    $earlyCode = $null
                    try { if ($app4.Proc.HasExited) { $earlyCode = $app4.Proc.ExitCode } } catch { }
                    Assert-True $false ("case4: sample" + $r + " process still alive") ("alive=False;exitCode=" + (Get-ExitCodeDesc $earlyCode))
                    break
                }
                $s = Sample-Proc $app4.Proc.Id
                if ($null -eq $s) {
                    Assert-True $false ("case4: sample" + $r + " obtained") "sample=null"
                    break
                }
                $samplesTaken++
                [void]$wsList.Add([int64]$s.WS)
                [void]$privList.Add([int64]$s.Private)
                [void]$hList.Add([int]$s.Handles)
                Assert-True ($s.WS -gt 0) ("case4: sample" + $r + " WorkingSet64 > 0") ("wsBytes=" + $s.WS)
                Assert-True ($s.Private -gt 0) ("case4: sample" + $r + " PrivateMemorySize64 > 0") ("privateBytes=" + $s.Private)
                Assert-True ($s.Handles -gt 0) ("case4: sample" + $r + " HandleCount > 0") ("handles=" + $s.Handles)
                Assert-True ($s.WS -lt $script:TwoGB) ("case4: sample" + $r + " WorkingSet64 < 2GB guard") ("wsBytes=" + $s.WS + ";limitBytes=" + $script:TwoGB)
                Assert-True ($s.Handles -lt 10000) ("case4: sample" + $r + " HandleCount < 10000 guard") ("handles=" + $s.Handles + ";limit=10000")
                $mr = Get-WindowMetrics $w4.Handle
                Assert-True ($mr.IsWindow -and $mr.Visible) ("case4: sample" + $r + " window still valid and visible") ("isWindow=" + $mr.IsWindow + ";visible=" + $mr.Visible)
            }
            if ($samplesTaken -gt 0) {
                $wsMin = ($wsList | Measure-Object -Minimum).Minimum
                $wsMax = ($wsList | Measure-Object -Maximum).Maximum
                $pvMin = ($privList | Measure-Object -Minimum).Minimum
                $pvMax = ($privList | Measure-Object -Maximum).Maximum
                $hMin = ($hList | Measure-Object -Minimum).Minimum
                $hMax = ($hList | Measure-Object -Maximum).Maximum
                Write-Info ("case4 WorkingSet64 bytes: min=" + $wsMin + " max=" + $wsMax + " samples=" + $samplesTaken)
                Write-Info ("case4 PrivateMemorySize64 bytes: min=" + $pvMin + " max=" + $pvMax)
                Write-Info ("case4 HandleCount: min=" + $hMin + " max=" + $hMax)
            }
            $stop4 = Stop-AppGraceful -Proc $app4.Proc -Handle $w4.Handle
            Assert-True ($stop4.Gone -and $stop4.Graceful) "case4: WM_CLOSE closed long-running app gracefully" ("gone=" + $stop4.Gone + ";graceful=" + $stop4.Graceful + ";elapsedMs=" + $stop4.ElapsedMs)
            Assert-True ($stop4.Gone -and $stop4.ExitCode -eq 0) "case4: graceful exit code == 0 after long run" ("exitCode=" + (Get-ExitCodeDesc $stop4.ExitCode))
            $logs4 = Save-AppLogs $app4
            $scan4 = Test-CrashText $logs4.Stderr
            Assert-True ($scan4.Count -eq 0) "case4: stderr has no crash markers after long run" ("hits=" + $scan4.Detail)
        }

        # ===================================================================
        # CASE 5: concurrent launch (3 instances, each OWN isolated config)
        # ===================================================================
        Write-Host ""
        Write-Host "===== CASE 5: concurrent launch (3 instances, distinct isolated configs) ====="
        Write-Note "单实例按 ConfigDir 区分（pipe=jmcomic-<sha1(ConfigDir)[:12]>）；本 case 每个实例使用独立隔离配置目录，因此应当并存。同配置拦截/单实例行为见 test_desktop_concurrent_instances.ps1。"
        $conc = New-Object System.Collections.ArrayList
        for ($i = 1; $i -le 3; $i++) {
            $iso = New-IsolatedCase ("case5-inst" + $i)
            $e = Join-Path $artifactDir ("c5_inst" + $i + ".stderr.log")
            $o = Join-Path $artifactDir ("c5_inst" + $i + ".stdout.log")
            $app = Start-App -Arguments @("--page", "home") -StdErrPath $e -StdOutPath $o -Env (Get-IsolatedEnv $iso) -Tag ("case5-inst" + $i)
            if ($null -eq $app) {
                Assert-True $false ("case5: instance" + $i + " spawned") "process=null"
                continue
            }
            [void]$conc.Add([pscustomobject]@{ Index = $i; App = $app; Proc = $app.Proc; Err = $e; Iso = $iso; Handle = [int64]0 })
        }
        foreach ($c in $conc) {
            $w = Wait-Window -Proc $c.Proc -TimeoutSec $WindowTimeoutSec
            $c.Handle = [int64]$w.Handle
            Assert-True ($w.Alive -and $w.Handle -ne 0) ("case5: instance" + $c.Index + " alive with window") ("alive=" + $w.Alive + ";handle=" + $w.Handle + ";elapsedMs=" + $w.ElapsedMs + ";exitCode=" + (Get-ExitCodeDesc $w.ExitCode))
            if ($w.Handle -ne 0) {
                $mc = Get-WindowMetrics $w.Handle
                Assert-True ($mc.IsWindow -and $mc.Visible) ("case5: instance" + $c.Index + " window valid and visible") ("isWindow=" + $mc.IsWindow + ";visible=" + $mc.Visible)
            }
        }
        foreach ($c in $conc) {
            if (Test-AliveProc $c.Proc) { Test-IsolationEffective ("case5-inst" + $c.Index) $c.Iso }
        }
        $aliveCount = 0
        foreach ($c in $conc) { if (Test-AliveProc $c.Proc) { $aliveCount++ } }
        Assert-True ($aliveCount -eq $conc.Count -and $conc.Count -eq 3) "case5: all 3 processes alive concurrently (distinct config dirs)" ("alive=" + $aliveCount + "/3;spawned=" + $conc.Count)
        $closedCount = 0
        foreach ($c in $conc) {
            $st = Stop-AppGraceful -Proc $c.Proc -Handle $c.Handle
            Assert-True ($st.Gone -and $st.Graceful -and $st.ExitCode -eq 0) ("case5: instance" + $c.Index + " WM_CLOSE graceful exit code == 0") ("gone=" + $st.Gone + ";graceful=" + $st.Graceful + ";exitCode=" + (Get-ExitCodeDesc $st.ExitCode))
            if ($st.Gone) { $closedCount++ }
            $logsC = Save-AppLogs $c.App
            $scanC = Test-CrashText $logsC.Stderr
            Assert-True ($scanC.Count -eq 0) ("case5: instance" + $c.Index + " stderr has no crash markers") ("hits=" + $scanC.Detail)
        }
        Assert-True ($closedCount -eq $conc.Count) "case5: all concurrent instances closed gracefully" ("closed=" + $closedCount + "/" + $conc.Count)

        # ===================================================================
        # CASE 6: resize while running (real outer + client size assertions)
        # ===================================================================
        Write-Host ""
        Write-Host "===== CASE 6: resize while running ====="
        $iso6 = New-IsolatedCase "case6"
        $c6Err = Join-Path $artifactDir "c6_resize.stderr.log"
        $c6Out = Join-Path $artifactDir "c6_resize.stdout.log"
        $app6 = Start-App -Arguments @("--page", "home") -StdErrPath $c6Err -StdOutPath $c6Out -Env (Get-IsolatedEnv $iso6) -Tag "case6"
        if ($null -eq $app6) {
            Assert-True $false "case6: process started" "process=null"
        } else {
            $w6 = Wait-Window -Proc $app6.Proc -TimeoutSec $WindowTimeoutSec
            Assert-True ($w6.Alive -and $w6.Handle -ne 0) "case6: alive with window before resize" ("alive=" + $w6.Alive + ";handle=" + $w6.Handle + ";exitCode=" + (Get-ExitCodeDesc $w6.ExitCode))
            if ($w6.Alive) { Test-IsolationEffective "case6" $iso6 }
            $hwnd = [IntPtr]([int64]$w6.Handle)
            $flags = [uint32](0x0002 -bor 0x0004 -bor 0x0010)  # SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE

            $resizeResults = @{}
            foreach ($target in @(@{ W = 800; H = 600 }, @{ W = 1280; H = 800 })) {
                $tw = [int]$target.W; $th = [int]$target.H
                $okSet = $false
                if ($hwnd -ne [IntPtr]::Zero) {
                    $okSet = [JmWin32Lifecycle]::SetWindowPos($hwnd, [IntPtr]::Zero, 0, 0, $tw, $th, $flags)
                }
                $swR = [System.Diagnostics.Stopwatch]::StartNew()
                $mR = Get-WindowMetrics $w6.Handle
                while ($swR.Elapsed.TotalSeconds -lt 3) {
                    $mR = Get-WindowMetrics $w6.Handle
                    if ([Math]::Abs($mR.OuterW - $tw) -le 8 -and [Math]::Abs($mR.OuterH - $th) -le 8) { break }
                    Start-Sleep -Milliseconds 100
                }
                $swR.Stop()
                $mR = Get-WindowMetrics $w6.Handle
                $resizeResults[[string]$tw] = $mR
                Assert-True $okSet ("case6: SetWindowPos " + $tw + "x" + $th + " returned true") ("ok=" + $okSet)
                Assert-True ([Math]::Abs($mR.OuterW - $tw) -le 8 -and [Math]::Abs($mR.OuterH - $th) -le 8) ("case6: outer window size matches " + $tw + "x" + $th + " (+/-8px)") `
                    ("outer=" + $mR.OuterW + "x" + $mR.OuterH + ";target=" + $tw + "x" + $th + ";waitMs=" + $swR.ElapsedMilliseconds)
                Assert-True ($mR.ClientW -gt 0 -and $mR.ClientH -gt 0 -and $mR.ClientW -le $tw -and $mR.ClientW -ge ($tw - 96) -and $mR.ClientH -le $th -and $mR.ClientH -ge ($th - 160)) `
                    ("case6: client size consistent with " + $tw + "x" + $th + " (borders subtracted)") `
                    ("client=" + $mR.ClientW + "x" + $mR.ClientH + ";outer=" + $mR.OuterW + "x" + $mR.OuterH)
                Assert-True ($mR.IsWindow -and $mR.Visible -and (Test-AliveProc $app6.Proc)) ("case6: process alive, window valid/visible after " + $tw + "x" + $th + " resize") `
                    ("alive=" + (Test-AliveProc $app6.Proc) + ";isWindow=" + $mR.IsWindow + ";visible=" + $mR.Visible)
            }
            $m800 = $resizeResults["800"]
            $m1280 = $resizeResults["1280"]
            if ($null -ne $m800 -and $null -ne $m1280) {
                Assert-True ($m1280.ClientW -gt $m800.ClientW -and $m1280.ClientH -gt $m800.ClientH) "case6: client area grew between 800x600 and 1280x800" `
                    ("client800=" + $m800.ClientW + "x" + $m800.ClientH + ";client1280=" + $m1280.ClientW + "x" + $m1280.ClientH)
            }
            $stop6 = Stop-AppGraceful -Proc $app6.Proc -Handle $w6.Handle
            Assert-True ($stop6.Gone -and $stop6.Graceful) "case6: WM_CLOSE closed app gracefully" ("gone=" + $stop6.Gone + ";graceful=" + $stop6.Graceful)
            Assert-True ($stop6.Gone -and $stop6.ExitCode -eq 0) "case6: graceful exit code == 0" ("exitCode=" + (Get-ExitCodeDesc $stop6.ExitCode))
            $logs6 = Save-AppLogs $app6
            $scan6 = Test-CrashText $logs6.Stderr
            Assert-True ($scan6.Count -eq 0) "case6: stderr has no crash markers" ("hits=" + $scan6.Detail)
        }

        # ===================================================================
        # CASE 7: DPI (QT_SCALE_FACTOR=1.5) + real DPI assertions
        # ===================================================================
        Write-Host ""
        Write-Host "===== CASE 7: DPI QT_SCALE_FACTOR=1.5 ====="
        $iso7 = New-IsolatedCase "case7"
        $c7Err = Join-Path $artifactDir "c7_dpi.stderr.log"
        $c7Out = Join-Path $artifactDir "c7_dpi.stdout.log"
        $app7 = Start-App -Arguments @("--page", "home") -StdErrPath $c7Err -StdOutPath $c7Out -Env (Get-IsolatedEnv $iso7 @{ "QT_SCALE_FACTOR" = "1.5" }) -Tag "case7"
        if ($null -eq $app7) {
            Assert-True $false "case7: process started" "process=null"
        } else {
            $w7 = Wait-Window -Proc $app7.Proc -TimeoutSec $WindowTimeoutSec
            Assert-True $w7.Alive "case7: process alive with QT_SCALE_FACTOR=1.5" ("alive=" + $w7.Alive + ";elapsedMs=" + $w7.ElapsedMs + ";exitCode=" + (Get-ExitCodeDesc $w7.ExitCode))
            Assert-True ($w7.Handle -ne 0) "case7: MainWindowHandle != 0 at 1.5 scale" ("handle=" + $w7.Handle)
            if ($w7.Alive) { Test-IsolationEffective "case7" $iso7 }
            if ($w7.Handle -ne 0) {
                $hwnd7 = [IntPtr]([int64]$w7.Handle)
                $m7 = Get-WindowMetrics $w7.Handle
                Assert-True ($m7.Visible -and $m7.OuterW -gt 0 -and $m7.OuterH -gt 0) "case7: window visible with non-empty rect at 1.5 scale" ("visible=" + $m7.Visible + ";outer=" + $m7.OuterW + "x" + $m7.OuterH)
                $dpi = [JmWin32Lifecycle]::GetDpiForWindow($hwnd7)
                Assert-True ($dpi -gt 0) "case7: GetDpiForWindow > 0" ("dpi=" + $dpi)
                Assert-True ($dpi -ge 96 -and $dpi -le 480) "case7: window DPI in plausible range 96..480" ("dpi=" + $dpi)
                $mon = [JmWin32Lifecycle]::MonitorFromWindow($hwnd7, 2)
                $dx = [uint32]0; $dy = [uint32]0
                $hr = -1
                try { $hr = [JmWin32Lifecycle]::GetDpiForMonitor($mon, 0, [ref]$dx, [ref]$dy) } catch { $hr = -1 }
                if ($script:DpiAware -and $hr -eq 0) {
                    Assert-True ($dx -gt 0 -and $dy -gt 0) "case7: monitor effective DPI > 0" ("monDpi=" + $dx + "x" + $dy)
                    Assert-True ([Math]::Abs([int]$dpi - [int]$dx) -le 1 -and [Math]::Abs([int]$dx - [int]$dy) -le 1) "case7: window DPI consistent with monitor effective DPI" ("windowDpi=" + $dpi + ";monDpi=" + $dx + "x" + $dy)
                } else {
                    Write-Note ("case7: GetDpiForMonitor cross-check skipped (hr=" + $hr + ";dpiAware=" + $script:DpiAware + ")")
                }
            }
            $stop7 = Stop-AppGraceful -Proc $app7.Proc -Handle $w7.Handle
            Assert-True ($stop7.Gone -and $stop7.Graceful) "case7: WM_CLOSE closed app gracefully" ("gone=" + $stop7.Gone + ";graceful=" + $stop7.Graceful)
            Assert-True ($stop7.Gone -and $stop7.ExitCode -eq 0) "case7: graceful exit code == 0" ("exitCode=" + (Get-ExitCodeDesc $stop7.ExitCode))
            $logs7 = Save-AppLogs $app7
            $scan7 = Test-CrashText $logs7.Stderr
            Assert-True ($scan7.Count -eq 0) "case7: stderr has no crash markers" ("hits=" + $scan7.Detail)
        }

        # ===================================================================
        # Global WER / Application Error scan for this exe since script start
        # ===================================================================
        $wer = Get-WerEventScan -Since $script:RunStart
        if ($wer.Available) {
            Assert-True ($wer.Count -eq 0) "global: no WER/Application Error/Hang events for exe since run start" ("count=" + $wer.Count + ";detail=" + $wer.Detail)
        } else {
            Write-Note ("global: WER/Application event log query unavailable (" + $wer.Detail + "); crash detection relies on exit codes + stderr")
        }
    } catch {
        $script:FailCount++
        $script:AnyFail = $true
        Write-Host ("[FAIL] unexpected error | actual=" + $_.Exception.Message)
    } finally {
        # -------------------------------------------------------------------
        # Cleanup: force-kill all tracked processes, delete isolation root, restore env.
        # -------------------------------------------------------------------
        Write-Host ""
        Write-Info "cleanup: force-killing remaining tracked processes"
        foreach ($app in @($script:Apps)) {
            try {
                if ($null -ne $app -and $null -ne $app.Proc) {
                    $app.Proc.Refresh()
                    if (-not $app.Proc.HasExited) {
                        Stop-Process -Id $app.Proc.Id -Force -ErrorAction SilentlyContinue
                    }
                }
            } catch { }
        }
        Start-Sleep -Milliseconds 300

        Set-EnvOrClear "JM_UI_CONFIG" $snapCfg
        Set-EnvOrClear "JM_DATA_DIR" $snapData
        Set-EnvOrClear "JM_CACHE_DIR" $snapCache
        Set-EnvOrClear "QT_SCALE_FACTOR" $snapScale
        Set-EnvOrClear "QT_FORCE_STDERR_LOGGING" $snapStderrLog
        if ($null -ne $script:OrigPath) { $env:PATH = $script:OrigPath }

        if (Test-Path -LiteralPath $script:IsoRoot) {
            $fullIso = [IO.Path]::GetFullPath($script:IsoRoot)
            $fullLocalLow = [IO.Path]::GetFullPath($localLow).TrimEnd('\')
            if ($fullIso.StartsWith($fullLocalLow + '\', [StringComparison]::OrdinalIgnoreCase) -and (Split-Path -Leaf $fullIso) -like 'jmdesk-lifecycle-*') {
                try { Remove-Item -LiteralPath $fullIso -Recurse -Force -ErrorAction Stop }
                catch { Write-Info ("cleanup: could not remove isolation root: " + $_.Exception.Message) }
            } else {
                Write-Info ("cleanup refused unexpected path: " + $fullIso)
            }
        }
    }

    Write-Host ""
    Write-Host ("[SUMMARY] pass=" + $script:PassCount + " fail=" + $script:FailCount + " artifacts=" + $artifactDir)
    if ($script:AnyFail) { $script:ExitCode = 1 } else { $script:ExitCode = 0 }
} finally {
    if ($script:TranscriptOn) {
        try { Stop-Transcript | Out-Null } catch { }
    }
}

exit $script:ExitCode
