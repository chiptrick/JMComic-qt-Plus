$ErrorActionPreference='Stop'
# Admin-only: create an isolated 64MB VHD, fill it, run app under near-full disk.
$id=[Security.Principal.WindowsIdentity]::GetCurrent(); $pr=New-Object Security.Principal.WindowsPrincipal($id)
if(-not $pr.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)){
  Write-Host '[ENV FAIL] admin required to create/format a VHD; disk-quota scenario NOT run'; exit 2
}
$exe='C:\Users\WQ159\source\repos\JMComic-qt\cpp\shell\qmlui\build\jmcomic_qml.exe'
if(-not(Test-Path $exe)){Write-Host '[ENV FAIL] exe missing';exit 2}
$env:PATH='C:\Qt\6.12.0\mingw_64\bin;C:\Qt\Tools\mingw1310_64\bin;'+$env:PATH
$root=Join-Path $env:USERPROFILE ('AppData\LocalLow\jmcomic-disk-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force $root | Out-Null
$vhd=Join-Path $root 'disk.vhd'; $letter='X:'
$dp=Join-Path $root 'diskpart.txt'
$script="create vdisk file=`"$vhd`" maximum=64 type=fixed`nselect vdisk file=`"$vhd`"`nattach vdisk`ncreate partition primary`nformat fs=ntfs quick label=JMTEST`nassign letter=X`nexit`n"
[IO.File]::WriteAllText($dp,$script)
$proc=$null; $checks=@()
function Chk($n,$c,$a){Write-Host ("{0} | {1} | {2}" -f $(if($c){'PASS'}else{'FAIL'}),$n,$a);$script:checks+=$c}
try{
  & diskpart /s $dp | Out-Null
  Chk 'vhd mounted as X:' (Test-Path "$letter\") 'X:'
  $cfg="$letter\cfg"; $data="$letter\data"; New-Item -ItemType Directory -Force $cfg,$data | Out-Null
  # Fill based on actual free space, leaving about 6MB free.
  $free0=(Get-PSDrive X).Free
  $fillSize=[int64]$free0 - 6MB
  if($fillSize -le 0){ throw "not enough free space to size fill file: $free0" }
  & fsutil file createnew "$letter\fill.bin" $fillSize | Out-Null
  $free=(Get-PSDrive X).Free
  Chk 'disk nearly full (<8MB free)' ($free -lt 8MB) ("free=$free")
  $psi=New-Object Diagnostics.ProcessStartInfo
  $psi.FileName=$exe; $psi.Arguments='--page home'; $psi.UseShellExecute=$false
  $psi.EnvironmentVariables['JM_UI_CONFIG']=$cfg; $psi.EnvironmentVariables['JM_DATA_DIR']=$data
  $proc=[Diagnostics.Process]::Start($psi)
  $shown=$false; for($i=0;$i -lt 200;$i++){if($proc.HasExited){break};$proc.Refresh();if($proc.MainWindowHandle -ne 0){$shown=$true;break};Start-Sleep -Milliseconds 100}
  Chk 'app starts with near-full disk' $shown ("window=$shown exited=$($proc.HasExited)")
  Chk 'app alive after 2s' (-not $proc.HasExited) ("alive=$(-not $proc.HasExited)")
}finally{
  if($proc -and -not $proc.HasExited){Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue}
  $cleanup=Join-Path $root 'detach.txt'; [IO.File]::WriteAllText($cleanup,"select vdisk file=`"$vhd`"`ndetach vdisk`nexit`n")
  & diskpart /s $cleanup | Out-Null
  Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
}
if($checks -contains $false){Write-Host '[RESULT] FAIL';exit 1}
Write-Host '[RESULT] PASS'
exit 0