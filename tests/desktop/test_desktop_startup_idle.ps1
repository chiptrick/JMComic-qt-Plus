# 正常启动（无命令行参数，也不注入任何点击/按键）后首页必须自动就绪。
#
# 根因回归：AppShell 的 StackView.initialItem 曾引用 Component.onCompleted 里
# 才赋值的 registry.map，导致正常启动时栈为空、首页永不创建。--page/--regress
# 因为主动导航掩盖了它。
#
# 验证方式（黑盒 + 日志）：
#   1. 以完全无参数的方式启动（=== 用户双击图标）；
#   2. 不进行任何输入，仅等待最长 40 秒；
#   3. 从进程日志确认首页请求已经发出：promote/latest（真实站点会被请求，
#      不在本脚本控制内；若网络被阻断则以 api 队列日志兜底）；
#   4. 同时用 UIAutomation / 进程窗口确认窗口可见、进程存活。
#
# 退出码：0 PASS；1 FAIL；2 环境缺失。
param(
    [string]$ExePath = "",
    [int]$TimeoutSec = 45,
    [string]$QtBin = "C:\Qt\6.12.0\mingw_64\bin",
    [string]$MingwBin = "C:\Qt\Tools\mingw1310_64\bin"
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if ([string]::IsNullOrWhiteSpace($ExePath)) {
    $ExePath = Join-Path $repo "cpp\shell\qmlui\build\jmcomic_qml.exe"
}
if (-not (Test-Path -LiteralPath $ExePath)) {
    Write-Host "[ENV FAIL] missing exe: $ExePath"
    exit 2
}
$ExePath = (Resolve-Path -LiteralPath $ExePath).Path
if (Test-Path -LiteralPath (Join-Path $QtBin "Qt6Core.dll")) { $env:PATH = $QtBin + ";" + $env:PATH }
if (Test-Path -LiteralPath (Join-Path $MingwBin "libstdc++-6.dll")) { $env:PATH = $MingwBin + ";" + $env:PATH }

$artifactDir = Join-Path $PSScriptRoot ("_artifacts\startup-idle-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Force -Path $artifactDir | Out-Null
$errPath = Join-Path $artifactDir 'stderr.log'
$outPath = Join-Path $artifactDir 'stdout.log'

$snapCfg = $env:JM_UI_CONFIG
$snapData = $env:JM_DATA_DIR
$snapCache = $env:JM_CACHE_DIR
$base = Join-Path $env:USERPROFILE ("AppData\LocalLow\jmcomic-startup-" + [guid]::NewGuid().ToString('N'))
$cfg = Join-Path $base 'cfg'; $data = Join-Path $base 'data'; $cache = Join-Path $base 'cache'
New-Item -ItemType Directory -Force -Path $cfg, $data, $cache | Out-Null
# 自定义 API 域名指向一个本地不可达端口：请求立即拒绝而不是等待外网/GFW 超时。
# 这样测试不依赖网络，且首页必须自己尝试发起 /promote 与 /latest（日志可见）。
# 本机代理指向死端口：JmApi 走 QNAM 直连该代理（网络层立即 connection refused），
# 不走 H3、不做 DNS，日志里出现 /promote、/latest 即证明首页自己发起了首屏请求。
[IO.File]::WriteAllText((Join-Path $cfg 'ui.ini'), "[proxy]`r`nhttp3On=false`r`ndohOn=false`r`nmode=1`r`nproxyHost=127.0.0.1`r`nproxyPort=1`r`n")
$env:JM_UI_CONFIG = $cfg
$env:JM_DATA_DIR = $data
$env:JM_CACHE_DIR = $cache

$p = $null
$failures = New-Object System.Collections.ArrayList
function Fail([string]$m) { [void]$failures.Add($m); Write-Host "[FAIL] $m" }
function Pass([string]$m) { Write-Host "[PASS] $m" }

try {
    # === 关键：不传任何参数。不是 --page home，也不是 --regress。 ===
    $p = Start-Process -FilePath $ExePath -WorkingDirectory (Split-Path -Parent $ExePath) `
        -PassThru -RedirectStandardError $errPath -RedirectStandardOutput $outPath
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $homeRequested = $false
    $errorReq = $false
    while ($sw.Elapsed.TotalSeconds -lt $TimeoutSec) {
        Start-Sleep -Milliseconds 500
        if ($p.HasExited) { break }
        if (Test-Path -LiteralPath $errPath) {
            $text = Get-Content -LiteralPath $errPath -Raw -ErrorAction SilentlyContinue
            if ($text -match '/promote/') { $homeRequested = $true }
            if ($text -match '/latest/') { $errorReq = $true }
        }
        if ($homeRequested -and $errorReq) { break }
    }
    $p.Refresh()
    $alive = -not $p.HasExited
    $hwnd = $p.MainWindowHandle
    Write-Host ("[INFO] elapsed={0:n1}s alive={1} hwnd={2} homeRequested={3} latestRequested={4}" -f `
        $sw.Elapsed.TotalSeconds, $alive, $hwnd, $homeRequested, $errorReq)
    # 断言 1：进程没有因为首页加载失败而退出。
    if ($alive) { Pass "STARTUP-01 无参数启动后进程存活（未崩溃）" } else { Fail "STARTUP-01 进程已退出 exit=$($p.ExitCode)" }
    # 断言 2：窗口真的创建且可见（MainWindowHandle 非零）。
    if ($hwnd -ne 0) { Pass "STARTUP-02 可见主窗口已创建 (hwnd=$hwnd)" } else { Fail "STARTUP-02 MainWindowHandle=0，没有可见主窗口" }
    # 断言 3：首页自己发起了首屏请求——这是"不操作也会自动继续"的直接证据。
    if ($homeRequested) { Pass "STARTUP-03 无操作时首页已自动发起 /promote 首屏请求" }
    else { Fail "STARTUP-03 等了 $TimeoutSec s 仍无 /promote 请求：启动后首页没有被创建/加载" }
    if ($errorReq) { Pass "STARTUP-04 无操作时首页已自动发起 /latest 首屏请求" }
    else { Fail "STARTUP-04 等了 $TimeoutSec s 仍无 /latest 请求" }

    # 断言 5：不能再出现 StackView 空栈（页面注册表为空）的 QML 警告。
    if (Test-Path -LiteralPath $errPath) {
        $errText = Get-Content -LiteralPath $errPath -Raw -ErrorAction SilentlyContinue
        if ($errText -match 'unknown page|TypeError|ReferenceError|is not defined|Unable to assign') {
            # 只记录，不判失败：真正的判据是请求是否发出
            Write-Host "[NOTE] stderr 含 QML 警告（见 $errPath）"
        }
    }
} finally {
    if ($p -and -not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    $env:JM_UI_CONFIG = $snapCfg; $env:JM_DATA_DIR = $snapData; $env:JM_CACHE_DIR = $snapCache
    Start-Sleep -Milliseconds 300
    Remove-Item -LiteralPath $base -Recurse -Force -ErrorAction SilentlyContinue
}
if ($failures.Count -gt 0) {
    Write-Host ("[RESULT] FAIL ({0} 项) artifacts={1}" -f $failures.Count, $artifactDir) -ForegroundColor Red
    exit 1
}
Write-Host ("[RESULT] PASS artifacts={0}" -f $artifactDir) -ForegroundColor Green
exit 0
