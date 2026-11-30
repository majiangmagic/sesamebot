# Logging test: file log must survive a forced kill, and every message must carry a trace id.

param(
    [int]$ListenPort = 6192,
    [int]$RunSeconds = 30
)

$ErrorActionPreference = 'Stop'
$exe = Join-Path $PSScriptRoot '..\..\build\bin\sesamebot.exe'
if (-not (Test-Path $exe)) { Write-Output 'FAIL: executable not found'; exit 1 }
if (-not $env:DEEPSEEK_API_KEY) { Write-Output 'FAIL: DEEPSEEK_API_KEY not set'; exit 1 }

$binDir = Split-Path -Parent $exe
$logPath = Join-Path $binDir 'logs\logging-test.log'
Remove-Item $logPath -ErrorAction SilentlyContinue

$env:SESAME_LISTEN_HOST = '127.0.0.1'
$env:SESAME_LISTEN_PORT = "$ListenPort"
$env:SESAME_RUN_SECONDS = "$RunSeconds"
$env:SESAME_LOG_LEVEL = 'Debug'
$env:SESAME_LOG_PATH = $logPath
$env:SESAME_STORAGE_PATH = ''
$env:SESAME_LLM_TIMEOUT_SECONDS = '5'

$process = Start-Process -FilePath $exe -WorkingDirectory $binDir -PassThru -WindowStyle Hidden
Start-Sleep -Milliseconds 900

$client = $null
$results = @()

try {
    $client = [System.Net.WebSockets.ClientWebSocket]::new()
    $client.ConnectAsync([Uri]"ws://127.0.0.1:$ListenPort/ws",
        [System.Threading.CancellationToken]::None).GetAwaiter().GetResult()

    $event = @{
        post_type    = 'message'
        message_type = 'group'
        group_id     = 1000000101
        user_id      = 1000000201
        self_id      = 1000000301
        message_id   = 777888999
        message      = @(
            @{ type = 'at'; data = @{ qq = '1000000301' } },
            @{ type = 'text'; data = @{ text = ' say hi in one word' } }
        )
        sender       = @{ user_id = 1000000201; nickname = 'tester' }
    } | ConvertTo-Json -Depth 6 -Compress

    $bytes = [System.Text.Encoding]::UTF8.GetBytes($event)
    $client.SendAsync([ArraySegment[byte]]::new($bytes),
        [System.Net.WebSockets.WebSocketMessageType]::Text, $true,
        [System.Threading.CancellationToken]::None).GetAwaiter().GetResult() | Out-Null

    # Deliberately do not answer action requests: the send will time out,
    # which is fine because we only validate log durability here.
    Start-Sleep -Seconds 9
}
finally {
    if ($null -ne $client) { try { $client.Dispose() } catch { } }

    # Force kill: this is the exact scenario where stdout buffering used to lose logs
    if (-not $process.HasExited) { try { $process.Kill() } catch { } }
    Start-Sleep -Milliseconds 400
}

if (-not (Test-Path $logPath)) {
    Write-Output 'FAIL: log file was not created'
    exit 1
}

$log = Get-Content $logPath -Raw -Encoding utf8
$size = (Get-Item $logPath).Length

$checks = @(
    @{ Name = 'log file written'; Pattern = 'runtime started' },
    @{ Name = 'trace id present'; Pattern = '\[t\d+\] wake group:1000000101' },
    @{ Name = 'agent step logged'; Pattern = 'agent' },
    @{ Name = 'store or plugin logged'; Pattern = '(plugin|store)' }
)

foreach ($check in $checks) {
    if ($log -match $check.Pattern) { $results += "PASS: $($check.Name)" }
    else { $results += "FAIL: $($check.Name) (no match for $($check.Pattern))" }
}

# The key assertion: logs written before the kill must still be on disk
if ($size -gt 500) { $results += "PASS: log survived forced kill ($size bytes)" }
else { $results += "FAIL: log too small after kill ($size bytes)" }

Write-Output '===== results ====='
$results | ForEach-Object { Write-Output $_ }
Write-Output ''
Write-Output '===== log tail ====='
($log -split "`n") | Select-Object -Last 6 | ForEach-Object { Write-Output $_.Trim() }

$failed = ($results | Where-Object { $_ -like 'FAIL*' }).Count
if ($failed -gt 0) { Write-Output "===== conclusion: $failed failed ====="; exit 1 }
Write-Output '===== conclusion: logging passed ====='
exit 0
