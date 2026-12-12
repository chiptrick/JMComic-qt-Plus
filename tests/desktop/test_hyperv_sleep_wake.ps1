param(
    [Parameter(Mandatory=$true)][string]$VMName,
    [int]$TimeoutSec = 90,
    [switch]$SkipHeartbeat
)
$ErrorActionPreference='Stop'
$VMName = $VMName.Trim().Trim('<').Trim('>').Trim('"')
$id=[Security.Principal.WindowsIdentity]::GetCurrent(); $pr=New-Object Security.Principal.WindowsPrincipal($id)
if(-not $pr.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)){
    Write-Host '[ENV FAIL] Hyper-V operations require an elevated PowerShell session.'; exit 2
}
Import-Module Hyper-V -ErrorAction Stop
$vm=Get-VM -Name $VMName -ErrorAction Stop
Write-Host ("INFO | vm={0} state={1}" -f $vm.Name,$vm.State)
if($vm.State -ne 'Running'){
    Write-Host ("SKIP | VM must already be Running (current={0}); this script will not start/stop user VMs." -f $vm.State); exit 0
}
function Wait-VmState([string]$want,[int]$sec){
    $deadline=(Get-Date).AddSeconds($sec)
    while((Get-Date) -lt $deadline){
        $v=Get-VM -Name $VMName
        if($v.State -eq $want){ return $v }
        Start-Sleep -Milliseconds 500
    }
    return (Get-VM -Name $VMName)
}
$hb=Get-VMIntegrationService -VMName $VMName -Name 'Heartbeat' -ErrorAction SilentlyContinue
$heartbeatOk = ($hb -and $hb.PrimaryStatusDescription -eq 'OK')
if(-not $heartbeatOk){
    if(-not $SkipHeartbeat){
        Write-Host ("SKIP | heartbeat not OK (status={0}); rerun with -SkipHeartbeat to test only Hyper-V state transitions" -f $(if($hb){$hb.PrimaryStatusDescription}else{'missing'})); exit 0
    }
    Write-Host ("WARN | heartbeat not OK (status={0}); guest-level readiness NOT verified" -f $(if($hb){$hb.PrimaryStatusDescription}else{'missing'}))
}
$t0=Get-Date
Write-Host 'STEP | Suspend-VM (save state; Hyper-V sleep/wake analogue)'
Suspend-VM -Name $VMName
$saved=Wait-VmState 'Saved' $TimeoutSec
$suspendSec=[math]::Round(((Get-Date)-$t0).TotalSeconds,1)
$okSaved=($saved.State -eq 'Saved')
Write-Host ("{0} | VM reached Saved | state={1} elapsed={2}s" -f $(if($okSaved){'PASS'}else{'FAIL'}),$saved.State,$suspendSec)
$t1=Get-Date
Resume-VM -Name $VMName
$running=Wait-VmState 'Running' $TimeoutSec
$resumeSec=[math]::Round(((Get-Date)-$t1).TotalSeconds,1)
$okRun=($running.State -eq 'Running')
Write-Host ("{0} | VM resumed to Running | state={1} elapsed={2}s" -f $(if($okRun){'PASS'}else{'FAIL'}),$running.State,$resumeSec)
$hb2=$null
for($i=0;$i -lt 60;$i++){
    $hb2=Get-VMIntegrationService -VMName $VMName -Name 'Heartbeat' -ErrorAction SilentlyContinue
    if($hb2 -and $hb2.PrimaryStatusDescription -eq 'OK'){ break }
    Start-Sleep -Seconds 1
}
$okHb=($hb2 -and $hb2.PrimaryStatusDescription -eq 'OK')
if($heartbeatOk){
    Write-Host ("{0} | heartbeat OK after resume | status={1}" -f $(if($okHb){'PASS'}else{'FAIL'}),$(if($hb2){$hb2.PrimaryStatusDescription}else{'missing'}))
} else {
    Write-Host 'SKIP | heartbeat after resume | guest integration services unavailable'
    $okHb=$true
}
if($okSaved -and $okRun -and $okHb){ Write-Host '[RESULT] PASS (Hyper-V state only)'; exit 0 }
Write-Host '[RESULT] FAIL'; exit 1