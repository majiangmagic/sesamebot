# OneBot handshake and event parsing integration test.
# Starts sesamebot, connects a .NET WebSocket client as the protocol side,
# then verifies handshake, event reception and field parsing from the log.

param(
    [int]$ListenPort = 6198,
    [int]$RunSeconds = 6
)

$ErrorActionPreference = 'Stop'
$exe = Join-Path $PSScriptRoot '..\..\build\bin\sesamebot.exe'
if (-not (Test-Path $exe)) {
    Write-Output "FAIL: executable not found at $exe"
    exit 1
}

$stdoutFile = Join-Path $env:TEMP 'sesame-test-stdout.log'
$stderrFile = Join-Path $env:TEMP 'sesame-test-stderr.log'
Remove-Item $stdoutFile, $stderrFile -ErrorAction SilentlyContinue

# All configuration is injected through environment variables (no hardcoding).
$env:SESAME_LISTEN_HOST = '127.0.0.1'
$env:SESAME_LISTEN_PORT = "$ListenPort"
$env:SESAME_RUN_SECONDS = "$RunSeconds"
$env:SESAME_LOG_LEVEL = 'Debug'

$process = Start-Process -FilePath $exe `
    -RedirectStandardOutput $stdoutFile `
    -RedirectStandardError $stderrFile `
    -PassThru -WindowStyle Hidden

Start-Sleep -Milliseconds 800

$results = @()
$client = $null

try {
    $client = [System.Net.WebSockets.ClientWebSocket]::new()
    $uri = [Uri]"ws://127.0.0.1:$ListenPort/ws"
    $token = [System.Threading.CancellationToken]::None
    $client.ConnectAsync($uri, $token).GetAwaiter().GetResult()
    $results += "PASS: websocket handshake, state=$($client.State)"

    $event = @{
        post_type    = 'message'
        message_type = 'group'
        group_id     = 1000000101
        user_id      = 1000000201
        message_id   = 123456789
        message      = @(
            @{ type = 'text'; data = @{ text = 'integration-test-text' } }
        )
        sender       = @{ user_id = 1000000201; nickname = 'tester' }
    } | ConvertTo-Json -Depth 6 -Compress

    $payload = [System.Text.Encoding]::UTF8.GetBytes($event)
    $segment = [ArraySegment[byte]]::new($payload)
    $client.SendAsync($segment, [System.Net.WebSockets.WebSocketMessageType]::Text, $true, $token).GetAwaiter().GetResult()
    $results += "PASS: group message event sent"

    Start-Sleep -Milliseconds 800
    $process.WaitForExit($RunSeconds * 1000 + 5000) | Out-Null
}
catch {
    $results += "FAIL: $($_.Exception.Message)"
}
finally {
    if ($null -ne $client) {
        try { $client.Dispose() } catch { }
    }
    if (-not $process.HasExited) {
        try { $process.Kill() } catch { }
    }
}

Start-Sleep -Milliseconds 300
$log = if (Test-Path $stdoutFile) { Get-Content $stdoutFile -Raw -Encoding utf8 } else { '' }

$checks = @(
    @{ Name = 'listen log'; Pattern = 'listening on 127\.0\.0\.1:' + $ListenPort },
    @{ Name = 'handshake done'; Pattern = 'handshake completed' },
    @{ Name = 'client attached'; Pattern = 'client attached' },
    @{ Name = 'text parsed'; Pattern = 'text=integration-test-text' },
    @{ Name = 'session id'; Pattern = 'group:1000000101' },
    @{ Name = 'sender number'; Pattern = 'sender=1000000201' },
    @{ Name = 'wake decision logged'; Pattern = '(skipped|wake) group:1000000101 reason=' }
)

foreach ($check in $checks) {
    if ($log -match $check.Pattern) {
        $results += "PASS: $($check.Name)"
    }
    else {
        $results += "FAIL: $($check.Name) (no match for $($check.Pattern))"
    }
}

Write-Output '===== results ====='
$results | ForEach-Object { Write-Output $_ }
Write-Output ''
Write-Output '===== sesamebot output ====='
Write-Output $log

$failed = ($results | Where-Object { $_ -like 'FAIL*' }).Count
if ($failed -gt 0) {
    Write-Output "===== conclusion: $failed item(s) failed ====="
    exit 1
}
Write-Output '===== conclusion: all checks passed ====='
exit 0
