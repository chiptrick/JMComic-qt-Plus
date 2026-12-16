# Disk-quota gate: fill an isolated 64MB VHD, start the app with near-full disk
# and verify it starts, keeps running and stays responsive (degraded but alive).
# Exits: 0 = PASS, 1 = FAIL, 2 = ENV (not admin / missing exe, Qt, diskpart, VHD).
param(
    [string]$Exe = '',
    [string]$QtDir = $env:QTDIR,
    [string]$DriveLetter = '',
    [int]$TimeoutMs = 20000
)
$ErrorActionPreference = 'Stop'

$id = [Security.Principal.WindowsIdentity]::GetCurrent()
$pr = New-Object Security.Principal.WindowsPrincipal($id)
if (-not $pr.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host '[ENV FAIL] admin required to create/format a VHD; disk-quota scenario NOT run'
    exit 2
}
$diskpart = Get-Command diskpart.exe -ErrorAction SilentlyContinue
if (-not $diskpart) { Write-Host '[ENV FAIL] diskpart.exe not found'; exit 2 }

$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if (-not $Exe) { $Exe = Join-Path $repo 'cpp\shell\qmlui\build\jmcomic_qml.exe' }
if (-not (Test-Path -LiteralPath $Exe)) {
    Write-Host ("[ENV FAIL] exe missing: {0} (set -Exe)" -f $Exe)
    exit 2
}

function Resolve-QtBin([string]$pref) {
    $cands = @()
    if ($pref) {
        $cands += (Join-Path $pref 'bin')
        $cands += $pref
    }
    $cands += 'C:\Qt\6.12.0\mingw_64\bin'
    foreach ($c in $cands) {
        if ($c -and (Test-Path -LiteralPath (Join-Path $c 'Qt6Core.dll'))) {
            return (Resolve-Path -LiteralPath $c).Path
        }
    }
    return ''
}
$qtBin = Resolve-QtBin $QtDir
if (-not $qtBin) {
    Write-Host '[ENV FAIL] Qt6 bin not found (set QTDIR or -QtDir)'
    exit 2
}
$env:PATH = "$qtBin;$env:PATH"
foreach ($mb in @('C:\Qt\Tools\mingw1310_64\bin')) {
    if (Test-Path -LiteralPath $mb) { $env:PATH = "$mb;$env:PATH" }
}

# Pick an unused drive letter instead of hardcoding X:.
$letter = $DriveLetter
if ($letter) {
    $letter = $letter.TrimEnd('\', ':').ToUpper()
    if ($letter.Length -ne 1 -or (Test-Path ("{0}:\" -f $letter))) {
        Write-Host ("[ENV FAIL] requested drive letter unavailable: {0}" -f $DriveLetter)
        exit 2
    }
} else {
    foreach ($c in [char[]]'ZYXWVUTSRQPONMLKJ') {
        if (-not (Test-Path ("{0}:\" -f $c))) { $letter = [string]$c; break }
    }
}
if (-not $letter) { Write-Host '[ENV FAIL] no free drive letter available'; exit 2 }

$checks = @()
function Chk([string]$n, [bool]$c, [string]$a) {
    Write-Host (("{0} | {1} | {2}" -f $(if ($c) { 'PASS' } else { 'FAIL' }), $n, $a))
    $script:checks += $c
}

$root = Join-Path $env:USERPROFILE ('AppData\LocalLow\jmcomic-disk-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force $root | Out-Null
$vhd = Join-Path $root 'disk.vhd'
$dp = Join-Path $root 'diskpart.txt'
$proc = $null
$mounted = $false
try {
    $script = "create vdisk file=`"$vhd`" maximum=64 type=fixed`nselect vdisk file=`"$vhd`"`nattach vdisk`ncreate partition primary`nformat fs=ntfs quick label=JMTEST`nassign letter=$letter`nexit`n"
    [IO.File]::WriteAllText($dp, $script)
    & diskpart /s $dp | Out-Null
    $mounted = Test-Path ("{0}:\" -f $letter)
    if (-not $mounted) {
        Write-Host ('[ENV FAIL] failed to mount VHD as {0}:' -f $letter)
        exit 2
    }
    $vol = "{0}:" -f $letter
    $cfg = Join-Path $root 'cfg'
    $data = Join-Path $vol 'data'
    $cache = Join-Path $vol 'cache'
    New-Item -ItemType Directory -Force $cfg, $data, $cache | Out-Null

    $free0 = (Get-PSDrive $letter).Free
    $fillSize = [int64]$free0 - 6MB
    if ($fillSize -le 0) { throw "not enough free space to size fill file: $free0" }
    & fsutil.exe file createnew (Join-Path $vol 'fill.bin') $fillSize | Out-Null
    $free = (Get-PSDrive $letter).Free
    Chk 'disk nearly full (<8MB free)' ($free -lt 8MB) ("free=$free")

    $psi = New-Object Diagnostics.ProcessStartInfo
    $psi.FileName = $Exe
    $psi.Arguments = '--page home'
    $psi.UseShellExecute = $false
    $psi.EnvironmentVariables['JM_UI_CONFIG'] = $cfg
    $psi.EnvironmentVariables['JM_DATA_DIR'] = $data
    $psi.EnvironmentVariables['JM_CACHE_DIR'] = $cache
    $proc = [Diagnostics.Process]::Start($psi)
    $shown = $false
    $deadline = [DateTime]::UtcNow.AddMilliseconds($TimeoutMs)
    while ([DateTime]::UtcNow -lt $deadline) {
        if ($proc.HasExited) { break }
        $proc.Refresh()
        if ($proc.MainWindowHandle -ne [IntPtr]::Zero) { $shown = $true; break }
        Start-Sleep -Milliseconds 100
    }
    Chk 'app starts with near-full disk' $shown ("window=$shown exited=$($proc.HasExited)")
    if ($shown) {
        Start-Sleep -Seconds 2
        $proc.Refresh()
        Chk 'app alive after 2s on near-full disk' (-not $proc.HasExited) ("alive=$(-not $proc.HasExited)")
        $hBefore = $proc.MainWindowHandle
        Start-Sleep -Seconds 1
        $proc.Refresh()
        Chk 'window still present after 3s (no crash/close)' ((-not $proc.HasExited) -and ($proc.MainWindowHandle -eq $hBefore) -and ($hBefore -ne [IntPtr]::Zero)) ("alive=$(-not $proc.HasExited) h=$($proc.MainWindowHandle)")
    }
} catch {
    Write-Host ("[ENV FAIL] disk-quota setup failed: {0}" -f $_.Exception.Message)
    if ($checks.Count -eq 0) { exit 2 }
} finally {
    if ($proc -and -not $proc.HasExited) { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue }
    if ($mounted) {
        $cleanup = Join-Path $root 'detach.txt'
        [IO.File]::WriteAllText($cleanup, "select vdisk file=`"$vhd`"`ndetach vdisk`nexit`n")
        & diskpart /s $cleanup | Out-Null
        Start-Sleep -Milliseconds 800
    }
    Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
}

if ($checks.Count -eq 0) { Write-Host '[ENV FAIL] no checks executed'; exit 2 }
if ($checks -contains $false) { Write-Host '[RESULT] FAIL'; exit 1 }
Write-Host '[RESULT] PASS'
exit 0
