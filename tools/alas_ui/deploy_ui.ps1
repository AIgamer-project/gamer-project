chcp 65001 | Out-Null
# 把 tools/alas_ui/webui 这套"重写过的 UI"部署回侧车（覆盖 ALAS 的 module/webui），并重启窗口。
# 幂等；备份原版到 module/webui.orig（只备份一次）。
$alas = 'D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript'
$repo = 'D:\project\maaproject\tools\alas_ui\webui'
$dst  = Join-Path $alas 'module\webui'
$bak  = Join-Path $alas 'module\webui.orig'
$exe  = Join-Path $alas 'toolkit\python.exe'

if (-not (Test-Path $bak)) {
    Copy-Item $dst $bak -Recurse -Force
    Write-Output "backup_created"
}
Copy-Item (Join-Path $repo '*') $dst -Recurse -Force
Write-Output ("deployed files=" + (Get-ChildItem $dst -File -Filter *.py | Measure-Object).Count)

Get-Process -Name 'alas' -ErrorAction SilentlyContinue | ForEach-Object { Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue }
Get-CimInstance Win32_Process -Filter "Name='python.exe'" |
  Where-Object { $_.CommandLine -match 'gui\.py|api_serve\.py|multiprocessing-fork' } |
  ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
Start-Sleep -Seconds 5
& schtasks /run /tn "AlasLaunch" 2>&1 | Out-Null
Start-Sleep -Seconds 32
try { $r = Invoke-WebRequest -Uri 'http://127.0.0.1:22267/api/ping' -UseBasicParsing -TimeoutSec 12; Write-Output ("api=" + $r.Content) } catch { Write-Output ("api_err=" + $_.Exception.Message) }
