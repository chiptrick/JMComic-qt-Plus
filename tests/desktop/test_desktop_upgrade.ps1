#requires -Version 5.1
<#
.SYNOPSIS
  Windows desktop upgrade / rollback / read-only cache / corrupt-config gate for JMComic Qt.

.DESCRIPTION
  Exercises the real jmcomic_qml.exe startup path so that main() runs
  DataMigrator::Run() with an isolated JM_UI_CONFIG / JM_DATA_DIR / JM_CACHE_DIR
  under %USERPROFILE%\AppData\LocalLow\jmcomic-upgrade-*（不用 %TEMP%：ProbeWritable
  可能拒绝导致回退真实配置）。每个 case 断言隔离确实生效，finally 清理。

  Cases（只验证下列实际夹具/断言，不夸大）:
    1. v1 ui.ini（[proxy] http3=true / apiLine=3 + [ui] theme=dark_pink）+ session.ini：
       启动 --page home，等窗口并优雅 WM_CLOSE 退出（exit 0）；断言 schemaVersion=2、
       backup/v1/ui.ini 存在且字节等于原文件、无 schemaVersion、旧键迁移为
       proxy/http3On=true、proxy/apiLine 仍为 3、ui/theme 仍为 dark_pink、
       session loggedIn 仍为 false、backup/v1/session.ini 存在。
    2. 同配置第二次启动：窗口可见 + 优雅退出 0；schema 仍为 2；backup/v1/ui.ini
       的字节/大小/mtime 不变；不生成 backup/v2。
    3. 回滚：用 backup/v1/ui.ini 覆盖 ui.ini 再启动一次；重新迁移回 schema 2，
       backup/v1 仍存在且未被覆盖，theme 仍为 dark_pink。
    4. 只读缓存目录：icacls 拒绝当前用户写权限；用 v1 配置 + 只读 JM_CACHE_DIR 启动，
       窗口仍可见、优雅退出 0；v1 迁移仍在隔离 cfg 内完成；finally 恢复 ACL 并删除。
    5. 损坏 ui.ini：写入非 INI 字节，启动后优雅退出 0；断言隔离 cfg 内存在
       ui.ini.corrupt-* 且其字节内容等于原损坏文件、ui.ini 被重建为 schemaVersion=2
       且不再含坏字节、backup/v1/session.ini 存在、stderr 无 QML 错误/崩溃标记。

  每个 run 都扫描 stderr（UTF-8）：
    - QML 错误（TypeError/ReferenceError/unknown page/Unable to assign/Binding loop/
      QQmlApplicationEngine failed 等）在白名单之外即 FAIL；
    - 崩溃标记（FATAL EXCEPTION / terminate called / Access violation /
      Assertion failed / 0xC0000005 / Fatal signal 等）即 FAIL；
    - 停止走 WM_CLOSE（PostMessage），并断言退出码 == 0；仅当优雅退出失败才升级强杀，
      且强杀/失败会通过 Check 传播为 FAIL。

  --regress is deliberately not used here: Regression::UseIsolatedConfig()
  overrides JM_UI_CONFIG, so it cannot assert migration of this config. Window
  visibility is the gate after migration instead.

  Exit codes:
    0 = every check passed
    1 = at least one assertion failed
    2 = harness/setup failure (missing exe/Qt/MinGW, ACL setup, cleanup environment)

.NOTES
  PowerShell 5.1 compatible. The script source is UTF-8 with BOM.
  Usage:
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File tests\desktop\test_desktop_upgrade.ps1
  Optional:
    -ExePath C:\path\jmcomic_qml.exe
    -WindowTimeoutSec 10
    -QtBin C:\Qt\6.12.0\mingw_64\bin        (priority: -QtBin > env QTDIR\bin > auto-probe)
    -MingwBin C:\Qt\Tools\mingw1310_64\bin
    -QmlErrorWhitelist @('QML debugging is enabled')
#>

[CmdletBinding()]
param(
    [string]$ExePath = '',
    [int]$WindowTimeoutSec = 10,
    [string]$QtBin = '',
    [string]$MingwBin = '',
    [string[]]$QmlErrorWhitelist = @('QML debugging is enabled')
)

Set-StrictMode -Version 2.0

# ---------------------------------------------------------------------------
# Qt / MinGW bin resolution（参数 > QTDIR > 自动探测；缺失 -> ENV exit 2）
# ---------------------------------------------------------------------------
$qtCandidates = New-Object System.Collections.ArrayList
if (-not [string]::IsNullOrWhiteSpace($env:QTDIR)) { [void]$qtCandidates.Add((Join-Path $env:QTDIR 'bin')) }
[void]$qtCandidates.Add('C:\Qt\6.12.0\mingw_64\bin')
if (Test-Path -LiteralPath 'C:\Qt') {
    Get-ChildItem -LiteralPath 'C:\Qt' -Directory -ErrorAction SilentlyContinue |
        Sort-Object Name -Descending |
        ForEach-Object { [void]$qtCandidates.Add((Join-Path $_.FullName 'mingw_64\bin')) }
}
$resolvedQt = $null
if (-not [string]::IsNullOrWhiteSpace($QtBin)) {
    if (Test-Path -LiteralPath (Join-Path $QtBin 'Qt6Core.dll') -PathType Leaf) { $resolvedQt = [IO.Path]::GetFullPath($QtBin) }
    else { Write-Host ('[ENV FAIL] -QtBin invalid (Qt6Core.dll not found): ' + $QtBin); exit 2 }
} else {
    foreach ($c in $qtCandidates) {
        if (-not [string]::IsNullOrWhiteSpace($c) -and (Test-Path -LiteralPath (Join-Path $c 'Qt6Core.dll') -PathType Leaf)) {
            $resolvedQt = [IO.Path]::GetFullPath($c); break
        }
    }
}
if ($null -eq $resolvedQt) {
    Write-Host ('[ENV FAIL] Qt bin not found (need Qt6Core.dll; set QTDIR or -QtBin; tried: ' + ($qtCandidates -join '; ') + ')')
    exit 2
}
$mingwCandidates = New-Object System.Collections.ArrayList
if (-not [string]::IsNullOrWhiteSpace($env:QTDIR)) {
    $qtRoot = Split-Path -Parent (Split-Path -Parent $env:QTDIR)
    if (-not [string]::IsNullOrWhiteSpace($qtRoot)) { [void]$mingwCandidates.Add((Join-Path $qtRoot 'Tools\mingw1310_64\bin')) }
}
[void]$mingwCandidates.Add('C:\Qt\Tools\mingw1310_64\bin')
if (Test-Path -LiteralPath 'C:\Qt\Tools') {
    Get-ChildItem -LiteralPath 'C:\Qt\Tools' -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -like 'mingw*' } |
        Sort-Object Name -Descending |
        ForEach-Object { [void]$mingwCandidates.Add((Join-Path $_.FullName 'bin')) }
}
$resolvedMingw = $null
if (-not [string]::IsNullOrWhiteSpace($MingwBin)) {
    if (Test-Path -LiteralPath (Join-Path $MingwBin 'libstdc++-6.dll') -PathType Leaf) { $resolvedMingw = [IO.Path]::GetFullPath($MingwBin) }
    else { Write-Host ('[ENV FAIL] -MingwBin invalid (libstdc++-6.dll not found): ' + $MingwBin); exit 2 }
} else {
    foreach ($c in $mingwCandidates) {
        if (-not [string]::IsNullOrWhiteSpace($c) -and (Test-Path -LiteralPath (Join-Path $c 'libstdc++-6.dll') -PathType Leaf)) {
            $resolvedMingw = [IO.Path]::GetFullPath($c); break
        }
    }
}
if ($null -eq $resolvedMingw) {
    Write-Host ('[ENV FAIL] MinGW bin not found (need libstdc++-6.dll; set -MingwBin; tried: ' + ($mingwCandidates -join '; ') + ')')
    exit 2
}
$env:PATH = $resolvedQt + ';' + $resolvedMingw + ';' + $env:PATH
$script:QmlErrorWhitelist = @($QmlErrorWhitelist)
$ErrorActionPreference = 'Stop'

$script:Checks = 0
$script:Failures = 0
$script:LogPath = $null
$script:LogEncoding = New-Object System.Text.UTF8Encoding($false)
$script:ActiveProcs = New-Object System.Collections.ArrayList
$script:AclEntries = New-Object System.Collections.ArrayList
$script:TempRoot = $null
$script:CleanupFailed = $false

function Write-Log {
    param([string]$Message)
    $line = '[{0}] {1}' -f (Get-Date -Format 'HH:mm:ss.fff'), $Message
    Write-Host $line
    if ($null -ne $script:LogPath) {
        try {
            [IO.File]::AppendAllText($script:LogPath, $line + "`r`n", $script:LogEncoding)
        } catch {
            Write-Host ('[log-write-failed] ' + $_.Exception.Message)
        }
    }
}

function New-UniqueToken {
    return ([Guid]::NewGuid().ToString('N').Substring(0, 8))
}

function Format-Nullable {
    param($Value)
    if ($null -eq $Value) { return '<null>' }
    $s = [string]$Value
    if ($s.Length -eq 0) { return '<empty>' }
    return $s
}

function Format-IniValue {
    param($Value)
    if ($null -eq $Value) { return '<missing>' }
    $s = [string]$Value
    if ($s.Length -eq 0) { return '<empty>' }
    return $s
}

function Check {
    param(
        [string]$Name,
        [bool]$Ok,
        [string]$Actual
    )
    $script:Checks++
    if ($Ok) {
        Write-Log ('PASS {0} | actual: {1}' -f $Name, $Actual)
    } else {
        $script:Failures++
        Write-Log ('FAIL {0} | actual: {1}' -f $Name, $Actual)
    }
}

function Get-IniValue {
    param(
        [string]$Path,
        [string]$Section,
        [string]$Key
    )
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        return $null
    }
    $current = $null
    foreach ($raw in [IO.File]::ReadAllLines($Path)) {
        $line = $raw.Trim()
        if ($line.Length -eq 0) { continue }
        if ($line.StartsWith(';') -or $line.StartsWith('#')) { continue }
        if ($line.StartsWith('[') -and $line.EndsWith(']')) {
            $current = $line.Substring(1, $line.Length - 2).Trim()
            continue
        }
        $idx = $line.IndexOf('=')
        if ($idx -lt 1) { continue }
        if ($null -ne $current -and $current -ieq $Section) {
            $k = $line.Substring(0, $idx).Trim()
            if ($k -ieq $Key) {
                return $line.Substring($idx + 1).Trim()
            }
        }
    }
    return $null
}

function Get-Sha256 {
    param([string]$Path)
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        return $null
    }
    try {
        return (Get-FileHash -LiteralPath $Path -Algorithm SHA256 -ErrorAction Stop).Hash
    } catch {
        return $null
    }
}

function Get-FileSnapshot {
    param([string]$Path)
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        return [pscustomobject]@{
            Exists = $false
            Length = 0
            LastWriteTicks = 0
            Sha256 = $null
        }
    }
    $fi = Get-Item -LiteralPath $Path -Force
    return [pscustomobject]@{
        Exists = $true
        Length = $fi.Length
        LastWriteTicks = $fi.LastWriteTimeUtc.Ticks
        Sha256 = (Get-Sha256 $Path)
    }
}

function Write-AsciiFile {
    param(
        [string]$Path,
        [string]$Content
    )
    $parent = Split-Path -Parent $Path
    if (-not [string]::IsNullOrEmpty($parent) -and -not [IO.Directory]::Exists($parent)) {
        [void][IO.Directory]::CreateDirectory($parent)
    }
    $enc = New-Object System.Text.ASCIIEncoding
    [IO.File]::WriteAllText($Path, $Content, $enc)
}

function New-CaseDir {
    param([string]$Name)
    $p = Join-Path $script:TempRoot $Name
    [void][IO.Directory]::CreateDirectory($p)
    return $p
}

# ---------------------------------------------------------------------------
# Win32 WM_CLOSE helper + log scan patterns
# ---------------------------------------------------------------------------
$win32Src = @"
using System;
using System.Runtime.InteropServices;
public static class JmUpgradeWin32
{
    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool PostMessage(IntPtr hWnd, uint Msg, IntPtr wParam, IntPtr lParam);
}
"@
if (-not ("JmUpgradeWin32" -as [type])) {
    try { Add-Type -TypeDefinition $win32Src -ErrorAction Stop }
    catch { Write-Log ('WARN add-type failed: ' + $_.Exception.Message) }
}

$script:QmlErrorPatterns = @(
    'unknown page',
    'TypeError',
    'ReferenceError',
    'SyntaxError',
    'RangeError',
    'is not defined',
    'Unable to assign',
    'Cannot assign',
    'Binding loop',
    'QQmlApplicationEngine failed',
    'Failed to load component',
    'Component is not ready',
    'file:///[^\s]+:\d+(:\d+)?:\s+.*(Error|error)'
)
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

function Format-ExitCodeDesc {
    param($Code)
    if ($null -eq $Code) { return '<null>' }
    $i = 0
    try { $i = [int]$Code } catch { return ('<invalid ' + $Code + '>') }
    if ($i -eq 0) { return '0 (normal)' }
    $u = [BitConverter]::ToUInt32([BitConverter]::GetBytes($i), 0)
    $hex = $u.ToString('X8')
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
    if ($names.ContainsKey($hex)) { return ('' + $i + ' (0x' + $hex + ' ' + $names[$hex] + ')') }
    return ('' + $i + ' (0x' + $hex + ')')
}

function Get-LogScan {
    param(
        [string]$Text,
        [string[]]$Patterns,
        [string[]]$Whitelist = @(),
        [string]$Kind = 'log'
    )
    if ($null -eq $Text) {
        return [pscustomobject]@{ Count = 1; Detail = 'LOG_MISSING' }
    }
    $lines = @($Text -split "`r?`n")
    $hits = New-Object System.Collections.ArrayList
    $idx = 0
    foreach ($line in $lines) {
        $idx++
        if ([string]::IsNullOrEmpty($line)) { continue }
        $skip = $false
        if ($null -ne $Whitelist) {
            foreach ($w in $Whitelist) {
                if (-not [string]::IsNullOrEmpty($w) -and $line -match $w) { $skip = $true; break }
            }
        }
        if ($skip) { continue }
        foreach ($pat in $Patterns) {
            if ($line -match $pat) {
                [void]$hits.Add(('line ' + $idx + ' [' + $Kind + '] ' + $line.Trim()))
                break
            }
        }
    }
    $detail = 'none'
    if ($hits.Count -gt 0) {
        $detail = (($hits | Select-Object -First 5) -join ' | ')
        if ($hits.Count -gt 5) { $detail = $detail + ' ...(+' + ($hits.Count - 5) + ')' }
    }
    return [pscustomobject]@{ Count = $hits.Count; Detail = $detail }
}

# 数据目录隔离探针：未完成下载任务 meta 启动时会被 LoadPersisted 改写为 interrupted
function Add-DownloadIsolationMarker {
    param([string]$DataDir, [string]$Tag)
    $dir = Join-Path $DataDir ("download\iso-probe-" + $Tag + "\iso-probe-" + $Tag)
    [void][IO.Directory]::CreateDirectory($dir)
    $path = Join-Path $dir '.jm-download.json'
    Write-AsciiFile -Path $path -Content ('{"albumId":"iso-' + $Tag + '","chapterId":"iso-' + $Tag + '","albumTitle":"iso","chapterName":"probe","total":1,"done":0,"state":"queued"}')
    return $path
}

function Test-DownloadIsolationMarker {
    param([string]$MetaPath)
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt 5) {
        if (Test-Path -LiteralPath $MetaPath -PathType Leaf) {
            try {
                $t = [IO.File]::ReadAllText($MetaPath, [Text.Encoding]::UTF8)
                if ($t -match '"state"\s*:\s*"interrupted"') { return $true }
            } catch { }
        }
        Start-Sleep -Milliseconds 100
    }
    return $false
}

function New-AppEnvironment {
    param(
        [string]$ConfigDir,
        [string]$DataDir,
        [string]$CacheDir
    )
    return @{
        'JM_UI_CONFIG' = $ConfigDir
        'JM_DATA_DIR' = $DataDir
        'JM_CACHE_DIR' = $CacheDir
        'JM_SESSION_FILE' = $null
        'QT_QPA_PLATFORM' = $null
        'QT_FORCE_STDERR_LOGGING' = '1'
    }
}

function Invoke-JmApp {
    param(
        [string]$Name,
        [hashtable]$Environment,
        [string[]]$Arguments = @('--page', 'home'),
        [int]$TimeoutSec = 10,
        [int]$SettleMs = 600
    )

    $stdout = Join-Path $script:ArtifactDir ($Name + '.stdout.log')
    $stderr = Join-Path $script:ArtifactDir ($Name + '.stderr.log')
    Remove-Item -LiteralPath $stdout -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $stderr -Force -ErrorAction SilentlyContinue

    # 用 ProcessStartInfo 直接启动：PS 5.1 的 Start-Process -PassThru + 重定向读到的
    # ExitCode 不可靠（实测失真），且 stderr/stdout 需异步读取避免管道写满阻塞。
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $script:Exe
    $psi.Arguments = ($Arguments -join ' ')
    $psi.WorkingDirectory = (Split-Path -Parent $script:Exe)
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.StandardOutputEncoding = [Text.Encoding]::UTF8
    $psi.StandardErrorEncoding = [Text.Encoding]::UTF8
    foreach ($k in @($Environment.Keys)) {
        $v = $Environment[$k]
        if ($null -eq $v) {
            if ($psi.EnvironmentVariables.ContainsKey($k)) { $psi.EnvironmentVariables.Remove($k) }
        } else {
            $psi.EnvironmentVariables[$k] = [string]$v
        }
    }

    $proc = [System.Diagnostics.Process]::Start($psi)
    if ($null -eq $proc) {
        throw ('Process.Start returned null for ' + $script:Exe)
    }
    $outTask = $proc.StandardOutput.ReadToEndAsync()
    $errTask = $proc.StandardError.ReadToEndAsync()
    [void]$script:ActiveProcs.Add($proc)

    Write-Log ('START {0} pid={1} exe={2} args={3}' -f $Name, $proc.Id, $script:Exe, ($Arguments -join ' '))

    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSec)
    $handle = [IntPtr]::Zero
    $title = ''
    $exited = $false
    $exitCode = $null

    while ([DateTime]::UtcNow -lt $deadline) {
        try { $proc.Refresh() } catch { }
        if ($proc.HasExited) {
            $exited = $true
            try { $exitCode = $proc.ExitCode } catch { $exitCode = -999 }
            break
        }
        if ($proc.MainWindowHandle -ne [IntPtr]::Zero) {
            $handle = $proc.MainWindowHandle
            $title = $proc.MainWindowTitle
            break
        }
        Start-Sleep -Milliseconds 200
    }

    $windowShown = ($handle -ne [IntPtr]::Zero)
    $stillRunning = $false

    if ($windowShown -and $SettleMs -gt 0) {
        Start-Sleep -Milliseconds $SettleMs
        try { $proc.Refresh() } catch { }
        $stillRunning = -not $proc.HasExited
        if (-not $stillRunning) {
            $exited = $true
            try { $exitCode = $proc.ExitCode } catch { $exitCode = -999 }
        }
    } elseif ($windowShown) {
        try { $proc.Refresh() } catch { }
        $stillRunning = -not $proc.HasExited
    }

    Write-Log ('WINDOW {0} shown={1} handle={2} title={3} exited={4} exitCode={5} stillRunning={6} timeoutSec={7}' -f `
        $Name, $windowShown, [string]$handle, ("'" + $title + "'"), $exited, (Format-Nullable $exitCode), $stillRunning, $TimeoutSec)

    return [pscustomobject]@{
        Name = $Name
        Process = $proc
        OutTask = $outTask
        ErrTask = $errTask
        WindowShown = $windowShown
        Handle = $handle
        Title = $title
        Exited = $exited
        ExitCode = $exitCode
        Timeout = ((-not $windowShown) -and (-not $exited))
        StillRunning = $stillRunning
        Stdout = $stdout
        Stderr = $stderr
    }
}

function Save-RunLogs {
    param($Run)
    $outText = ''
    $errText = ''
    try { if ($Run.OutTask.Wait(3000)) { $outText = [string]$Run.OutTask.Result } } catch { }
    try { if ($Run.ErrTask.Wait(3000)) { $errText = [string]$Run.ErrTask.Result } } catch { }
    try { [IO.File]::WriteAllText($Run.Stdout, $outText, $script:LogEncoding) } catch { }
    try { [IO.File]::WriteAllText($Run.Stderr, $errText, $script:LogEncoding) } catch { }
    return [pscustomobject]@{ StdoutText = $outText; StderrText = $errText }
}

function Stop-JmApp {
    param($Run, [int]$WaitMs = 8000)
    if ($null -eq $Run) {
        return [pscustomobject]@{ Name = '<null>'; Gone = $true; WasRunning = $false; Graceful = $false; Posted = $false; ExitCode = $null; ElapsedMs = 0 }
    }
    $proc = $Run.Process
    $name = $Run.Name
    $sw = [System.Diagnostics.Stopwatch]::StartNew()

    $alreadyExited = $false
    try { $alreadyExited = $proc.HasExited } catch { $alreadyExited = $true }
    if ($alreadyExited) {
        $code0 = $null
        try { $code0 = $proc.ExitCode } catch { }
        Write-Log ('STOPPED {0} pid={1} gone=True wasRunning=False alreadyExited=True exitCode={2}' -f $name, $proc.Id, (Format-ExitCodeDesc $code0))
        [void]$script:ActiveProcs.Remove($proc)
        return [pscustomobject]@{ Name = $name; Gone = $true; WasRunning = $false; Graceful = $false; Posted = $false; ExitCode = $code0; ElapsedMs = 0 }
    }

    # 优先 WM_CLOSE 优雅关闭（与用户点关闭按钮同路径），超时才升级强杀
    $hwnd = [IntPtr]::Zero
    try { $hwnd = [IntPtr]([int64]$Run.Handle.ToInt64()) } catch { $hwnd = [IntPtr]::Zero }
    $posted = $false
    if ($hwnd -ne [IntPtr]::Zero -and ("JmUpgradeWin32" -as [type])) {
        $posted = [JmUpgradeWin32]::PostMessage($hwnd, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
    }
    $graceful = $false
    if ($posted) {
        try { $graceful = $proc.WaitForExit($WaitMs) } catch { $graceful = $false }
    } else {
        try { $graceful = $proc.WaitForExit(300) } catch { $graceful = $false }
    }
    $gone = $false
    try { $proc.Refresh(); $gone = $proc.HasExited } catch { $gone = $false }
    if (-not $gone) {
        Write-Log ('STOP {0} pid={1} graceful-timeout posted={2}, escalating to force kill' -f $name, $proc.Id, $posted)
        try { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue } catch { }
        try { $gone = $proc.WaitForExit(5000) } catch { $gone = $proc.HasExited }
    }
    if (-not $gone) {
        try { & taskkill.exe /PID $proc.Id /T /F 2>$null | Out-Null } catch { }
        try { $gone = $proc.WaitForExit(3000) } catch { $gone = $false }
    }

    $sw.Stop()
    $code = $null
    try {
        if ($proc.HasExited) { $code = $proc.ExitCode }
    } catch { }
    Write-Log ('STOPPED {0} pid={1} gone={2} wasRunning=True graceful={3} posted={4} exitCode={5} stopMs={6}' -f $name, $proc.Id, $gone, $graceful, $posted, (Format-ExitCodeDesc $code), $sw.ElapsedMilliseconds)
    [void]$script:ActiveProcs.Remove($proc)
    return [pscustomobject]@{
        Name = $name
        Gone = [bool]$gone
        WasRunning = $true
        Graceful = [bool]$graceful
        Posted = [bool]$posted
        ExitCode = $code
        ElapsedMs = [int]$sw.ElapsedMilliseconds
    }
}

function Complete-Run {
    param([string]$Prefix, $Run)
    $stop = Stop-JmApp -Run $Run
    Check -Name ($Prefix + ' stop-gone') -Ok $stop.Gone -Actual ('gone=' + $stop.Gone + ' wasRunning=' + $stop.WasRunning + ' graceful=' + $stop.Graceful + ' posted=' + $stop.Posted + ' exitCode=' + (Format-ExitCodeDesc $stop.ExitCode) + ' stopMs=' + $stop.ElapsedMs)
    Check -Name ($Prefix + ' graceful-exit-code-zero') -Ok ($stop.Gone -and $stop.ExitCode -eq 0) -Actual ('graceful=' + $stop.Graceful + ' posted=' + $stop.Posted + ' exitCode=' + (Format-ExitCodeDesc $stop.ExitCode))
    $logs = Save-RunLogs -Run $Run
    $qml = Get-LogScan -Text $logs.StderrText -Patterns $script:QmlErrorPatterns -Whitelist $script:QmlErrorWhitelist -Kind 'qml'
    Check -Name ($Prefix + ' stderr-no-qml-errors') -Ok ($qml.Count -eq 0) -Actual ('hits=' + $qml.Count + ' detail=' + $qml.Detail)
    $crash = Get-LogScan -Text $logs.StderrText -Patterns $script:CrashPatterns -Kind 'crash'
    Check -Name ($Prefix + ' stderr-no-crash-markers') -Ok ($crash.Count -eq 0) -Actual ('hits=' + $crash.Count + ' detail=' + $crash.Detail)
    return $stop
}

function Stop-AllActive {
    foreach ($proc in @($script:ActiveProcs)) {
        $gone = $false
        try {
            if (-not $proc.HasExited) {
                Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
            }
        } catch { }
        try { $gone = $proc.WaitForExit(3000) } catch { $gone = $true }
        if (-not $gone) {
            try { & taskkill.exe /PID $proc.Id /T /F 2>$null | Out-Null } catch { }
            try { [void]$proc.WaitForExit(3000) } catch { }
        }
    }
    $script:ActiveProcs.Clear()
}

function Invoke-Icacls {
    param([string[]]$Arguments)
    $lines = & icacls.exe @Arguments 2>&1
    $code = $LASTEXITCODE
    $text = ($lines | Out-String).Trim()
    $text = $text -replace "`r?`n", ' | '
    Write-Log ('ICACLS args={0} exit={1} output={2}' -f ($Arguments -join ' '), $code, $text)
    return $code
}

function Restore-AllAcls {
    foreach ($entry in @($script:AclEntries)) {
        if (-not (Test-Path -LiteralPath $entry.Path)) {
            [void]$script:AclEntries.Remove($entry)
            continue
        }
        $code = Invoke-Icacls -Arguments @($entry.Path, '/remove:d', $entry.User)
        if ($code -eq 0) {
            [void]$script:AclEntries.Remove($entry)
        } else {
            $script:CleanupFailed = $true
            Write-Log ('WARN acl-restore-failed path={0} exit={1}' -f $entry.Path, $code)
        }
    }
}

function Test-DirectoryWritable {
    param([string]$Path)
    $probe = Join-Path $Path ('.jm-write-probe-' + [Guid]::NewGuid().ToString('N'))
    try {
        [IO.File]::WriteAllText($probe, 'probe')
        try { [IO.File]::Delete($probe) } catch { }
        return $true
    } catch {
        return $false
    }
}

function Remove-DirectorySafe {
    param([string]$Path)
    if ([string]::IsNullOrEmpty($Path)) { return $false }
    $full = [IO.Path]::GetFullPath($Path).TrimEnd('\')
    $temp = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')
    $localLow = [IO.Path]::GetFullPath((Join-Path $env:USERPROFILE 'AppData\LocalLow')).TrimEnd('\')
    $allowed = $full.StartsWith($temp + '\', [StringComparison]::OrdinalIgnoreCase) -or $full.StartsWith($localLow + '\', [StringComparison]::OrdinalIgnoreCase)
    if (-not $allowed) {
        Write-Log ('WARN cleanup-refused path={0}' -f $full)
        return $false
    }
    if (-not [IO.Directory]::Exists($full)) { return $true }
    try {
        Get-ChildItem -LiteralPath $full -Recurse -Force -ErrorAction SilentlyContinue | ForEach-Object {
            try {
                if (($_.Attributes -band [IO.FileAttributes]::ReadOnly) -ne 0) {
                    $_.Attributes = $_.Attributes -bxor [IO.FileAttributes]::ReadOnly
                }
            } catch { }
        }
        [IO.Directory]::Delete($full, $true)
        Write-Log ('CLEAN dir-removed={0}' -f $full)
        return $true
    } catch {
        Write-Log ('WARN cleanup-failed path={0} error={1}' -f $full, $_.Exception.Message)
        return $false
    }
}

# ---------------------------------------------------------------------------
# Harness initialization
# ---------------------------------------------------------------------------
$scriptDir = $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($scriptDir)) {
    $scriptDir = [IO.Directory]::GetCurrentDirectory()
}
$repoRoot = [IO.Path]::GetFullPath((Join-Path $scriptDir '..\..'))
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$token = New-UniqueToken
$artifactBase = Join-Path $scriptDir '_artifacts'
if (-not [IO.Directory]::Exists($artifactBase)) {
    [void][IO.Directory]::CreateDirectory($artifactBase)
}
$script:ArtifactDir = Join-Path $artifactBase ($stamp + '-' + $PID + '-' + $token)
[void][IO.Directory]::CreateDirectory($script:ArtifactDir)
$script:LogPath = Join-Path $script:ArtifactDir 'summary.log'

if ([string]::IsNullOrWhiteSpace($ExePath)) {
    $script:Exe = Join-Path $repoRoot 'cpp\shell\qmlui\build\jmcomic_qml.exe'
} else {
    $script:Exe = [IO.Path]::GetFullPath($ExePath)
}

Write-Log ('START script={0}' -f $PSCommandPath)
Write-Log ('HOST user={0} computer={1} ps={2}' -f [Environment]::UserName, $env:COMPUTERNAME, $PSVersionTable.PSVersion.ToString())
Write-Log ('ARTIFACTS {0}' -f $script:ArtifactDir)
Write-Log ('EXE {0}' -f $script:Exe)
Write-Log ('CONFIG-WINDOW-TIMEOUT-SEC {0}' -f $WindowTimeoutSec)

if (-not (Test-Path -LiteralPath $script:Exe -PathType Leaf)) {
    Write-Log ('FATAL exe-not-found path={0}' -f $script:Exe)
    Write-Log ('SUMMARY total={0} pass=0 fail=0 artifacts={1}' -f $script:Checks, $script:ArtifactDir)
    Write-Log 'EXIT 2'
    exit 2
}

$script:TempRoot = Join-Path (Join-Path $env:USERPROFILE 'AppData\LocalLow') ('jmcomic-upgrade-' + $stamp + '-' + $token)
try {
    [void][IO.Directory]::CreateDirectory($script:TempRoot)
} catch {
    Write-Log ('FATAL temp-create-failed path={0} error={1}' -f $script:TempRoot, $_.Exception.Message)
    Write-Log ('SUMMARY total={0} pass=0 fail=0 artifacts={1}' -f $script:Checks, $script:ArtifactDir)
    Write-Log 'EXIT 2'
    exit 2
}
Write-Log ('TEMP {0}' -f $script:TempRoot)

$fatal = $null

try {
    # ------------------------------------------------------------------
    # CASE 1: v1 config upgrade on a real exe startup
    # ------------------------------------------------------------------
    Write-Log '=== CASE 1: v1 upgrade on real exe startup ==='
    $cfgA = New-CaseDir 'case1-config'
    $dataA = New-CaseDir 'case1-data'
    $cacheA = New-CaseDir 'case1-cache'
    $markerA = Add-DownloadIsolationMarker -DataDir $dataA -Tag 'case1'
    $uiA = Join-Path $cfgA 'ui.ini'
    $sessionA = Join-Path $cfgA 'session.ini'
    $uiV1 = "[proxy]`r`nhttp3=true`r`napiLine=3`r`n`r`n[ui]`r`ntheme=dark_pink`r`n"
    Write-AsciiFile -Path $uiA -Content $uiV1
    Write-AsciiFile -Path $sessionA -Content "[session]`r`nloggedIn=false`r`n"
    $uiOriginalHash = Get-Sha256 $uiA
    Write-Log ('INFO case1 input ui={0} hash={1}' -f $uiA, $uiOriginalHash)

    $run1 = Invoke-JmApp -Name 'case1-upgrade' -Environment (New-AppEnvironment -ConfigDir $cfgA -DataDir $dataA -CacheDir $cacheA) -TimeoutSec $WindowTimeoutSec -SettleMs 800
    $windowActual = 'shown={0} handle={1} title={2} exited={3} exitCode={4}' -f $run1.WindowShown, [string]$run1.Handle, ("'" + $run1.Title + "'"), $run1.Exited, (Format-Nullable $run1.ExitCode)
    Check -Name 'case1 window-visible' -Ok $run1.WindowShown -Actual $windowActual
    Check -Name 'case1 process-alive-after-settle' -Ok ($run1.WindowShown -and $run1.StillRunning) -Actual ('stillRunning=' + $run1.StillRunning + ' exited=' + $run1.Exited + ' exitCode=' + (Format-Nullable $run1.ExitCode))
    [void](Complete-Run -Prefix 'case1' -Run $run1)

    $schema = Get-IniValue -Path $uiA -Section 'meta' -Key 'schemaVersion'
    Check -Name 'case1 schemaVersion==2' -Ok ($schema -eq '2') -Actual ('schemaVersion=' + (Format-IniValue $schema))

    $backupUi = Join-Path $cfgA 'backup\v1\ui.ini'
    $backupUiExists = Test-Path -LiteralPath $backupUi -PathType Leaf
    Check -Name 'case1 backup-v1-ui-exists' -Ok $backupUiExists -Actual ('path=' + $backupUi + ' exists=' + $backupUiExists)

    $backupHash = $null
    if ($backupUiExists) { $backupHash = Get-Sha256 $backupUi }
    Check -Name 'case1 backup-v1-ui-is-original-bytes' -Ok ($backupUiExists -and $backupHash -eq $uiOriginalHash) -Actual ('backupHash=' + (Format-Nullable $backupHash) + ' originalHash=' + (Format-Nullable $uiOriginalHash))
    $backupSchema = Get-IniValue -Path $backupUi -Section 'meta' -Key 'schemaVersion'
    Check -Name 'case1 backup-ui-has-no-schemaVersion' -Ok ($null -eq $backupSchema) -Actual ('backup.schemaVersion=' + (Format-IniValue $backupSchema))

    $http3A = Get-IniValue -Path $uiA -Section 'proxy' -Key 'http3On'
    Check -Name 'case1 proxy-http3On-true' -Ok ($http3A -eq 'true') -Actual ('http3On=' + (Format-IniValue $http3A))
    $apiA = Get-IniValue -Path $uiA -Section 'proxy' -Key 'apiLine'
    Check -Name 'case1 proxy-apiLine-still-3' -Ok ($apiA -eq '3') -Actual ('apiLine=' + (Format-IniValue $apiA))
    $themeA = Get-IniValue -Path $uiA -Section 'ui' -Key 'theme'
    Check -Name 'case1 ui-theme-still-dark_pink' -Ok ($themeA -eq 'dark_pink') -Actual ('theme=' + (Format-IniValue $themeA))
    $loggedA = Get-IniValue -Path $sessionA -Section 'session' -Key 'loggedIn'
    Check -Name 'case1 session-loggedIn-still-false' -Ok ($loggedA -eq 'false') -Actual ('loggedIn=' + (Format-IniValue $loggedA))

    $backupSession = Join-Path $cfgA 'backup\v1\session.ini'
    $backupSessionExists = Test-Path -LiteralPath $backupSession -PathType Leaf
    Check -Name 'case1 backup-v1-session-exists' -Ok $backupSessionExists -Actual ('path=' + $backupSession + ' exists=' + $backupSessionExists)

    # 隔离生效（C-02）：所有迁移/备份文件落在隔离 cfg 内，隔离 data 内的探针被处理
    Check -Name 'case1 isolation-config-dir-effective' -Ok (($schema -eq '2') -and $backupUiExists) -Actual ('schema=' + (Format-IniValue $schema) + ' backupV1=' + $backupUiExists + ' cfg=' + $cfgA)
    $markerAOk = Test-DownloadIsolationMarker -MetaPath $markerA
    Check -Name 'case1 isolation-data-dir-effective' -Ok $markerAOk -Actual ('metaInterrupted=' + $markerAOk + ' meta=' + $markerA)
    $corruptA = @(Get-ChildItem -LiteralPath $cfgA -Filter '*.corrupt-*' -Force -ErrorAction SilentlyContinue).Count
    Check -Name 'case1 isolation-no-corrupt-files' -Ok ($corruptA -eq 0) -Actual ('corruptCount=' + $corruptA)

    # ------------------------------------------------------------------
    # CASE 2: idempotent second startup on the same config
    # ------------------------------------------------------------------
    Write-Log '=== CASE 2: idempotent second startup ==='
    $backupBefore2 = Get-FileSnapshot $backupUi
    $run2 = Invoke-JmApp -Name 'case2-idempotent' -Environment (New-AppEnvironment -ConfigDir $cfgA -DataDir $dataA -CacheDir $cacheA) -TimeoutSec $WindowTimeoutSec -SettleMs 800
    $window2Actual = 'shown={0} handle={1} title={2} exited={3} exitCode={4}' -f $run2.WindowShown, [string]$run2.Handle, ("'" + $run2.Title + "'"), $run2.Exited, (Format-Nullable $run2.ExitCode)
    Check -Name 'case2 window-visible' -Ok $run2.WindowShown -Actual $window2Actual
    Check -Name 'case2 process-alive-after-settle' -Ok ($run2.WindowShown -and $run2.StillRunning) -Actual ('stillRunning=' + $run2.StillRunning + ' exited=' + $run2.Exited + ' exitCode=' + (Format-Nullable $run2.ExitCode))
    [void](Complete-Run -Prefix 'case2' -Run $run2)

    $schema2 = Get-IniValue -Path $uiA -Section 'meta' -Key 'schemaVersion'
    Check -Name 'case2 schemaVersion-still-2' -Ok ($schema2 -eq '2') -Actual ('schemaVersion=' + (Format-IniValue $schema2))
    Check -Name 'case2 isolation-config-dir-effective' -Ok (($schema2 -eq '2') -and (Test-Path -LiteralPath $backupUi -PathType Leaf)) -Actual ('schema=' + (Format-IniValue $schema2) + ' backupV1=' + (Test-Path -LiteralPath $backupUi -PathType Leaf))
    Check -Name 'case2 isolation-data-dir-effective' -Ok (Test-DownloadIsolationMarker -MetaPath $markerA) -Actual ('meta=' + $markerA)
    $backupAfter2 = Get-FileSnapshot $backupUi
    Check -Name 'case2 backup-ui-size-unchanged' -Ok ($backupBefore2.Exists -and $backupAfter2.Exists -and $backupBefore2.Length -eq $backupAfter2.Length) -Actual ('beforeLength=' + $backupBefore2.Length + ' afterLength=' + $backupAfter2.Length)
    Check -Name 'case2 backup-ui-content-unchanged' -Ok ($backupBefore2.Exists -and $backupAfter2.Exists -and $backupBefore2.Sha256 -eq $backupAfter2.Sha256) -Actual ('beforeHash=' + (Format-Nullable $backupBefore2.Sha256) + ' afterHash=' + (Format-Nullable $backupAfter2.Sha256))
    Check -Name 'case2 backup-ui-mtime-unchanged' -Ok ($backupBefore2.Exists -and $backupAfter2.Exists -and $backupBefore2.LastWriteTicks -eq $backupAfter2.LastWriteTicks) -Actual ('beforeTicks=' + $backupBefore2.LastWriteTicks + ' afterTicks=' + $backupAfter2.LastWriteTicks)
    $backupV2 = Join-Path $cfgA 'backup\v2'
    Check -Name 'case2 no-backup-v2-created' -Ok (-not (Test-Path -LiteralPath $backupV2)) -Actual ('backupV2Exists=' + (Test-Path -LiteralPath $backupV2))

    # ------------------------------------------------------------------
    # CASE 3: rollback the old ui.ini and migrate again
    # ------------------------------------------------------------------
    Write-Log '=== CASE 3: rollback old ui.ini and re-migrate ==='
    $backupBefore3 = Get-FileSnapshot $backupUi
    $rollbackReady = $false
    if (Test-Path -LiteralPath $backupUi -PathType Leaf) {
        [IO.File]::Copy($backupUi, $uiA, $true)
        $rollbackReady = $true
    }
    Check -Name 'case3 rollback-copy-prepared' -Ok $rollbackReady -Actual ('backup=' + $backupUi + ' copied=' + $rollbackReady)
    if ($rollbackReady) {
        $rolledSchema = Get-IniValue -Path $uiA -Section 'meta' -Key 'schemaVersion'
        Check -Name 'case3 rolled-back-ui-has-no-schemaVersion' -Ok ($null -eq $rolledSchema) -Actual ('schemaVersion=' + (Format-IniValue $rolledSchema))

        $run3 = Invoke-JmApp -Name 'case3-rollback' -Environment (New-AppEnvironment -ConfigDir $cfgA -DataDir $dataA -CacheDir $cacheA) -TimeoutSec $WindowTimeoutSec -SettleMs 800
        $window3Actual = 'shown={0} handle={1} title={2} exited={3} exitCode={4}' -f $run3.WindowShown, [string]$run3.Handle, ("'" + $run3.Title + "'"), $run3.Exited, (Format-Nullable $run3.ExitCode)
        Check -Name 'case3 window-visible' -Ok $run3.WindowShown -Actual $window3Actual
        Check -Name 'case3 process-alive-after-settle' -Ok ($run3.WindowShown -and $run3.StillRunning) -Actual ('stillRunning=' + $run3.StillRunning + ' exited=' + $run3.Exited + ' exitCode=' + (Format-Nullable $run3.ExitCode))
        [void](Complete-Run -Prefix 'case3' -Run $run3)

        $schema3 = Get-IniValue -Path $uiA -Section 'meta' -Key 'schemaVersion'
        Check -Name 'case3 schemaVersion-re-migrated-2' -Ok ($schema3 -eq '2') -Actual ('schemaVersion=' + (Format-IniValue $schema3))
        $backupStillExists = Test-Path -LiteralPath $backupUi -PathType Leaf
        Check -Name 'case3 backup-v1-still-exists' -Ok $backupStillExists -Actual ('exists=' + $backupStillExists)
        $backupAfter3 = Get-FileSnapshot $backupUi
        Check -Name 'case3 backup-ui-not-overwritten' -Ok ($backupBefore3.Exists -and $backupAfter3.Exists -and $backupBefore3.Sha256 -eq $backupAfter3.Sha256) -Actual ('beforeHash=' + (Format-Nullable $backupBefore3.Sha256) + ' afterHash=' + (Format-Nullable $backupAfter3.Sha256))
        Check -Name 'case3 backup-ui-mtime-not-overwritten' -Ok ($backupBefore3.Exists -and $backupAfter3.Exists -and $backupBefore3.LastWriteTicks -eq $backupAfter3.LastWriteTicks) -Actual ('beforeTicks=' + $backupBefore3.LastWriteTicks + ' afterTicks=' + $backupAfter3.LastWriteTicks)
        $theme3 = Get-IniValue -Path $uiA -Section 'ui' -Key 'theme'
        Check -Name 'case3 ui-theme-dark_pink-after-re-migrate' -Ok ($theme3 -eq 'dark_pink') -Actual ('theme=' + (Format-IniValue $theme3))
        Check -Name 'case3 isolation-config-dir-effective' -Ok (($schema3 -eq '2') -and $backupStillExists) -Actual ('schema=' + (Format-IniValue $schema3) + ' backupV1=' + $backupStillExists)
        Check -Name 'case3 isolation-data-dir-effective' -Ok (Test-DownloadIsolationMarker -MetaPath $markerA) -Actual ('meta=' + $markerA)
    }

    # ------------------------------------------------------------------
    # CASE 4: read-only cache directory
    # ------------------------------------------------------------------
    Write-Log '=== CASE 4: read-only cache directory ==='
    $cfgB = New-CaseDir 'case4-config'
    $dataB = New-CaseDir 'case4-data'
    $cacheRO = New-CaseDir 'case4-cache-ro'
    $markerB = Add-DownloadIsolationMarker -DataDir $dataB -Tag 'case4'
    # v1 配置（无 schemaVersion）：验证只读缓存场景下隔离 cfg 内仍完成迁移（同时证明 ConfigDir 隔离生效）
    Write-AsciiFile -Path (Join-Path $cfgB 'ui.ini') -Content "[ui]`r`nthemeMode=dark`r`nfontScale=100`r`n`r`n[proxy]`r`nmode=1`r`nproxyHost=127.0.0.1`r`nproxyPort=1`r`nhttp3On=false`r`ndohOn=false`r`nenableEch=false`r`n"
    Write-AsciiFile -Path (Join-Path $cfgB 'session.ini') -Content "[session]`r`nloggedIn=false`r`n"

    $currentUser = [System.Security.Principal.WindowsIdentity]::GetCurrent().Name
    $writableBefore = Test-DirectoryWritable $cacheRO
    Write-Log ('INFO case4 cache-writable-before={0} user={1}' -f $writableBefore, $currentUser)
    if (-not $writableBefore) {
        throw ('Harness setup failed: cache dir was not writable before deny: ' + $cacheRO)
    }

    $denyCode = Invoke-Icacls -Arguments @($cacheRO, '/deny', ($currentUser + ':(W)'))
    if ($denyCode -ne 0) {
        throw ('Harness setup failed: icacls deny exit=' + $denyCode + ' dir=' + $cacheRO)
    }
    $aclEntry = [pscustomobject]@{ Path = $cacheRO; User = $currentUser }
    [void]$script:AclEntries.Add($aclEntry)

    $writableAfterDeny = Test-DirectoryWritable $cacheRO
    Check -Name 'case4 cache-write-denied-before-launch' -Ok (-not $writableAfterDeny) -Actual ('writable=' + $writableAfterDeny)
    if ($writableAfterDeny) {
        throw ('Harness setup failed: icacls deny did not take effect: ' + $cacheRO)
    }

    $run4 = $null
    try {
        $run4 = Invoke-JmApp -Name 'case4-readonly-cache' -Environment (New-AppEnvironment -ConfigDir $cfgB -DataDir $dataB -CacheDir $cacheRO) -TimeoutSec $WindowTimeoutSec -SettleMs 2000
        $window4Actual = 'shown={0} handle={1} title={2} exited={3} exitCode={4} stillRunning={5}' -f $run4.WindowShown, [string]$run4.Handle, ("'" + $run4.Title + "'"), $run4.Exited, (Format-Nullable $run4.ExitCode), $run4.StillRunning
        Check -Name 'case4 window-visible-with-readonly-cache' -Ok $run4.WindowShown -Actual $window4Actual
        Check -Name 'case4 process-alive-after-settle' -Ok ($run4.WindowShown -and $run4.StillRunning) -Actual ('stillRunning=' + $run4.StillRunning + ' exited=' + $run4.Exited + ' exitCode=' + (Format-Nullable $run4.ExitCode))
        [void](Complete-Run -Prefix 'case4' -Run $run4)
    } finally {
        $restoreCode = Invoke-Icacls -Arguments @($cacheRO, '/remove:d', $currentUser)
        if ($restoreCode -eq 0) {
            [void]$script:AclEntries.Remove($aclEntry)
        } else {
            Write-Log ('WARN case4 acl-restore-failed dir={0} exit={1}' -f $cacheRO, $restoreCode)
        }
        $cacheRemoved = Remove-DirectorySafe $cacheRO
        Write-Log ('INFO case4 cache-dir-removed={0}' -f $cacheRemoved)
    }
    $uiB = Join-Path $cfgB 'ui.ini'
    $schemaB = Get-IniValue -Path $uiB -Section 'meta' -Key 'schemaVersion'
    $backupV1B = Test-Path -LiteralPath (Join-Path $cfgB 'backup\v1\ui.ini') -PathType Leaf
    Check -Name 'case4 isolation-config-dir-effective' -Ok (($schemaB -eq '2') -and $backupV1B) -Actual ('schema=' + (Format-IniValue $schemaB) + ' backupV1=' + $backupV1B + ' cfg=' + $cfgB)
    Check -Name 'case4 isolation-data-dir-effective' -Ok (Test-DownloadIsolationMarker -MetaPath $markerB) -Actual ('meta=' + $markerB)
    $corruptB = @(Get-ChildItem -LiteralPath $cfgB -Filter '*.corrupt-*' -Force -ErrorAction SilentlyContinue).Count
    Check -Name 'case4 isolation-no-corrupt-files' -Ok ($corruptB -eq 0) -Actual ('corruptCount=' + $corruptB)

    # ------------------------------------------------------------------
    # CASE 5: corrupt ui.ini
    # ------------------------------------------------------------------
    Write-Log '=== CASE 5: corrupt ui.ini ==='
    $cfgC = New-CaseDir 'case5-config'
    $dataC = New-CaseDir 'case5-data'
    $cacheC = New-CaseDir 'case5-cache'
    $markerC = Add-DownloadIsolationMarker -DataDir $dataC -Tag 'case5'
    $uiC = Join-Path $cfgC 'ui.ini'
    $garbage = [byte[]](0x01, 0x02, 0x03, 0x04, 0x05, 0x0D, 0x0A) + [Text.Encoding]::ASCII.GetBytes('GARBAGE-NOT-AN-INI')
    $garbageB64 = [Convert]::ToBase64String($garbage)
    [IO.File]::WriteAllBytes($uiC, $garbage)
    Write-AsciiFile -Path (Join-Path $cfgC 'session.ini') -Content "[session]`r`nloggedIn=false`r`n"

    $run5 = Invoke-JmApp -Name 'case5-corrupt-ini' -Environment (New-AppEnvironment -ConfigDir $cfgC -DataDir $dataC -CacheDir $cacheC) -TimeoutSec $WindowTimeoutSec -SettleMs 1200
    $window5Actual = 'shown={0} handle={1} title={2} exited={3} exitCode={4} stillRunning={5}' -f $run5.WindowShown, [string]$run5.Handle, ("'" + $run5.Title + "'"), $run5.Exited, (Format-Nullable $run5.ExitCode), $run5.StillRunning
    Check -Name 'case5 window-visible-with-corrupt-ui' -Ok $run5.WindowShown -Actual $window5Actual
    Check -Name 'case5 process-alive-after-settle' -Ok ($run5.WindowShown -and $run5.StillRunning) -Actual ('stillRunning=' + $run5.StillRunning + ' exited=' + $run5.Exited + ' exitCode=' + (Format-Nullable $run5.ExitCode))
    [void](Complete-Run -Prefix 'case5' -Run $run5)

    $corruptFiles = @(Get-ChildItem -LiteralPath $cfgC -Filter 'ui.ini.corrupt-*' -Force -ErrorAction SilentlyContinue | Where-Object { -not $_.PSIsContainer })
    Write-Log ('INFO case5 corrupt-quarantine count={0} files={1}' -f $corruptFiles.Count, (($corruptFiles | ForEach-Object { $_.Name }) -join ','))
    Check -Name 'case5 corrupt-quarantine-exists' -Ok ($corruptFiles.Count -ge 1) -Actual ('count=' + $corruptFiles.Count + ' files=' + (($corruptFiles | ForEach-Object { $_.Name }) -join ','))
    $corruptBytesOk = $false
    if ($corruptFiles.Count -ge 1) {
        try {
            $quarantineBytes = [IO.File]::ReadAllBytes($corruptFiles[0].FullName)
            $corruptBytesOk = ($quarantineBytes.Length -eq $garbage.Length) -and ([Convert]::ToBase64String($quarantineBytes) -eq $garbageB64)
        } catch { $corruptBytesOk = $false }
    }
    Check -Name 'case5 corrupt-quarantine-bytes-equal-original' -Ok $corruptBytesOk -Actual ('bytesEqual=' + $corruptBytesOk + ' file=' + $(if ($corruptFiles.Count -ge 1) { $corruptFiles[0].Name } else { '<none>' }))

    $uiCRebuiltExists = Test-Path -LiteralPath $uiC -PathType Leaf
    $schemaC = Get-IniValue -Path $uiC -Section 'meta' -Key 'schemaVersion'
    $uiCRaw = ''
    if ($uiCRebuiltExists) { try { $uiCRaw = [IO.File]::ReadAllText($uiC, [Text.Encoding]::UTF8) } catch { $uiCRaw = '' } }
    $uiCNoGarbage = ($uiCRaw -notmatch 'GARBAGE-NOT-AN-INI') -and ($uiCRaw.Length -gt 0)
    Check -Name 'case5 ui.ini-rebuilt-schema2' -Ok ($uiCRebuiltExists -and $schemaC -eq '2' -and $uiCNoGarbage) -Actual ('exists=' + $uiCRebuiltExists + ' schemaVersion=' + (Format-IniValue $schemaC) + ' noGarbage=' + $uiCNoGarbage)

    $sessionBackup5 = Join-Path $cfgC 'backup\v1\session.ini'
    $sessionBackup5Exists = Test-Path -LiteralPath $sessionBackup5 -PathType Leaf
    Check -Name 'case5 backup-v1-session-exists' -Ok $sessionBackup5Exists -Actual ('path=' + $sessionBackup5 + ' exists=' + $sessionBackup5Exists)
    Check -Name 'case5 isolation-config-dir-effective' -Ok (($corruptFiles.Count -ge 1) -and ($schemaC -eq '2')) -Actual ('quarantine=' + $corruptFiles.Count + ' schema=' + (Format-IniValue $schemaC) + ' cfg=' + $cfgC)
    Check -Name 'case5 isolation-data-dir-effective' -Ok (Test-DownloadIsolationMarker -MetaPath $markerC) -Actual ('meta=' + $markerC)
} catch {
    $fatal = $_.Exception.Message
    Write-Log ('FATAL ' + $fatal)
    if ($null -ne $_.ScriptStackTrace) {
        Write-Log ('FATAL-STACK ' + ($_.ScriptStackTrace -replace "`r?`n", ' | '))
    }
} finally {
    Stop-AllActive
    Restore-AllAcls
    if ($null -ne $script:TempRoot) {
        $tempRemoved = Remove-DirectorySafe $script:TempRoot
        if (-not $tempRemoved) {
            $script:CleanupFailed = $true
        }
    }
}

$passCount = $script:Checks - $script:Failures
Write-Log ('SUMMARY total={0} pass={1} fail={2} artifacts={3}' -f $script:Checks, $passCount, $script:Failures, $script:ArtifactDir)
if ($null -ne $fatal) {
    Write-Log ('EXIT 2 fatal=' + $fatal)
    exit 2
}
if ($script:CleanupFailed) {
    Write-Log 'EXIT 2 cleanup-failed'
    exit 2
}
if ($script:Failures -gt 0) {
    Write-Log 'EXIT 1'
    exit 1
}
Write-Log 'EXIT 0'
exit 0