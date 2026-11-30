# Full chain integration test: OneBot event -> LLM -> tool -> OneBot action -> response.
# The script acts as the protocol side: it sends a message event and answers action requests.

param(
    [int]$ListenPort = 6198,
    [int]$RunSeconds = 20,
    [string]$Question = 'What time is it now? Answer in one short sentence.'
)

$ErrorActionPreference = 'Stop'
$exe = Join-Path $PSScriptRoot '..\..\build\bin\sesamebot.exe'
if (-not (Test-Path $exe)) {
    Write-Output "FAIL: executable not found at $exe"
    exit 1
}
if (-not $env:DEEPSEEK_API_KEY) {
    Write-Output 'FAIL: DEEPSEEK_API_KEY is not set in this session'
    exit 1
}

$stdoutFile = Join-Path $env:TEMP 'sesame-chain-stdout.log'
Remove-Item $stdoutFile -ErrorAction SilentlyContinue

$env:SESAME_LISTEN_HOST = '127.0.0.1'
$env:SESAME_LISTEN_PORT = "$ListenPort"
$env:SESAME_RUN_SECONDS = "$RunSeconds"
$env:SESAME_LOG_LEVEL = 'Debug'

$process = Start-Process -FilePath $exe -RedirectStandardOutput $stdoutFile `
    -PassThru -WindowStyle Hidden
Start-Sleep -Milliseconds 900

$results = @()
$actionRequests = @()
$finalMessage = $null
$client = $null

try {
    $client = [System.Net.WebSockets.ClientWebSocket]::new()
    $client.ConnectAsync([Uri]"ws://127.0.0.1:$ListenPort/ws",
        [System.Threading.CancellationToken]::None).GetAwaiter().GetResult()
    $results += "PASS: connected to bot"

    $event = @{
        post_type    = 'message'
        message_type = 'group'
        group_id     = 1000000101
        user_id      = 1000000201
        self_id      = 1000000301
        message_id   = 987654321
        message      = @(
            @{ type = 'at'; data = @{ qq = '1000000301' } },
            @{ type = 'text'; data = @{ text = " $Question" } }
        )
        sender       = @{ user_id = 1000000201; nickname = 'tester' }
    } | ConvertTo-Json -Depth 6 -Compress

    $payload = [System.Text.Encoding]::UTF8.GetBytes($event)
    $client.SendAsync([ArraySegment[byte]]::new($payload),
        [System.Net.WebSockets.WebSocketMessageType]::Text, $true,
        [System.Threading.CancellationToken]::None).GetAwaiter().GetResult()
    $results += "PASS: question event sent"

    # Receive loop: answer action requests and capture the outgoing message
    $cts = [System.Threading.CancellationTokenSource]::new()
    $cts.CancelAfter(($RunSeconds - 3) * 1000)
    $token = $cts.Token

    while ($client.State -eq [System.Net.WebSockets.WebSocketState]::Open) {
        $buffer = [byte[]]::new(65536)
        try {
            $received = $client.ReceiveAsync([ArraySegment[byte]]::new($buffer), $token).GetAwaiter().GetResult()
        }
        catch {
            break
        }
        if ($received.MessageType -eq [System.Net.WebSockets.WebSocketMessageType]::Close) { break }

        $text = [System.Text.Encoding]::UTF8.GetString($buffer, 0, $received.Count)
        if (-not $text) { continue }

        $node = $text | ConvertFrom-Json
        if ($node.action) {
            $actionRequests += $node.action
            if ($node.action -eq 'send_group_msg') {
                $segments = $node.params.message
                foreach ($segment in $segments) {
                    if ($segment.type -eq 'text') { $finalMessage = $segment.data.text }
                }
            }
            $reply = @{
                status  = 'ok'
                retcode = 0
                data    = @{ message_id = 111222333 }
                echo    = $node.echo
            } | ConvertTo-Json -Depth 5 -Compress
            $replyBytes = [System.Text.Encoding]::UTF8.GetBytes($reply)
            $client.SendAsync([ArraySegment[byte]]::new($replyBytes),
                [System.Net.WebSockets.WebSocketMessageType]::Text, $true, $token).GetAwaiter().GetResult() | Out-Null
        }
    }

    $process.WaitForExit(5000) | Out-Null
}
catch {
    $results += "FAIL: $($_.Exception.Message)"
}
finally {
    if ($null -ne $client) { try { $client.Dispose() } catch { } }
    if (-not $process.HasExited) { try { $process.Kill() } catch { } }
}

Start-Sleep -Milliseconds 300
$log = if (Test-Path $stdoutFile) { Get-Content $stdoutFile -Raw -Encoding utf8 } else { '' }

if ($actionRequests -contains 'send_group_msg') {
    $results += "PASS: bot issued send_group_msg"
}
else {
    $results += "FAIL: no send_group_msg action received (actions: $($actionRequests -join ','))"
}

if ($finalMessage) {
    $results += "PASS: final message captured: $finalMessage"
}
else {
    $results += 'FAIL: could not capture outgoing text'
}

$checks = @(
    @{ Name = 'wake on mention'; Pattern = 'wake group:1000000101 reason=mention' },
    @{ Name = 'message received'; Pattern = 'text=' },
    @{ Name = 'tool executed'; Pattern = 'tool get_current_time ok=true' },
    @{ Name = 'agent finished'; Pattern = 'finished in \d+ step' },
    @{ Name = 'send ok logged'; Pattern = 'send_group_msg|sender' }
)
foreach ($check in $checks) {
    if ($log -match $check.Pattern) { $results += "PASS: $($check.Name)" }
    else { $results += "FAIL: $($check.Name) (no match for $($check.Pattern))" }
}

Write-Output '===== results ====='
$results | ForEach-Object { Write-Output $_ }
Write-Output ''
Write-Output '===== actions seen ====='
Write-Output ($actionRequests -join ', ')
Write-Output ''
Write-Output '===== bot output ====='
Write-Output $log

$failed = ($results | Where-Object { $_ -like 'FAIL*' }).Count
if ($failed -gt 0) {
    Write-Output "===== conclusion: $failed failed ====="
    exit 1
}
Write-Output '===== conclusion: full chain passed ====='
exit 0
