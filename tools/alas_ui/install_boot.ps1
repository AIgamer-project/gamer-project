chcp 65001 | Out-Null
$alas = 'D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript'
$sp   = Join-Path $alas 'toolkit\lib\site-packages'
$boot = 'D:\project\maaproject\tools\alas_ui\alas_ui_boot.py'

# 1) restore upstream module/webui from backup (stop overwriting ALAS)
$bak = Join-Path $alas 'module\webui.orig'
$dst = Join-Path $alas 'module\webui'
if (Test-Path $bak) {
    robocopy $bak $dst /MIR /NFL /NDL /NJH /NJS /NP | Out-Null
    Write-Output ("restored_upstream_rc=" + $LASTEXITCODE)
} else {
    Write-Output "no_backup_found"
}
$hit = (Select-String -Path (Join-Path $dst 'app.py') -Pattern '_api_state' | Measure-Object).Count
Write-Output ("upstream_api_state_hits=" + $hit)

# 2) deploy boot file next to our fork
Copy-Item $boot 'D:\project\maaproject\tools\alas_ui\alas_ui_boot.py' -Force
Write-Output ("boot_exists=" + (Test-Path $boot))

# 3) swap .pth to the new hook (remove old one)
Remove-Item (Join-Path $sp 'alas_api.pth') -ErrorAction SilentlyContinue
Remove-Item (Join-Path $alas 'alas_api_patch.py') -ErrorAction SilentlyContinue
$pth = Join-Path $sp 'alas_ui.pth'
Set-Content -Path $pth -Value @('D:\project\maaproject\tools\alas_ui', 'import alas_ui_boot') -Encoding ASCII
Write-Output "--- pth ---"
Get-Content $pth | ForEach-Object { Write-Output ("  " + $_) }

# 4) restart client
Get-Process -Name 'alas' -ErrorAction SilentlyContinue | ForEach-Object { Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue }
Get-CimInstance Win32_Process -Filter "Name='python.exe'" |
  Where-Object { $_.CommandLine -match 'gui\.py|api_serve\.py|multiprocessing-fork' } |
  ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
Start-Sleep -Seconds 5
Remove-Item 'D:\project\_xfer\hook_debug.log' -ErrorAction SilentlyContinue
& schtasks /run /tn "AlasLaunch" 2>&1 | Out-Null
Start-Sleep -Seconds 30
try { $r = Invoke-WebRequest -Uri 'http://127.0.0.1:22267/api/ping' -UseBasicParsing -TimeoutSec 12; Write-Output ("api=" + $r.Content) } catch { Write-Output ("api_err=" + $_.Exception.Message) }
Write-Output "--- hook log ---"
if (Test-Path 'D:\project\_xfer\hook_debug.log') { Get-Content 'D:\project\_xfer\hook_debug.log' -Tail 6 }
