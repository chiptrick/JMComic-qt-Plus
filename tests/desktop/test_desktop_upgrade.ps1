#requires -Version 5.1
<#
.SYNOPSIS
  Windows desktop upgrade / rollback / read-only cache gate for JMComic Qt.

.DESCRIPTION
  Exercises the real jmcomic_qml.exe startup path so that main() runs
  DataMigrator::Run() with an isolated JM_UI_CONFIG / JM_DATA_DIR.

  Cases:
    1. v1 ui.ini + session.ini: launch --page home, wait for a window, stop the
       process, then assert schemaVersion=2, backup/v1/ui.ini exists, and the
       original themeMode/fontScale/recent values survived.
    2. Idempotent second startup on the same config: schema stays 2 and the
       backup/v1/ui.ini bytes, size and mtime are unchanged.
    3. Rollback: copy backup/v1/ui.ini over ui.ini, launch once, assert the app
       does not crash, migrates back to schema 2, and backup/v1 still exists.
    4. Read-only cache directory: deny (W) to the current user with icacls and
       launch with JM_CACHE_DIR pointing at it. The app must still show a window.
       ACL is restored and the directory is removed in finally.
    5. Corrupt ui.ini: write non-INI bytes, launch, assert the app does not
       crash and shows a window. DataMigrator quarantine (.corrupt-*) is printed
       when present but is not a hard assertion.

  --regress is deliberately not used here: Regression::UseIsolatedConfig()
  overrides JM_UI_CONFIG, so it cannot assert migration of this config. Window
  visibility is the gate after migration instead.

  Exit codes:
    0 = every check passed
    1 = at least one assertion failed
    2 = harness/setup failure (missing exe, ACL setup, cleanup environment)

.NOTES
  PowerShell 5.1 compatible. The script source is ASCII with a UTF-8 BOM.
  Usage:
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File tests\desktop\test_desktop_upgrade.ps1
  Optional:
    -ExePath C:\path\jmcomic_qml.exe
    -WindowTimeoutSec 10
#>

[CmdletBinding()]
param(
    [string]$ExePath = '',
    [int]$WindowTimeoutSec = 10,
    [string]$QtBin = 'C:\Qt\6.12.0\mingw_64\bin',
    [string]$MingwBin = 'C:\Qt\Tools\mingw1310_64\bin'
)

Set-StrictMode -Version 2.0
if (-not (Test-Path -LiteralPath (Join-Path $QtBin 'Qt6Core.dll'))) { Write-Host "[ENV FAIL] QtBin missing: $QtBin"; exit 2 }
$env:PATH = $QtBin + ';' + $MingwBin + ';' + $env:PATH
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

    $saved = @{}
    foreach ($k in @($Environment.Keys)) {
        $saved[$k] = [Environment]::GetEnvironmentVariable($k, 'Process')
    }

    $proc = $null
    do {
        foreach ($k in @($Environment.Keys)) {
            $v = $Environment[$k]
            if ($null -eq $v) {
                [Environment]::SetEnvironmentVariable($k, $null, 'Process')
            } else {
                [Environment]::SetEnvironmentVariable($k, [string]$v, 'Process')
            }
        }
        $proc = Start-Process -FilePath $script:Exe `
            -ArgumentList $Arguments `
            -PassThru `
            -RedirectStandardOutput $stdout `
            -RedirectStandardError $stderr `
            -WorkingDirectory (Split-Path -Parent $script:Exe)
    } while ($false)

    if ($null -eq $proc) {
        throw ('Start-Process returned null for ' + $script:Exe)
    }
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

function Stop-JmApp {
    param($Run)
    if ($null -eq $Run) { return }
    $proc = $Run.Process
    $name = $Run.Name

    $alreadyExited = $false
    try { $alreadyExited = $proc.HasExited } catch { $alreadyExited = $true }

    if (-not $alreadyExited) {
        try { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue } catch { }
    }

    $gone = $false
    try { $gone = $proc.WaitForExit(5000) } catch { $gone = $true }
    if (-not $gone) {
        Write-Log ('STOP {0} pid={1} wait-timeout, using taskkill /T /F' -f $name, $proc.Id)
        try { & taskkill.exe /PID $proc.Id /T /F 2>$null | Out-Null } catch { }
        try { $gone = $proc.WaitForExit(3000) } catch { $gone = $true }
    }

    $code = $null
    try {
        if ($proc.HasExited) { $code = $proc.ExitCode }
    } catch { }
    Write-Log ('STOPPED {0} pid={1} gone={2} exitCode={3}' -f $name, $proc.Id, $gone, (Format-Nullable $code))
    [void]$script:ActiveProcs.Remove($proc)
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
    $uiA = Join-Path $cfgA 'ui.ini'
    $sessionA = Join-Path $cfgA 'session.ini'
    $uiV1 = "[proxy]`r`nhttp3=true`r`napiLine=3`r`n`r`n[ui]`r`ntheme=dark_pink`r`n"
    Write-AsciiFile -Path $uiA -Content $uiV1
    Write-AsciiFile -Path $sessionA -Content "[session]`r`nloggedIn=false`r`n"
    $uiOriginalHash = Get-Sha256 $uiA
    Write-Log ('INFO case1 input ui={0} hash={1}' -f $uiA, $uiOriginalHash)

    $run1 = Invoke-JmApp -Name 'case1-upgrade' -Environment (New-AppEnvironment -ConfigDir $cfgA -DataDir $dataA -CacheDir $null) -TimeoutSec $WindowTimeoutSec -SettleMs 800
    $windowActual = 'shown={0} handle={1} title={2} exited={3} exitCode={4}' -f $run1.WindowShown, [string]$run1.Handle, ("'" + $run1.Title + "'"), $run1.Exited, (Format-Nullable $run1.ExitCode)
    Check -Name 'case1 window-visible' -Ok $run1.WindowShown -Actual $windowActual
    Check -Name 'case1 process-alive-after-settle' -Ok ($run1.WindowShown -and $run1.StillRunning) -Actual ('stillRunning=' + $run1.StillRunning + ' exited=' + $run1.Exited + ' exitCode=' + (Format-Nullable $run1.ExitCode))
    Stop-JmApp -Run $run1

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

    # ------------------------------------------------------------------
    # CASE 2: idempotent second startup on the same config
    # ------------------------------------------------------------------
    Write-Log '=== CASE 2: idempotent second startup ==='
    $backupBefore2 = Get-FileSnapshot $backupUi
    $run2 = Invoke-JmApp -Name 'case2-idempotent' -Environment (New-AppEnvironment -ConfigDir $cfgA -DataDir $dataA -CacheDir $null) -TimeoutSec $WindowTimeoutSec -SettleMs 800
    $window2Actual = 'shown={0} handle={1} title={2} exited={3} exitCode={4}' -f $run2.WindowShown, [string]$run2.Handle, ("'" + $run2.Title + "'"), $run2.Exited, (Format-Nullable $run2.ExitCode)
    Check -Name 'case2 window-visible' -Ok $run2.WindowShown -Actual $window2Actual
    Check -Name 'case2 process-alive-after-settle' -Ok ($run2.WindowShown -and $run2.StillRunning) -Actual ('stillRunning=' + $run2.StillRunning + ' exited=' + $run2.Exited + ' exitCode=' + (Format-Nullable $run2.ExitCode))
    Stop-JmApp -Run $run2

    $schema2 = Get-IniValue -Path $uiA -Section 'meta' -Key 'schemaVersion'
    Check -Name 'case2 schemaVersion-still-2' -Ok ($schema2 -eq '2') -Actual ('schemaVersion=' + (Format-IniValue $schema2))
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

        $run3 = Invoke-JmApp -Name 'case3-rollback' -Environment (New-AppEnvironment -ConfigDir $cfgA -DataDir $dataA -CacheDir $null) -TimeoutSec $WindowTimeoutSec -SettleMs 800
        $window3Actual = 'shown={0} handle={1} title={2} exited={3} exitCode={4}' -f $run3.WindowShown, [string]$run3.Handle, ("'" + $run3.Title + "'"), $run3.Exited, (Format-Nullable $run3.ExitCode)
        Check -Name 'case3 window-visible' -Ok $run3.WindowShown -Actual $window3Actual
        Check -Name 'case3 process-alive-after-settle' -Ok ($run3.WindowShown -and $run3.StillRunning) -Actual ('stillRunning=' + $run3.StillRunning + ' exited=' + $run3.Exited + ' exitCode=' + (Format-Nullable $run3.ExitCode))
        Stop-JmApp -Run $run3

        $schema3 = Get-IniValue -Path $uiA -Section 'meta' -Key 'schemaVersion'
        Check -Name 'case3 schemaVersion-re-migrated-2' -Ok ($schema3 -eq '2') -Actual ('schemaVersion=' + (Format-IniValue $schema3))
        $backupStillExists = Test-Path -LiteralPath $backupUi -PathType Leaf
        Check -Name 'case3 backup-v1-still-exists' -Ok $backupStillExists -Actual ('exists=' + $backupStillExists)
        $backupAfter3 = Get-FileSnapshot $backupUi
        Check -Name 'case3 backup-ui-not-overwritten' -Ok ($backupBefore3.Exists -and $backupAfter3.Exists -and $backupBefore3.Sha256 -eq $backupAfter3.Sha256) -Actual ('beforeHash=' + (Format-Nullable $backupBefore3.Sha256) + ' afterHash=' + (Format-Nullable $backupAfter3.Sha256))
        Check -Name 'case3 backup-ui-mtime-not-overwritten' -Ok ($backupBefore3.Exists -and $backupAfter3.Exists -and $backupBefore3.LastWriteTicks -eq $backupAfter3.LastWriteTicks) -Actual ('beforeTicks=' + $backupBefore3.LastWriteTicks + ' afterTicks=' + $backupAfter3.LastWriteTicks)
        $theme3 = Get-IniValue -Path $uiA -Section 'ui' -Key 'theme'
        Check -Name 'case3 ui-theme-dark_pink-after-re-migrate' -Ok ($theme3 -eq 'dark_pink') -Actual ('theme=' + (Format-IniValue $theme3))
    }

    # ------------------------------------------------------------------
    # CASE 4: read-only cache directory
    # ------------------------------------------------------------------
    Write-Log '=== CASE 4: read-only cache directory ==='
    $cfgB = New-CaseDir 'case4-config'
    $dataB = New-CaseDir 'case4-data'
    $cacheRO = New-CaseDir 'case4-cache-ro'
    Write-AsciiFile -Path (Join-Path $cfgB 'ui.ini') -Content "[meta]`r`nschemaVersion=2`r`n`r`n[ui]`r`nthemeMode=dark`r`nfontScale=100`r`n"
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
        Stop-JmApp -Run $run4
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

    # ------------------------------------------------------------------
    # CASE 5: corrupt ui.ini
    # ------------------------------------------------------------------
    Write-Log '=== CASE 5: corrupt ui.ini ==='
    $cfgC = New-CaseDir 'case5-config'
    $dataC = New-CaseDir 'case5-data'
    $uiC = Join-Path $cfgC 'ui.ini'
    $garbage = [byte[]](0x01, 0x02, 0x03, 0x04, 0x05, 0x0D, 0x0A) + [Text.Encoding]::ASCII.GetBytes('GARBAGE-NOT-AN-INI')
    [IO.File]::WriteAllBytes($uiC, $garbage)
    Write-AsciiFile -Path (Join-Path $cfgC 'session.ini') -Content "[session]`r`nloggedIn=false`r`n"

    $run5 = Invoke-JmApp -Name 'case5-corrupt-ini' -Environment (New-AppEnvironment -ConfigDir $cfgC -DataDir $dataC -CacheDir $null) -TimeoutSec $WindowTimeoutSec -SettleMs 1200
    $window5Actual = 'shown={0} handle={1} title={2} exited={3} exitCode={4} stillRunning={5}' -f $run5.WindowShown, [string]$run5.Handle, ("'" + $run5.Title + "'"), $run5.Exited, (Format-Nullable $run5.ExitCode), $run5.StillRunning
    Check -Name 'case5 window-visible-with-corrupt-ui' -Ok $run5.WindowShown -Actual $window5Actual
    Check -Name 'case5 process-alive-after-settle' -Ok ($run5.WindowShown -and $run5.StillRunning) -Actual ('stillRunning=' + $run5.StillRunning + ' exited=' + $run5.Exited + ' exitCode=' + (Format-Nullable $run5.ExitCode))
    Stop-JmApp -Run $run5

    $corruptFiles = @(Get-ChildItem -LiteralPath $cfgC -Filter 'ui.ini.corrupt-*' -Force -ErrorAction SilentlyContinue | Where-Object { -not $_.PSIsContainer })
    Write-Log ('INFO case5 corrupt-quarantine count={0} files={1}' -f $corruptFiles.Count, (($corruptFiles | ForEach-Object { $_.Name }) -join ','))
    $sessionBackup5 = Join-Path $cfgC 'backup\v1\session.ini'
    Write-Log ('INFO case5 backup-session-exists={0} path={1}' -f (Test-Path -LiteralPath $sessionBackup5), $sessionBackup5)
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