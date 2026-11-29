chcp 65001 | Out-Null
# 把加装 API 装到远端 ALAS 根目录并重启服务（幂等，可反复跑）
# 用法： powershell -File deploy_api.ps1 [-Port 22267]
param([int]$Port = 22267)
$alas   = 'D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript'
$repo   = 'D:\project\maaproject\tools\alas_api'
$exe    = Join-Path $alas 'toolkit\python.exe'

foreach ($f in @('api_addon.py', 'api_serve.py')) {
    $src = Join-Path $repo $f
    if (-not (Test-Path $src)) { Write-Output ("missing " + $src); exit 1 }
    Copy-Item $src (Join-Path $alas $f) -Force
    Write-Output ("installed " + $f)
}

$old = Get-CimInstance Win32_Process -Filter "Name='python.exe'" | Where-Object { $_.CommandLine -like '*api_serve.py*' -or $_.CommandLine -like '*gui.py*' }
if ($old) { foreach ($p in $old) { Write-Output ("stop " + $p.ProcessId); Stop-Process -Id $p.ProcessId -Force -ErrorAction SilentlyContinue } }
Start-Sleep -Seconds 3

$argmap = @{}
$argmap['CommandLine'] = ('"' + $exe + '" api_serve.py --port ' + $Port + ' --electron')
$argmap['CurrentDirectory'] = $alas
$res = Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments $argmap
Write-Output ("launch ret=" + $res.ReturnValue + " pid=" + $res.ProcessId)

Start-Sleep -Seconds 22
try {
    $r = Invoke-WebRequest -Uri ("http://127.0.0.1:$Port/api/ping") -UseBasicParsing -TimeoutSec 12
    Write-Output ("ping=" + $r.Content)
} catch { Write-Output ("ping_err=" + $_.Exception.Message) }
