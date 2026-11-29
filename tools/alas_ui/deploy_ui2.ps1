chcp 65001 | Out-Null
$alas = 'D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript'
$repo = 'D:\project\maaproject\tools\alas_ui\webui'
$dst  = Join-Path $alas 'module\webui'
$bak  = Join-Path $alas 'module\webui.orig'

Get-Process -Name 'alas' -ErrorAction SilentlyContinue | ForEach-Object { Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue }
Get-CimInstance Win32_Process -Filter "Name='python.exe'" |
  Where-Object { $_.CommandLine -match 'gui\.py|api_serve\.py|multiprocessing-fork' } |
  ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
Start-Sleep -Seconds 4

if (-not (Test-Path $bak)) {
    robocopy $dst $bak /E /NFL /NDL /NJH /NJS /NP | Out-Null
    Write-Output "backup_created"
}

robocopy $repo $dst /MIR /XD "__pycache__" /XF "*.pyc" /NFL /NDL /NJH /NJS /NP | Out-Null
Write-Output ("robocopy_rc=" + $LASTEXITCODE)
$hit = (Select-String -Path (Join-Path $dst 'app.py') -Pattern '_api_state' | Measure-Object).Count
Write-Output ("deployed_api_state_hits=" + $hit)

& schtasks /run /tn "AlasLaunch" 2>&1 | Out-Null
Start-Sleep -Seconds 32
try { $r = Invoke-WebRequest -Uri 'http://127.0.0.1:22267/api/ping' -UseBasicParsing -TimeoutSec 12; Write-Output ("api=" + $r.Content) } catch { Write-Output ("api_err=" + $_.Exception.Message) }
