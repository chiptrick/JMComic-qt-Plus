# Desktop test suite: lifecycle + upgrade/rollback.
$ErrorActionPreference='Stop'
$here=Split-Path -Parent $PSCommandPath
$failed=@()
Write-Host "`n===== security scan ====="
& python (Join-Path $here 'test_desktop_security_scan.py')
if($LASTEXITCODE -ne 0){ $failed += "security scan (exit=$LASTEXITCODE)" }
Write-Host "`n===== comic grid layout ====="
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $here 'test_comic_grid_layout.ps1')
if($LASTEXITCODE -ne 0){ $failed += "comic grid layout (exit=$LASTEXITCODE)" }
Write-Host "`n===== startup idle (no args, no input) ====="
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $here 'test_desktop_startup_idle.ps1')
if($LASTEXITCODE -ne 0){ $failed += "startup idle (exit=$LASTEXITCODE)" }
Write-Host "`n===== startup wiring (static) ====="
& python (Join-Path $here 'test_startup_wiring.py')
if($LASTEXITCODE -ne 0){ $failed += "startup wiring (exit=$LASTEXITCODE)" }
foreach($s in @('test_desktop_lifecycle.ps1','test_desktop_upgrade.ps1')){
  Write-Host "`n===== $s ====="
  & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $here $s)
  if($LASTEXITCODE -ne 0){ $failed += "$s (exit=$LASTEXITCODE)" }
}
if($failed.Count){ Write-Host "`nFAIL: $($failed -join ', ')" -ForegroundColor Red; exit 1 }
Write-Host "`nOK: desktop suite passed" -ForegroundColor Green
exit 0