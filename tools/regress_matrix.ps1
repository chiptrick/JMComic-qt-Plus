# 多视口离线门禁：--regress 在每个尺寸下都必须 exit 0，且满足汇总行基线。
# 覆盖 AppShell.qml:16 的 compact(width < 900) 分支——旧门禁只在 1280x800 跑过。
#
# A-06 / P1-14：只看 ExitCode 不够——regression.cpp 在全 SKIP / 0 断言时同样 exit 0。
# 这里捕获每次运行输出并解析 "PASS n / FAIL m / SKIP k" 汇总行：
#   * exit code 非 0                -> 失败；
#   * 缺少汇总行                    -> 失败；
#   * FAIL != 0 / PASS <= 0         -> 失败（全 SKIP / 0 断言不得判过）；
#   * PASS < -MinPass（默认 600）   -> 失败（防止用例被整体删空后静默变绿）。
# 基线来源：build_logs/regress_latest.log（2026-12-14 17:13）为 PASS 625 / FAIL 0 / SKIP 5；
# A-07 默认纳入 reader-sr / api-parity-ui 后断言数只会上升，故取保守下限 600，
# 可用 -MinPass 覆盖。
# 每次运行有外部超时（默认 900s，覆盖 QML 内部 600s 看门狗；P3-21），超时杀进程树并判失败。
# E-02：Qt / MinGW 路径按 参数 > 环境变量(QTDIR / QT_BIN / MINGW_BIN) > 自动探测 顺序解析；
# 找不到所需 DLL（且 exe 同目录也没有）时返回 ENV 退出码 2 并给出明确提示。
#
# 用法：
#   powershell -ExecutionPolicy Bypass -File tools\regress_matrix.ps1
#   powershell ... -File tools\regress_matrix.ps1 -Exe cpp\shell\qmlui\dist\jmcomic_qml.exe
#   powershell ... -File tools\regress_matrix.ps1 -TimeoutSec 900 -MinPass 600
#   powershell ... -File tools\regress_matrix.ps1 -CheckSuitesOnly  （只跑 A-07 套件清单校验）
param(
    [string]$Exe = "",
    [int]$TimeoutSec = 900,
    [int]$MinPass = 600,
    [string]$QTDir = "",
    [string]$QtBin = "",
    [string]$MingwBin = "",
    [switch]$CheckSuitesOnly
)
$ErrorActionPreference = "Stop"
if ($TimeoutSec -le 0) { throw "TimeoutSec must be > 0: $TimeoutSec" }
if ($MinPass -lt 1) { throw "MinPass must be >= 1（全 SKIP / 0 断言禁止判过）: $MinPass" }
$repo = Split-Path $PSScriptRoot -Parent

# ---------------------------------------------------------------- A-07 套件清单校验
# 从 Regression.qml 提取：
#   * 套件实例声明（Test*.qml -> id: suiteXxx）
#   * buildSuite(id) 分支（支持的全部 suite id）
#   * 默认流程里的字面量 buildSuite("id") 调用清单
# 要求：
#   * 默认 --regress 运行的套件集合 == buildSuite 支持的全部 id（不多不少、无重复）；
#   * cpp/shell/qmlui/qml/regress/*.qml 每个文件都被某个 buildSuite id 引用。
# 不匹配时 FAIL 并列出差异（exit 1）。
function Get-RegressSuiteManifest {
    param([string]$RepoPath)
    $regressionPath = Join-Path $RepoPath "cpp\shell\qmlui\qml\Regression.qml"
    $regressDir = Join-Path $RepoPath "cpp\shell\qmlui\qml\regress"
    $errors = @()
    if (-not (Test-Path -LiteralPath $regressionPath)) {
        return [pscustomobject]@{ Ok = $false; Errors = @("missing Regression.qml: $regressionPath"); Summary = "" }
    }
    if (-not (Test-Path -LiteralPath $regressDir)) {
        return [pscustomobject]@{ Ok = $false; Errors = @("missing qml/regress dir: $regressDir"); Summary = "" }
    }
    $qmlFileList = @(Get-ChildItem -LiteralPath $regressDir -Filter "*.qml" -File -ErrorAction SilentlyContinue | Sort-Object Name)
    $qmlFiles = @{}
    foreach ($f in $qmlFileList) { $qmlFiles[$f.BaseName] = $f.Name }

    $text = [System.IO.File]::ReadAllText($regressionPath, [System.Text.Encoding]::UTF8)
    $lines = $text -split '\r?\n'
    $codeLines = @()
    foreach ($ln in $lines) {
        if ($ln.TrimStart().StartsWith("//")) { continue }
        $codeLines += $ln
    }
    $code = $codeLines -join "`n"

    # 1) 套件实例声明：TestXxx { id: suiteXxx }
    $objToClass = @{}
    $mObj = [regex]::Matches($code, '(?m)^\s*(Test[A-Za-z0-9_]+)\s*\{\s*id\s*:\s*(suite[A-Za-z0-9_]+)\s*\}')
    foreach ($m in $mObj) {
        $cls = $m.Groups[1].Value
        $obj = $m.Groups[2].Value
        $objToClass[$obj] = $cls
    }

    # 2) buildSuite 分支：if (id === "xxx") suiteXxx.build(root)
    $suiteToObj = @{}
    $mBranch = [regex]::Matches($code, 'if\s*\(\s*id\s*===\s*"([^"]+)"\s*\)\s*(suite[A-Za-z0-9_]+)\.build\s*\(\s*root\s*\)')
    foreach ($m in $mBranch) {
        $id = $m.Groups[1].Value
        $obj = $m.Groups[2].Value
        if ($suiteToObj.ContainsKey($id)) {
            $errors += "buildSuite id duplicated: $id"
        } else {
            $suiteToObj[$id] = $obj
        }
    }

    # 3) 默认流程：字面量 buildSuite("id") 调用（gridOnly/suite 分支用的是变量 buildSuite(suite)）
    $defaultCalls = @()
    $mDefault = [regex]::Matches($code, '(?m)^\s*buildSuite\("([^"]+)"\)')
    foreach ($m in $mDefault) { $defaultCalls += $m.Groups[1].Value }
    $defaultSet = @{}
    foreach ($id in $defaultCalls) { $defaultSet[$id] = $true }

    # 4) 映射校验：每个 qml/regress 文件都被某个 buildSuite 分支引用
    $usedFiles = @{}
    foreach ($id in ($suiteToObj.Keys | Sort-Object)) {
        $obj = $suiteToObj[$id]
        if (-not $objToClass.ContainsKey($obj)) {
            $errors += "buildSuite '$id' references undeclared suite object: $obj"
            continue
        }
        $cls = $objToClass[$obj]
        if (-not $qmlFiles.ContainsKey($cls)) {
            $errors += "buildSuite '$id' maps to missing qml file: regress/$cls.qml"
        } else {
            if ($usedFiles.ContainsKey($cls)) {
                $errors += "qml file regress/$cls.qml used by multiple suite ids: $($usedFiles[$cls]), $id"
            } else {
                $usedFiles[$cls] = $id
            }
        }
    }
    $unusedFiles = @()
    foreach ($cls in ($qmlFiles.Keys | Sort-Object)) {
        if (-not $usedFiles.ContainsKey($cls)) { $unusedFiles += $qmlFiles[$cls] }
    }
    if ($unusedFiles.Count -gt 0) {
        $errors += "qml/regress files not referenced by any suite id: $($unusedFiles -join ', ')"
    }
    if ($mObj.Count -eq 0 -or $suiteToObj.Count -eq 0 -or $defaultCalls.Count -eq 0) {
        $errors += "manifest parse produced empty sets (objects=$($mObj.Count) buildSuite=$($suiteToObj.Count) default=$($defaultCalls.Count))"
    }

    # 5) 默认流程集合 == buildSuite 支持的全部 id
    $missingDefault = @()
    foreach ($id in ($suiteToObj.Keys | Sort-Object)) {
        if (-not $defaultSet.ContainsKey($id)) { $missingDefault += $id }
    }
    $extraDefault = @()
    foreach ($id in ($defaultSet.Keys | Sort-Object)) {
        if (-not $suiteToObj.ContainsKey($id)) { $extraDefault += $id }
    }
    if ($missingDefault.Count -gt 0) {
        $errors += "default --regress missing buildSuite ids: $($missingDefault -join ', ')"
    }
    if ($extraDefault.Count -gt 0) {
        $errors += "default --regress calls unknown suite ids: $($extraDefault -join ', ')"
    }
    $dupDefault = @($defaultCalls | Group-Object | Where-Object { $_.Count -gt 1 } | ForEach-Object { $_.Name })
    if ($dupDefault.Count -gt 0) {
        $errors += "default --regress calls duplicate suite ids: $($dupDefault -join ', ')"
    }

    $summary = "buildSuite={0} default={1} regressFiles={2} mappedFiles={3}" -f $suiteToObj.Count, $defaultCalls.Count, $qmlFileList.Count, $usedFiles.Count
    return [pscustomobject]@{ Ok = ($errors.Count -eq 0); Errors = $errors; Summary = $summary }
}

$manifest = Get-RegressSuiteManifest -RepoPath $repo
if (-not $manifest.Ok) {
    Write-Host ("[A-07 FAIL] 回归套件清单不一致：{0}" -f $manifest.Summary) -ForegroundColor Red
    foreach ($e in $manifest.Errors) { Write-Host ("  - {0}" -f $e) -ForegroundColor Red }
    exit 1
}
Write-Host ("[A-07] 套件清单校验通过：{0}" -f $manifest.Summary) -ForegroundColor Green
if ($CheckSuitesOnly) { exit 0 }

if ([string]::IsNullOrWhiteSpace($Exe)) {
    $Exe = Join-Path $repo "cpp\shell\qmlui\build\jmcomic_qml.exe"
}
if (-not (Test-Path -LiteralPath $Exe)) { throw "missing exe: $Exe" }
$Exe = (Resolve-Path -LiteralPath $Exe).Path
$exeDir = Split-Path -Parent $Exe

# ---------------------------------------------------------------- E-02 环境解析
function Add-DirCandidate {
    param([System.Collections.ArrayList]$List, [string]$Path)
    if ([string]::IsNullOrWhiteSpace($Path)) { return }
    $p = $Path.Trim().Trim('"')
    if (-not [System.IO.Path]::IsPathRooted($p)) { return }
    if (-not ($List -contains $p)) { [void]$List.Add($p) }
}

function Find-DllDir {
    param([System.Collections.ArrayList]$Candidates, [string]$DllName)
    foreach ($c in $Candidates) {
        if (Test-Path -LiteralPath (Join-Path $c $DllName)) { return $c }
    }
    return $null
}

# Qt6Core.dll 候选：参数 > 环境变量 > QTDIR 回退 > C:\Qt 探测
$qtCandidates = New-Object System.Collections.ArrayList
Add-DirCandidate $qtCandidates $QtBin
Add-DirCandidate $qtCandidates $env:QT_BIN
$qtRoot = if (-not [string]::IsNullOrWhiteSpace($QTDir)) { $QTDir } elseif ($env:QTDIR) { $env:QTDIR } else { "" }
if (-not [string]::IsNullOrWhiteSpace($qtRoot)) {
    $qtRoot = $qtRoot.Trim().Trim('"')
    Add-DirCandidate $qtCandidates $qtRoot
    Add-DirCandidate $qtCandidates (Join-Path $qtRoot "bin")
    if (Test-Path -LiteralPath $qtRoot) {
        # QTDIR 指向 Qt 版本根（...\6.12.0）时，kit 目录在下一层（mingw_64 / msvc* 等）
        # 只取 mingw 优先的 kit 子目录（避免把 Tools\QtCreator 等自带旧 Qt 当候选）。
        $kits = @(Get-ChildItem -LiteralPath $qtRoot -Directory -ErrorAction SilentlyContinue |
                  Where-Object { $_.Name -match '^(mingw|msvc|clang)' } |
                  Sort-Object @{ Expression = { if ($_.Name -like 'mingw*') { 0 } else { 1 } } }, Name)
        foreach ($kit in $kits) {
            Add-DirCandidate $qtCandidates (Join-Path $kit.FullName "bin")
        }
    }
}
if (Test-Path -LiteralPath "C:\Qt") {
    # 只扫描版本目录（6.12.0 等），跳过 Tools（QtCreator 自带旧 Qt 会造成 DLL 混用）。
    $verDirs = @(Get-ChildItem -LiteralPath "C:\Qt" -Directory -ErrorAction SilentlyContinue |
                 Where-Object { $_.Name -match '^\d+(\.\d+)*$' } | Sort-Object Name -Descending)
    foreach ($verDir in $verDirs) {
        $kits = @(Get-ChildItem -LiteralPath $verDir.FullName -Directory -ErrorAction SilentlyContinue |
                  Where-Object { $_.Name -match '^(mingw|msvc|clang)' } |
                  Sort-Object @{ Expression = { if ($_.Name -like 'mingw*') { 0 } else { 1 } } }, Name)
        foreach ($kit in $kits) {
            Add-DirCandidate $qtCandidates (Join-Path $kit.FullName "bin")
        }
    }
}
$foundQtBin = Find-DllDir $qtCandidates "Qt6Core.dll"
if ($foundQtBin) {
    # Start-Process 继承当前 PATH：未部署的 build 目录 exe 需要 Qt DLL。
    $env:Path = $foundQtBin + ";" + $env:Path
} elseif (-not (Test-Path -LiteralPath (Join-Path $exeDir "Qt6Core.dll"))) {
    Write-Host ("[ENV FAIL] 找不到 Qt6Core.dll：请设置 QTDIR/QT_BIN、传 -QTDir/-QtBin，或把 Qt 部署到 exe 同目录。`n" +
                "            exe={0}`n            已探测: {1}" -f $Exe, (($qtCandidates | ForEach-Object { $_ }) -join "; ")) -ForegroundColor Red
    exit 2
}

# MinGW 运行时（libstdc++-6.dll）候选：参数 > 环境变量 > 由 Qt 安装根推导 Tools\mingw* > C:\Qt\Tools 探测
$mingwCandidates = New-Object System.Collections.ArrayList
Add-DirCandidate $mingwCandidates $MingwBin
Add-DirCandidate $mingwCandidates $env:MINGW_BIN
$qtInstallRoots = New-Object System.Collections.ArrayList
if (-not [string]::IsNullOrWhiteSpace($qtRoot)) {
    $r = $qtRoot
    if ($r -match '[\\/]bin$') { $r = Split-Path -Parent $r }
    # ...\<version>\<kit> -> 上两级即 Qt 安装根（含 Tools）
    Add-DirCandidate $qtInstallRoots (Split-Path -Parent (Split-Path -Parent $r))
    Add-DirCandidate $qtInstallRoots (Split-Path -Parent $r)
}
if ($foundQtBin) {
    Add-DirCandidate $qtInstallRoots (Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $foundQtBin)))
}
if (Test-Path -LiteralPath "C:\Qt") {
    Add-DirCandidate $qtInstallRoots "C:\Qt"
}
foreach ($root in $qtInstallRoots) {
    $tools = Join-Path $root "Tools"
    if (Test-Path -LiteralPath $tools) {
        Get-ChildItem -LiteralPath $tools -Directory -ErrorAction SilentlyContinue |
            Where-Object { $_.Name -like "mingw*" } | Sort-Object Name -Descending | ForEach-Object {
                Add-DirCandidate $mingwCandidates (Join-Path $_.FullName "bin")
            }
    }
}
$foundMingwBin = Find-DllDir $mingwCandidates "libstdc++-6.dll"
if ($foundMingwBin) {
    $env:Path = $foundMingwBin + ";" + $env:Path
} elseif (-not (Test-Path -LiteralPath (Join-Path $exeDir "libstdc++-6.dll"))) {
    Write-Host ("[ENV FAIL] 找不到 libstdc++-6.dll：请设置 MINGW_BIN、传 -MingwBin，或把 MinGW 运行时部署到 exe 同目录。`n" +
                "            exe={0}`n            已探测: {1}" -f $Exe, (($mingwCandidates | ForEach-Object { $_ }) -join "; ")) -ForegroundColor Red
    exit 2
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

$summaryPattern = 'PASS\s+(\d+)\s*/\s*FAIL\s+(\d+)\s*/\s*SKIP\s+(\d+)'
$tmpRoot = Join-Path ([System.IO.Path]::GetTempPath()) ("jm_regress_matrix_" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $tmpRoot | Out-Null
$bad = @()
$runIndex = 0
try {
    foreach ($r in $runs) {
        $runIndex++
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
            $outFile = Join-Path $tmpRoot ("run{0}.out.txt" -f $runIndex)
            $errFile = Join-Path $tmpRoot ("run{0}.err.txt" -f $runIndex)
            $runArgs = @("--regress", "--size", $r.Size) + $r.Extra
            $timedOut = $false
            $code = $null
            try {
                $p = Start-Process -FilePath $Exe -ArgumentList $runArgs `
                                   -WorkingDirectory $repo -NoNewWindow -PassThru `
                                   -RedirectStandardOutput $outFile -RedirectStandardError $errFile
                # Windows PowerShell 5.1: ExitCode is null unless the handle was touched.
                $null = $p.Handle
                $exited = $p.WaitForExit($TimeoutSec * 1000)
                if (-not $exited) {
                    $timedOut = $true
                    # 超时：杀整个进程树（Qt 回归可能还有子进程），随后再兜底 Stop-Process
                    & taskkill.exe /PID $p.Id /T /F 2>$null | Out-Null
                    try {
                        if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
                    } catch { }
                    try { [void]$p.WaitForExit(5000) } catch { }
                } else {
                    $code = $p.ExitCode
                }
            } catch {
                $bad += "$($r.Label) (launch-error: $($_.Exception.Message))"
                Write-Host "  [FAIL] launch error: $($_.Exception.Message)" -ForegroundColor Red
                continue
            }
            if ($timedOut) {
                $bad += "$($r.Label) (timeout ${TimeoutSec}s)"
                Write-Host "  [FAIL] timeout after ${TimeoutSec}s（已杀进程树）" -ForegroundColor Red
                continue
            }
            $combined = ""
            if (Test-Path -LiteralPath $outFile) {
                $combined += [System.IO.File]::ReadAllText($outFile, [System.Text.Encoding]::UTF8)
            }
            if (Test-Path -LiteralPath $errFile) {
                $combined += "`n" + [System.IO.File]::ReadAllText($errFile, [System.Text.Encoding]::UTF8)
            }
            $summaryMatch = $null
            $all = [regex]::Matches($combined, $summaryPattern)
            if ($all.Count -gt 0) { $summaryMatch = $all[$all.Count - 1] }
            $reasons = @()
            if ($code -ne 0) { $reasons += "exit=$code" }
            if (-not $summaryMatch) {
                $reasons += "missing-summary-line"
            } else {
                $passN = [int]$summaryMatch.Groups[1].Value
                $failN = [int]$summaryMatch.Groups[2].Value
                $skipN = [int]$summaryMatch.Groups[3].Value
                Write-Host ("  summary: PASS {0} / FAIL {1} / SKIP {2}" -f $passN, $failN, $skipN)
                if ($failN -ne 0) {
                    $reasons += "FAIL=$failN"
                    $failLines = @(($combined -split '\r?\n') | Where-Object { $_ -match '^\s+FAIL\s' } | Select-Object -First 12)
                    if ($failLines.Count -gt 0) {
                        Write-Host "  --- failing checks ---"
                        foreach ($fl in $failLines) { Write-Host ("  " + $fl) }
                    }
                }
                if ($passN -le 0) { $reasons += "PASS=0(全SKIP/0断言)" }
                elseif ($passN -lt $MinPass) { $reasons += "PASS=$passN<$MinPass" }
            }
            if ($reasons.Count -gt 0) {
                $bad += "$($r.Label) ($($reasons -join ', '))"
                Write-Host ("  [FAIL] {0}" -f ($reasons -join ', ')) -ForegroundColor Red
                if (-not $summaryMatch) {
                    $tail = @(($combined -split '\r?\n') | Where-Object { $_.Trim() -ne '' } | Select-Object -Last 15)
                    if ($tail.Count -gt 0) {
                        Write-Host "  --- output tail ---"
                        Write-Host ($tail -join "`n")
                    }
                }
            }
        } finally {
            foreach ($n in $envNames) {
                [System.Environment]::SetEnvironmentVariable($n, $saved[$n], "Process")
            }
        }
    }
} finally {
    Remove-Item -LiteralPath $tmpRoot -Recurse -Force -ErrorAction SilentlyContinue
}
if ($bad.Count -gt 0) {
    Write-Host "FAIL: $($bad -join ', ')" -ForegroundColor Red
    exit 1
}
Write-Host "OK: $($runs.Count) 次回归（6 视口 + --no-anim + 减少动效 + 低性能档）全部 exit 0，汇总行 FAIL=0 且 PASS>=$MinPass" -ForegroundColor Green
exit 0
