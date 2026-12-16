# Desktop test suite runner（A-09）。
# 顺序与规则：
#   1) security scan 先跑（最高优先级）；失败立即汇总并退出，不再拉起任何后续 GUI 用例；
#   2) 其余步骤按 tests/desktop/test_*.py / test_*.ps1 动态发现（文件存在才执行，
#      因此并行删除 test_hyperv_sleep_wake.ps1 或以后新增脚本都无需改本文件）；
#   3) 每步有超时（默认 600s，可用 -StepTimeoutSec 覆盖），超时 taskkill /T /F 杀进程树并判失败。
# 退出码：
#   0 全部步骤 PASS；
#   1 存在 FAIL / 超时 / 启动失败；
#   2 无 FAIL，但存在 ENV（exit=2：缺 exe/Qt/权限/多屏等，未真正验证，不算通过）。
param(
    [int]$StepTimeoutSec = 600,
    [string]$Python = ""
)
$ErrorActionPreference = 'Stop'
if ($StepTimeoutSec -le 0) { throw "StepTimeoutSec must be > 0: $StepTimeoutSec" }
$here = Split-Path -Parent $PSCommandPath
$failed = @()
$envSteps = @()

function Resolve-PythonExe([string]$name) {
    if ([string]::IsNullOrWhiteSpace($name)) { $name = 'python' }
    if (Test-Path -LiteralPath $name) { return (Resolve-Path -LiteralPath $name).Path }
    $cmd = Get-Command $name -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($cmd -and $cmd.Source) { return $cmd.Source }
    return $null
}
$py = Resolve-PythonExe $Python
if (-not $py) {
    Write-Host "[ENV FAIL] python not found（用 -Python 指定 python.exe）" -ForegroundColor Red
    exit 2
}
$psExe = Join-Path $PSHOME 'powershell.exe'
if (-not (Test-Path -LiteralPath $psExe)) { $psExe = 'powershell.exe' }

function Invoke-Step {
    param(
        [string]$Label,
        [string]$ScriptPath,
        [int]$TimeoutSec
    )
    Write-Host "`n===== $Label ====="
    $ext = [System.IO.Path]::GetExtension($ScriptPath).ToLowerInvariant()
    if ($ext -eq '.py') {
        $exe = $script:py
        $argStr = '"' + $ScriptPath + '"'
    } else {
        $exe = $script:psExe
        $argStr = '-NoProfile -ExecutionPolicy Bypass -File "' + $ScriptPath + '"'
    }
    $p = $null
    try {
        $p = Start-Process -FilePath $exe -ArgumentList $argStr -NoNewWindow -PassThru
        # Windows PowerShell 5.1: ExitCode stays null unless the process handle is
        # touched before the process exits.
        $null = $p.Handle
    } catch {
        Write-Host ("[FAIL] launch failed: " + $_.Exception.Message) -ForegroundColor Red
        return [pscustomobject]@{ Kind = 'FAIL'; Code = $null }
    }
    $exited = $false
    try { $exited = $p.WaitForExit($TimeoutSec * 1000) } catch { $exited = $p.HasExited }
    if (-not $exited) {
        Write-Host ("[TIMEOUT] 超过 {0}s，杀进程树: {1}" -f $TimeoutSec, $Label) -ForegroundColor Red
        & taskkill.exe /PID $p.Id /T /F 2>$null | Out-Null
        try {
            if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
        } catch { }
        try { [void]$p.WaitForExit(5000) } catch { }
        return [pscustomobject]@{ Kind = 'TIMEOUT'; Code = $null }
    }
    $code = $p.ExitCode
    if ($code -eq 0) {
        Write-Host ("[PASS] {0}" -f $Label) -ForegroundColor Green
        return [pscustomobject]@{ Kind = 'PASS'; Code = 0 }
    }
    if ($code -eq 2) {
        Write-Host ("[ENV] {0}（exit=2：环境/依赖缺失，未真正验证）" -f $Label) -ForegroundColor Yellow
        return [pscustomobject]@{ Kind = 'ENV'; Code = 2 }
    }
    Write-Host ("[FAIL] {0}（exit={1}）" -f $Label, $code) -ForegroundColor Red
    return [pscustomobject]@{ Kind = 'FAIL'; Code = $code }
}

# ---- 1. security scan：硬门禁，失败立即停，不再拉起整套 GUI ----
$scan = Join-Path $here 'test_desktop_security_scan.py'
if (-not (Test-Path -LiteralPath $scan)) {
    Write-Host "[FAIL] security scan script missing: $scan" -ForegroundColor Red
    exit 1
}
$r = Invoke-Step -Label 'security scan' -ScriptPath $scan -TimeoutSec $StepTimeoutSec
if ($r.Kind -ne 'PASS') {
    $failed += ("security scan (" + $r.Kind.ToLowerInvariant() + ")")
    Write-Host "`nFAIL: $($failed -join ', ')" -ForegroundColor Red
    Write-Host "后续桌面 GUI 步骤已全部跳过：security scan 未通过时不得继续拉起整套 GUI。" -ForegroundColor Red
    exit 1
}

# ---- 2. 动态发现其余 test_*.py / test_*.ps1（按文件名排序，缺失文件自然不会出现）----
$steps = @(Get-ChildItem -LiteralPath $here -File |
    Where-Object { $_.Name -like 'test_*.py' -or $_.Name -like 'test_*.ps1' } |
    Where-Object { $_.Name -ne 'test_desktop_security_scan.py' } |
    Sort-Object Name)
Write-Host ("`n发现 {0} 个桌面测试步骤（每步超时 {1}s）" -f $steps.Count, $StepTimeoutSec)
foreach ($s in $steps) {
    $res = Invoke-Step -Label $s.Name -ScriptPath $s.FullName -TimeoutSec $StepTimeoutSec
    if ($res.Kind -eq 'FAIL') {
        $failed += ("{0} (exit={1})" -f $s.Name, $res.Code)
    } elseif ($res.Kind -eq 'TIMEOUT') {
        $failed += ("{0} (timeout {1}s)" -f $s.Name, $StepTimeoutSec)
    } elseif ($res.Kind -eq 'ENV') {
        $envSteps += ("{0} (exit=2)" -f $s.Name)
    }
}
if ($envSteps.Count -gt 0) {
    Write-Host ("`nENV/SKIP（环境不足，未验证）: " + ($envSteps -join ', ')) -ForegroundColor Yellow
}
if ($failed.Count -gt 0) {
    Write-Host "`nFAIL: $($failed -join ', ')" -ForegroundColor Red
    exit 1
}
if ($envSteps.Count -gt 0) {
    Write-Host "`nINCOMPLETE: $($envSteps.Count) 个步骤因环境不足未执行通过（exit 2，不算通过）" -ForegroundColor Yellow
    exit 2
}
Write-Host "`nOK: desktop suite passed" -ForegroundColor Green
exit 0
