# 多视口离线门禁：--regress 在每个尺寸下都必须 exit 0。
# 覆盖 AppShell.qml:16 的 compact(width < 900) 分支——旧门禁只在 1280x800 跑过。
# 用法：
#   powershell -ExecutionPolicy Bypass -File tools\regress_matrix.ps1
#   powershell ... -File tools\regress_matrix.ps1 -Exe cpp\shell\qmlui\dist\jmcomic_qml.exe
param(
    [string]$Exe = ""
)
$ErrorActionPreference = "Stop"
$repo = Split-Path $PSScriptRoot -Parent
if ([string]::IsNullOrWhiteSpace($Exe)) {
    $Exe = Join-Path $repo "cpp\shell\qmlui\build\jmcomic_qml.exe"
}
if (-not (Test-Path -LiteralPath $Exe)) { throw "missing exe: $Exe" }
$Exe = (Resolve-Path -LiteralPath $Exe).Path
# Start-Process 继承当前 PATH：未部署的 build 目录 exe 需要 Qt / MinGW 的 DLL。
$qtBin = if ($env:QTDIR) { Join-Path $env:QTDIR "bin" } else { "C:\Qt\6.12.0\mingw_64\bin" }
if (Test-Path -LiteralPath (Join-Path $qtBin "Qt6Core.dll")) {
    $env:Path = $qtBin + ";" + $env:Path
}
$mingwBin = "C:\Qt\Tools\mingw1310_64\bin"
if (Test-Path -LiteralPath (Join-Path $mingwBin "libstdc++-6.dll")) {
    $env:Path = $mingwBin + ";" + $env:Path
}

# 360x640 / 400x800 / 899x700 走 compact；900x700 是断点临界；后两个是桌面基线。
$sizes = @("360x640", "400x800", "899x700", "900x700", "1280x800", "1920x1080")
$runs = @()
foreach ($s in $sizes) {
    $runs += [pscustomobject]@{
        Label = $s
        Size = $s
        Extra = @()
        Env = @{}
    }
}
# 动效两种关闭路径必须和默认模式同样 PASS（V-01 / V-02 验收）。
$runs += [pscustomobject]@{
    Label = "1280x800 --no-anim"
    Size = "1280x800"
    Extra = @("--no-anim")
    Env = @{}
}
$runs += [pscustomobject]@{
    Label = "1280x800 JM_REDUCED_MOTION=1"
    Size = "1280x800"
    Extra = @()
    Env = @{ JM_REDUCED_MOTION = "1" }
}
$runs += [pscustomobject]@{
    Label = "1280x800 JM_LOW_PERF=1"
    Size = "1280x800"
    Extra = @()
    Env = @{ JM_LOW_PERF = "1" }
}

$bad = @()
foreach ($r in $runs) {
    Write-Host "== --regress --size $($r.Size) $($r.Label) =="
    $envNames = @("JM_REDUCED_MOTION", "JM_LOW_PERF")
    $saved = @{}
    foreach ($n in $envNames) {
        $saved[$n] = [System.Environment]::GetEnvironmentVariable($n, "Process")
        if ($r.Env.ContainsKey($n)) {
            [System.Environment]::SetEnvironmentVariable($n, $r.Env[$n], "Process")
        } else {
            [System.Environment]::SetEnvironmentVariable($n, $null, "Process")
        }
    }
    try {
        $runArgs = @("--regress", "--size", $r.Size) + $r.Extra
        $p = Start-Process -FilePath $Exe -ArgumentList $runArgs `
                           -WorkingDirectory $repo -NoNewWindow -PassThru -Wait
        if ($p.ExitCode -ne 0) { $bad += "$($r.Label) (exit=$($p.ExitCode))" }
    } finally {
        foreach ($n in $envNames) {
            [System.Environment]::SetEnvironmentVariable($n, $saved[$n], "Process")
        }
    }
}
if ($bad.Count -gt 0) {
    Write-Host "FAIL: $($bad -join ', ')" -ForegroundColor Red
    exit 1
}
Write-Host "OK: $($runs.Count) 次回归（6 视口 + --no-anim + 减少动效 + 低性能档）全部 exit 0" -ForegroundColor Green
exit 0
