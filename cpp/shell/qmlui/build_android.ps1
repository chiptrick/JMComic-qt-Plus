# QML page layer - Android one-shot build (x86_64 emulator / arm64-v8a device)
#
# Same pipeline as the old widget UI: qt-cmake -> ninja -> androiddeployqt -> gradle,
# then 16 KB realignment + signing + verification gates.
#
# Keep this file ASCII-only: Windows PowerShell 5.1 reads BOM-less UTF-8 as ANSI.
#
[CmdletBinding()]
param(
    [ValidateSet('x86_64', 'arm64-v8a')] [string]$Abi = 'x86_64',
    [string]$QtRoot = 'C:\Qt\6.12.0',
    [string]$Sdk = '',
    [string]$Ndk = '',
    [string]$ApiLevel = 'android-34',
    [string]$DepsRoot = 'C:\Users\WQ159\jmcomic-build\deps',
    [string]$VersionName = '1.01',
    [switch]$WithQuic,
    [switch]$NoQuic,
    [switch]$SkipSign,
    [switch]$WithZipAlign,
    [switch]$NoModels,
    [string]$QnnLibs = '',
    [switch]$Clean
)

$ErrorActionPreference = 'Continue'
function Step($m) { Write-Host "==> $m" -ForegroundColor Cyan }
function Fail($m) { Write-Host "[fail] $m" -ForegroundColor Red; exit 1 }

Add-Type -AssemblyName System.IO.Compression -ErrorAction SilentlyContinue
Add-Type -AssemblyName System.IO.Compression.FileSystem -ErrorAction SilentlyContinue
$Latin1 = [System.Text.Encoding]::GetEncoding(28591)

function Read-ApkEntryText([System.IO.Compression.ZipArchive]$Zip, [string]$Pattern) {
    $e = $Zip.Entries | Where-Object { $_.FullName -like $Pattern } | Select-Object -First 1
    if (-not $e) { return $null }
    $s = $e.Open()
    $ms = New-Object System.IO.MemoryStream
    try { $s.CopyTo($ms) } finally { $s.Dispose() }
    return $Latin1.GetString($ms.ToArray())
}

function Find-Ascii([string]$Hay, [string]$Needle) {
    if (-not $Hay) { return $false }
    return $Hay.IndexOf($Needle, [System.StringComparison]::Ordinal) -ge 0
}

function Find-Utf16([string]$Hay, [string]$Needle) {
    if (-not $Hay) { return $false }
    $w = $Latin1.GetString([System.Text.Encoding]::Unicode.GetBytes($Needle))
    return $Hay.IndexOf($w, [System.StringComparison]::Ordinal) -ge 0
}

$UiDir = $PSScriptRoot
$Repo = (Resolve-Path (Join-Path $UiDir '..\..\..')).Path
$Dist = Join-Path $Repo 'cpp\dist'
$Build = Join-Path $UiDir ("build-android-" + $Abi)
$QtAndroid = Join-Path $QtRoot ("android_" + ($Abi -replace '-', '_'))
$QtHost = Join-Path $QtRoot 'mingw_64'
$QtCmake = Join-Path $QtAndroid 'bin\qt-cmake.bat'
$Ninja = Join-Path (Split-Path $QtRoot -Parent) 'Tools\Ninja\ninja.exe'
$TlsPlugin = Join-Path $QtAndroid ("plugins\tls\libplugins_tls_qopensslbackend_" + $Abi + ".so")

if (-not $Sdk) {
    $Sdk = $env:ANDROID_HOME
    if (-not $Sdk) { $Sdk = $env:ANDROID_SDK_ROOT }
    if (-not $Sdk) { $Sdk = Join-Path $env:LOCALAPPDATA 'Android\Sdk' }
}
if (-not $Ndk) {
    $NdkCandidates = Get-ChildItem (Join-Path $Sdk 'ndk') -Directory -ErrorAction SilentlyContinue |
        Sort-Object Name -Descending
    if ($NdkCandidates.Count -gt 0) { $Ndk = $NdkCandidates[0].FullName }
}

foreach ($p in @($QtCmake, $TlsPlugin, (Join-Path $QtHost 'bin\androiddeployqt.exe'),
                 (Join-Path $Ndk 'ndk-build.cmd'), (Join-Path $Sdk "platforms\$ApiLevel"))) {
    if (-not (Test-Path $p)) { Fail "missing prerequisite: $p" }
}
if (-not (Test-Path $Ninja)) { $Ninja = (Get-Command ninja -ErrorAction SilentlyContinue).Source }
if (-not $Ninja) { Fail 'ninja not found' }

if (-not $env:JAVA_HOME) {
    $jbr = 'C:\Program Files\Android\Android Studio\jbr'
    if (Test-Path (Join-Path $jbr 'bin\java.exe')) { $env:JAVA_HOME = $jbr }
}
if (-not $env:JAVA_HOME) { Fail 'JAVA_HOME not set and Android Studio JBR not found' }

$SslSrc = Join-Path $DepsRoot "openssl\$Abi"
foreach ($f in @('libssl.so', 'libcrypto.so')) {
    if (-not (Test-Path (Join-Path $SslSrc $f))) { Fail "missing $SslSrc\$f" }
}

$OrtSrc = Join-Path $DepsRoot "libs\$Abi\libonnxruntime.so"
if (-not (Test-Path $OrtSrc)) { Fail "missing $OrtSrc (onnxruntime for $Abi)" }

$QnnFiles = @()
if ($QnnLibs) {
    if ($Abi -ne 'arm64-v8a') { Fail '-QnnLibs is arm64-v8a only' }
    foreach ($n in @('libsr_qnn_proc.so', 'libsr_qnn.so', 'libQnnHtp.so', 'libQnnSystem.so', 'libQnnHtpPrepare.so')) {
        $f = Join-Path $QnnLibs $n
        if (-not (Test-Path $f)) { Fail "missing QNN payload file: $f" }
        $QnnFiles += $f
    }
    $stub = Get-ChildItem $QnnLibs -Filter 'libQnnHtpV*Stub.so' -File -ErrorAction SilentlyContinue |
        Select-Object -First 1
    $skel = Get-ChildItem $QnnLibs -Filter 'libQnnHtpV*Skel.so' -File -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if (-not $stub) { Fail 'no libQnnHtpV*Stub.so' }
    if (-not $skel) { Fail 'no libQnnHtpV*Skel.so' }
    $QnnFiles += $stub.FullName
    $QnnFiles += $skel.FullName
    Write-Host ("QNN payload: " + (($QnnFiles | ForEach-Object { Split-Path $_ -Leaf }) -join ', ')) -ForegroundColor Green
}

$Ossl4 = Join-Path $DepsRoot "openssl41-android\$Abi"
$QuicDeps = Join-Path $DepsRoot "quic-android\$Abi"
$QuicFiles = @(
    (Join-Path $Ossl4 'lib\libssl.so'),
    (Join-Path $Ossl4 'lib\libcrypto.so'),
    (Join-Path $Ossl4 'include\openssl\ssl.h'),
    (Join-Path $QuicDeps 'lib\libngtcp2.a'),
    (Join-Path $QuicDeps 'lib\libngtcp2_crypto_ossl.a'),
    (Join-Path $QuicDeps 'lib\libnghttp3.a'))
$QuicDepsReady = $true
foreach ($p in $QuicFiles) { if (-not (Test-Path $p)) { $QuicDepsReady = $false } }

if ($WithQuic -and $NoQuic) { Fail '-WithQuic and -NoQuic are mutually exclusive' }
if ($NoQuic) {
    $UseQuic = $false
    Write-Host 'QUIC/ECH: OFF (-NoQuic)' -ForegroundColor Yellow
} elseif ($WithQuic) {
    if (-not $QuicDepsReady) { Fail 'QUIC dependency missing' }
    $UseQuic = $true
} elseif ($QuicDepsReady) {
    $UseQuic = $true
    Write-Host "QUIC/ECH: ON (auto-detected deps)" -ForegroundColor Green
} else {
    $UseQuic = $false
    Write-Host 'QUIC/ECH: OFF (per-ABI deps not found)' -ForegroundColor Yellow
}

Step "ABI=$Abi Qt=$QtAndroid NDK=$Ndk JAVA_HOME=$env:JAVA_HOME"
if ($Clean -and (Test-Path $Build)) { Remove-Item $Build -Recurse -Force }

$AssetModels = Join-Path $Build 'android-build\assets\sr_models'
if ($NoModels -and (Test-Path $AssetModels)) {
    Remove-Item $AssetModels -Recurse -Force
    Write-Host 'NoModels: removed stale assets/sr_models' -ForegroundColor Yellow
}
$SrStamp = Join-Path $Build 'sr_models.stamp'
if ($NoModels -and (Test-Path $SrStamp)) {
    Remove-Item $SrStamp -Force
    Write-Host 'NoModels: dropped sr_models.stamp' -ForegroundColor Yellow
}

$Stage = Join-Path $Build 'staging'
New-Item -ItemType Directory -Force -Path $Stage | Out-Null
Copy-Item (Join-Path $SslSrc 'libssl.so') (Join-Path $Stage 'libssl_3.so') -Force
Copy-Item (Join-Path $SslSrc 'libcrypto.so') (Join-Path $Stage 'libcrypto_3.so') -Force
if (-not $UseQuic) {
    Copy-Item (Join-Path $SslSrc 'libssl.so') (Join-Path $Stage 'libssl.so') -Force
    Copy-Item (Join-Path $SslSrc 'libcrypto.so') (Join-Path $Stage 'libcrypto.so') -Force
}

$ExtraList = @(
    (Join-Path $Stage 'libssl_3.so'),
    (Join-Path $Stage 'libcrypto_3.so'),
    $TlsPlugin
)
if (-not $UseQuic) {
    $ExtraList += (Join-Path $Stage 'libssl.so')
    $ExtraList += (Join-Path $Stage 'libcrypto.so')
} else {
    $ExtraList += (Join-Path $Ossl4 'lib\libssl.so')
    $ExtraList += (Join-Path $Ossl4 'lib\libcrypto.so')
}
$Extra = $ExtraList -join ';'

Step 'configure'
$CaSrc = @('C:\Program Files\Git\mingw64\etc\ssl\certs\ca-bundle.crt',
           'C:\Program Files\Git\mingw64\ssl\certs\ca-bundle.crt') |
    Where-Object { Test-Path $_ } | Select-Object -First 1
if ($CaSrc) {
    New-Item -ItemType Directory -Force -Path (Join-Path $Build 'generated') | Out-Null
    Copy-Item $CaSrc (Join-Path $Build 'generated\cacert.pem') -Force
    Write-Host "CA bundle: $CaSrc"
} else {
    Write-Host 'CA bundle not found - QUIC/HTTP3 will fail certificate verify' -ForegroundColor Yellow
}

& $QtCmake -S $UiDir -B $Build -G Ninja `
    "-DCMAKE_MAKE_PROGRAM=$Ninja" `
    "-DANDROID_ABI=$Abi" `
    "-DANDROID_PLATFORM=$ApiLevel" `
    "-DANDROID_SDK_ROOT=$Sdk" `
    "-DANDROID_NDK_ROOT=$Ndk" `
    '-DCMAKE_BUILD_TYPE=Release' `
    "-DQT_HOST_PATH=$QtHost" `
    "-DUI_ANDROID_EXTRA_LIBS=$Extra" `
    "-DJM_ORT_ANDROID_DIR=$(Join-Path $DepsRoot "libs\$Abi")" `
    "-DJM_BUNDLE_SR_MODELS=$([int](-not $NoModels))" `
    "-DJM_WITH_QUIC=$([int]$UseQuic)" `
    "-DJM_QUIC_ROOT=$QuicDeps" `
    "-DJM_OPENSSL41_ROOT=$Ossl4"
if ($LASTEXITCODE -ne 0) { Fail "configure failed ($LASTEXITCODE)" }

Step 'build + package (ninja -> androiddeployqt -> gradle)'
$RunTag = Get-Date -Format 'yyyyMMdd-HHmmss'
$Log = Join-Path $Build ("build-" + $RunTag + ".log")
$UnsignedProbe = Join-Path $Build 'android-build\build\outputs\apk\release\android-build-release-unsigned.apk'
Remove-Item $UnsignedProbe -ErrorAction SilentlyContinue
$NinjaStart = Get-Date
& cmd /c "`"$Ninja`" -C `"$Build`" > `"$Log`" 2>&1"
if ($LASTEXITCODE -ne 0) {
    $NinjaExit = $LASTEXITCODE
    $fresh = (Test-Path $UnsignedProbe) -and ((Get-Item $UnsignedProbe).LastWriteTime -gt $NinjaStart)
    if (-not $fresh) {
        Get-Content $Log -Tail 25 | Out-Host
        Fail "build failed (see $Log), ninja exit $NinjaExit"
    }
    Write-Host "ninja exit $NinjaExit but a fresh APK appeared - continuing" -ForegroundColor Yellow
}
if (-not (Test-Path $UnsignedProbe)) { Fail "no unsigned APK after the build: $UnsignedProbe" }
Get-Content $Log -Tail 4 | Out-Host

# --- QNN payload: repackage with extractNativeLibs=true ----------------------
# androiddeployqt rewrites android-build/gradle.properties on every deploy (it
# always writes legacyPackaging=false), and AGP 9 ignores a manifest-level
# android:extractNativeLibs. The QNN child process exec()s
# nativeLibraryDir/libsr_qnn_proc.so, so the libs must be extracted by the
# installer. Flip the flag after the deploy and re-run release packaging.
if ($QnnFiles.Count -gt 0) {
    Step 'repackage with extractNativeLibs=true (QNN payload)'
    $GbDir = Join-Path $Build 'android-build'
    $Gp = Join-Path $GbDir 'gradle.properties'
    if (-not (Test-Path $Gp)) { Fail "no gradle.properties at $Gp" }
    if (-not (Test-Path (Join-Path $GbDir 'gradlew.bat'))) { Fail 'no gradlew.bat under android-build' }
    $gpText = [System.IO.File]::ReadAllText($Gp)
    if ($gpText -match '(?m)^legacyPackaging=false') {
        $gpText = $gpText -replace '(?m)^legacyPackaging=false', 'legacyPackaging=true'
    } elseif ($gpText -notmatch '(?m)^legacyPackaging=true') {
        $gpText = $gpText.TrimEnd() + "`nlegacyPackaging=true`n"
    }
    [System.IO.File]::WriteAllText($Gp, $gpText)
    $GwLog = Join-Path $Build ("gradle-" + $RunTag + ".log")
    Push-Location $GbDir
    try {
        & cmd /c "gradlew.bat --console=plain assembleRelease > `"$GwLog`" 2>&1"
    } finally {
        Pop-Location
    }
    if ($LASTEXITCODE -ne 0) {
        Get-Content $GwLog -Tail 30 | Out-Host
        Fail 'gradle assembleRelease failed (extractNativeLibs pass)'
    }
    Get-Content $GwLog -Tail 3 | Out-Host
}

$Unsigned = $UnsignedProbe
if (-not (Test-Path $Unsigned)) { Fail "no APK produced: $Unsigned" }

New-Item -ItemType Directory -Force -Path $Dist | Out-Null
$OutApk = Join-Path $Dist ("JMComic-Qt-" + $VersionName + "-" + $Abi +
                            $(if ($NoModels) { "-nomodels" } else { "" }) +
                            $(if ($QnnFiles.Count -gt 0) { "-qnn" } else { "" }) + ".apk")

if ($SkipSign) {
    Copy-Item $Unsigned $OutApk -Force
} else {
    $Bt = Get-ChildItem (Join-Path $Sdk 'build-tools') -Directory |
        Where-Object {
            (Test-Path (Join-Path $_.FullName 'zipalign.exe')) -and
            (Test-Path (Join-Path $_.FullName 'apksigner.bat'))
        } |
        Sort-Object { try { [version]$_.Name } catch { [version]'0.0.0' } } -Descending |
        Select-Object -First 1
    if (-not $Bt) { Fail 'no usable build-tools (zipalign/apksigner) found' }
    $ApkSigner = Join-Path $Bt.FullName 'apksigner.bat'

    # Signing stability: the committed dev keystore keeps debug builds from
    # different machines installable over each other.
    $Ks = Join-Path $UiDir 'keys\jm-dev.keystore'
    if (-not (Test-Path $Ks)) { $Ks = Join-Path (Join-Path $UiDir '..\ui\keys') 'jm-dev.keystore' }
    if (-not (Test-Path $Ks)) { Fail "committed dev keystore not found: $Ks" }

    if ($WithZipAlign) {
        $ZipAlign = Join-Path $Bt.FullName 'zipalign.exe'
        $Aligned = Join-Path $Build 'aligned.apk'
        & $ZipAlign -f -P 16 4 $Unsigned $Aligned
        if ($LASTEXITCODE -ne 0) { Fail 'zipalign failed' }
        & $ZipAlign -c -P 16 4 $Aligned
        if ($LASTEXITCODE -ne 0) { Fail 'zipalign check failed (not 16 KB aligned)' }
        $signInput = $Aligned
    } else {
        $Aligned = Join-Path $Build 'aligned16k.apk'
        $RepackArgs = @((Join-Path $Repo 'cpp\tools\apk_repack.py'),
                        '--base', $Unsigned, '--out', $Aligned)
        foreach ($q in $QnnFiles) {
            $RepackArgs += @('--add-so', ($q + ':lib/' + $Abi + '/' + (Split-Path $q -Leaf)))
        }
        python @RepackArgs
        if ($LASTEXITCODE -ne 0) { Fail '16 KB realign (apk_repack.py) failed' }
        $signInput = $Aligned
    }

    $SignLog = Join-Path $Build 'apksigner.log'
    # Pass arguments as an array (splatting): calling a .bat directly with
    # backtick continuation plus a pipeline reorders the arguments and
    # apksigner then reports 'Unexpected parameter(s) after input APK'.
    $signArgs = @('sign',
                  '--ks', $Ks,
                  '--ks-pass', 'pass:android',
                  '--ks-key-alias', 'jmdev',
                  '--key-pass', 'pass:android',
                  '--alignment-preserved', 'true',
                  '--out', $OutApk,
                  $signInput)
    & $ApkSigner @signArgs 2>&1 | Tee-Object -FilePath $SignLog | Out-Host
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path $OutApk)) {
        Get-Content $SignLog -Tail 12 | Out-Host
        Fail "apksigner failed (exit $LASTEXITCODE)"
    }
}

$sizeMb = [math]::Round((Get-Item $OutApk).Length / 1MB, 1)
Step "APK: $OutApk ($sizeMb MB)"

Step 'verify 16 KB page alignment (ELF p_align + zip offset)'
$env:ANDROID_SDK_ROOT = $Sdk
python (Join-Path $Repo 'cpp\tools\check_ui_apk_16kb.py') $OutApk
if ($LASTEXITCODE -ne 0) { Fail '16 KB page alignment gate failed' }

Step 'verify ECH/HTTP3 inside the APK'
$hasEch = $false
$hasQuicTls = $false
$hasH3Backend = $false
$zip = [System.IO.Compression.ZipFile]::OpenRead($OutApk)
try {
    $libDir = 'lib/' + $Abi + '/'
    $sslText = Read-ApkEntryText $zip ($libDir + 'libssl.so')
    $uiText = Read-ApkEntryText $zip ($libDir + 'libjmcomic_qml*.so')
    if (-not $sslText -or -not $uiText) {
        Fail "APK verification: expected native libs under $libDir were not found"
    }
    $hasEch = Find-Ascii $sslText 'SSL_set1_ech_config_list'
    $hasQuicTls = Find-Ascii $sslText 'SSL_set_quic_tls_cbs'
    $hasH3Backend = Find-Utf16 $uiText 'ngtcp2 %1 / nghttp3 %2 / %3'
} finally {
    $zip.Dispose()
}

if ($hasEch) { Write-Host '  ok    libssl.so exports SSL_set1_ech_config_list' -ForegroundColor Green }
else         { Write-Host '  MISS  libssl.so has no ECH export' -ForegroundColor Red }
if ($hasQuicTls) { Write-Host '  ok    libssl.so exports SSL_set_quic_tls_cbs' -ForegroundColor Green }
else             { Write-Host '  MISS  libssl.so has no QUIC-TLS callback API' -ForegroundColor Red }
if ($hasH3Backend) { Write-Host '  ok    app library contains the ngtcp2/nghttp3 backend' -ForegroundColor Green }
else              { Write-Host '  MISS  app library was built with the QUIC stub' -ForegroundColor Red }

if ($UseQuic -and (-not ($hasEch -and $hasQuicTls -and $hasH3Backend))) {
    Fail 'QUIC/ECH verification failed: this APK would report ech=0 / http3=0.'
}

Step 'verify super-resolution runtime + models inside the APK'
$hasOrt = $false
$modelCount = 0
$zip = [System.IO.Compression.ZipFile]::OpenRead($OutApk)
try {
    $libDir = 'lib/' + $Abi + '/'
    $hasOrt = ($zip.Entries | Where-Object { $_.FullName -eq ($libDir + 'libonnxruntime.so') }).Count -gt 0
    $modelCount = ($zip.Entries | Where-Object { $_.FullName -like 'assets/sr_models/*.onnx' }).Count
} finally {
    $zip.Dispose()
}
if ($hasOrt) { Write-Host "  ok    $libDir/libonnxruntime.so present" -ForegroundColor Green }
else         { Write-Host "  MISS  $libDir/libonnxruntime.so" -ForegroundColor Red }
if ($modelCount -gt 0) { Write-Host "  ok    $modelCount models under assets/sr_models" -ForegroundColor Green }
elseif ($NoModels)     { Write-Host '  ok    no models bundled (-NoModels)' -ForegroundColor Green }
else                   { Write-Host '  MISS  assets/sr_models is empty' -ForegroundColor Red }

if (-not $hasOrt) { Fail 'SR verification failed: the APK has no libonnxruntime.so' }
if ((-not $NoModels) -and ($modelCount -lt 20)) {
    Fail "SR verification failed: models=$modelCount (need >=20)"
}

if ($QnnFiles.Count -gt 0) {
    Step 'verify QNN payload is packaged and extractNativeLibs is enabled'
    $qnnOk = $false
    $zip = [System.IO.Compression.ZipFile]::OpenRead($OutApk)
    try {
        $libDir = 'lib/' + $Abi + '/'
        $hasProc = ($zip.Entries | Where-Object { $_.FullName -eq ($libDir + 'libsr_qnn_proc.so') }).Count -gt 0
        $hasStub = ($zip.Entries | Where-Object { $_.FullName -like ($libDir + 'libQnnHtpV*Stub.so') }).Count -gt 0
        $qnnOk = $hasProc -and $hasStub
    } finally {
        $zip.Dispose()
    }
    if (-not $qnnOk) { Fail 'QNN verification failed: libsr_qnn_proc.so / QnnHtp Stub not in APK' }
    $gpCheck = Join-Path $Build 'android-build\gradle.properties'
    if (-not (Test-Path $gpCheck)) { Fail "missing $gpCheck" }
    $gpText2 = [System.IO.File]::ReadAllText($gpCheck)
    if ($gpText2 -notmatch '(?m)^legacyPackaging=true') {
        Fail 'QNN verification failed: legacyPackaging is not true (extractNativeLibs would stay false)'
    }
    Write-Host "  ok    QNN payload present and legacyPackaging=true (extractNativeLibs)" -ForegroundColor Green
}

Write-Host '[ok] all gates passed' -ForegroundColor Green
