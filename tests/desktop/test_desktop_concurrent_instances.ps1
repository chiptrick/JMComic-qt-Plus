$ErrorActionPreference='Stop'
$env:PATH='C:\Qt\6.12.0\mingw_64\bin;C:\Qt\Tools\mingw1310_64\bin;'+$env:PATH
$exe='C:\Users\WQ159\source\repos\JMComic-qt\cpp\shell\qmlui\build\jmcomic_qml.exe'
if(-not(Test-Path $exe)){Write-Host '[ENV FAIL] exe missing';exit 2}
$base=Join-Path $env:USERPROFILE ('AppData\LocalLow\jmcomic-concurrent-'+[guid]::NewGuid().ToString('N'))
$cfg=Join-Path $base 'cfg'; $data=Join-Path $base 'data'; New-Item -ItemType Directory -Force $cfg,$data | Out-Null
[IO.File]::WriteAllText((Join-Path $cfg 'ui.ini'), "[ui]`r`nthemeMode=dark`r`n")
$env:JM_UI_CONFIG=$cfg; $env:JM_DATA_DIR=$data
$procs=@()
function Wait-Win($p,$sec){for($i=0;$i -lt $sec*10;$i++){if($p.HasExited){return $false};$p.Refresh();if($p.MainWindowHandle -ne 0){return $true};Start-Sleep -Milliseconds 100};return $false}
try{
  for($i=1;$i -le 2;$i++){
    $psi=New-Object Diagnostics.ProcessStartInfo
    $psi.FileName=$exe; $psi.Arguments='--page home'; $psi.UseShellExecute=$false
    $psi.EnvironmentVariables['JM_UI_CONFIG']=$cfg; $psi.EnvironmentVariables['JM_DATA_DIR']=$data
    $p=[Diagnostics.Process]::Start($psi); $procs+=$p
    $ok=Wait-Win $p 20
    Write-Host ("{0} instance{1}: alive={2} window={3}" -f $(if($ok){'PASS'}else{'FAIL'}),$i,(-not $p.HasExited),$ok)
    if(-not $ok){exit 1}
  }
  $alive=@($procs|Where-Object{-not $_.HasExited}).Count
  Write-Host ("{0} both instances alive concurrently: {1}/2" -f $(if($alive -eq 2){'PASS'}else{'FAIL'}),$alive)
  if($alive -ne 2){exit 1}
}finally{
  foreach($p in $procs){if(-not $p.HasExited){Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue}}
  Start-Sleep -Milliseconds 500
  $corrupt=@(Get-ChildItem $cfg -Filter '*.corrupt-*' -Force -ErrorAction SilentlyContinue)
  $ui=Join-Path $cfg 'ui.ini'
  Write-Host ("{0} no corrupt config after concurrent run: {1}" -f $(if($corrupt.Count -eq 0){'PASS'}else{'FAIL'}),$corrupt.Count)
  $uiOk=(Test-Path $ui) -and ((Get-Content -LiteralPath $ui -Raw) -match 'themeMode=dark')
  Write-Host ("{0} ui.ini remains parseable with themeMode=dark: {1}" -f $(if($uiOk){'PASS'}else{'FAIL'}),$uiOk)
  if($corrupt.Count -ne 0 -or -not $uiOk){$script:Failed=$true}
  Remove-Item -LiteralPath $base -Recurse -Force -ErrorAction SilentlyContinue
}
if($script:Failed){Write-Host '[RESULT] FAIL'; exit 1}
Write-Host '[RESULT] PASS'
Write-Host '[NOTE] Product has no QLockFile/QSharedMemory; single-instance uniqueness is NOT implemented and NOT asserted. This test covers concurrent shared-config stability only.'
exit 0