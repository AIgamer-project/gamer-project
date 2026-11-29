chcp 65001 | Out-Null
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$py = 'D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript\toolkit\python.exe'
$mode = if ($args.Count -gt 0) { [string]$args[0] } else { 'dry' }
& $py 'D:\project\_xfer\exercise_once.py' $mode 2>&1 | Select-Object -Last 8
Write-Output ("exit=" + $LASTEXITCODE)
