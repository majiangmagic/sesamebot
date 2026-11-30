# 验证引用反查：先发一条消息，再发引用它的消息 @ 机器人
param([string]$Uri = 'ws://127.0.0.1:6199/ws')

$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$ws = [System.Net.WebSockets.ClientWebSocket]::new()
$ws.ConnectAsync([Uri]$Uri, [Threading.CancellationToken]::None).Wait()
Write-Output "CONNECTED"

$script:pending = $null

function Send-Payload {
    param([string]$Payload)
    $bytes = [Text.Encoding]::UTF8.GetBytes($Payload)
    $ws.SendAsync([ArraySegment[byte]]::new($bytes), [System.Net.WebSockets.WebSocketMessageType]::Text,
                  $true, [Threading.CancellationToken]::None).Wait()
}

function Receive-Payload {
    param([int]$TimeoutMs = 400)
    if (-not $script:pending) {
        $buffer = New-Object byte[] 262144
        $script:pending = @{
            Task   = $ws.ReceiveAsync([ArraySegment[byte]]::new($buffer), [Threading.CancellationToken]::None)
            Buffer = $buffer
        }
    }
    if (-not $script:pending.Task.Wait($TimeoutMs)) { return $null }
    $result = $script:pending.Task.Result
    $buffer = $script:pending.Buffer
    $script:pending = $null
    if ($result.Count -le 0) { return $null }
    return [Text.Encoding]::UTF8.GetString($buffer, 0, $result.Count)
}

$now = [int][double]::Parse((Get-Date -UFormat %s))

# 第一条：示例群友丙说「30 差不多了」，稍后会被引用
$event1 = @{
    post_type = 'message'; message_type = 'group'; sub_type = 'normal'
    message_id = 9901; group_id = 1000000101; user_id = 1000000202; self_id = 1000000301
    raw_message = '30 差不多了'
    message = @(@{ type = 'text'; data = @{ text = '30 差不多了' } })
    time = $now
    sender = @{ user_id = 1000000202; nickname = '示例群友丙'; card = '示例群友丙' }
} | ConvertTo-Json -Depth 10 -Compress

Send-Payload -Payload $event1
Start-Sleep -Seconds 2

# 第二条：示例群友乙引用示例群友丙那条并 @ 机器人（立即进入应答循环，不能让 get_msg 超时）
$event2 = @{
    post_type = 'message'; message_type = 'group'; sub_type = 'normal'
    message_id = 9902; group_id = 1000000101; user_id = 1000000203; self_id = 1000000301
    raw_message = '那就 30'
    message = @(
        @{ type = 'reply'; data = @{ id = '9901' } }
        @{ type = 'at'; data = @{ qq = '1000000301' } }
        @{ type = 'text'; data = @{ text = ' 那就 30，你改一下' } }
    )
    time = ($now + 40)
    sender = @{ user_id = 1000000203; nickname = '示例群友乙'; card = '示例群友乙' }
} | ConvertTo-Json -Depth 10 -Compress

Send-Payload -Payload $event2
Write-Output "SENT 两条，开始应答 action"

$deadline = (Get-Date).AddSeconds(30)
while ((Get-Date) -lt $deadline) {
    $text = Receive-Payload -TimeoutMs 500
    if (-not $text) { continue }
    try {
        $json = $text | ConvertFrom-Json
        if ($json.PSObject.Properties.Name -contains 'action') {
            if ($json.action -eq 'get_msg') {
                $data = @{
                    message_id = 9901; user_id = 1000000202; time = $now
                    message = @(@{ type = 'text'; data = @{ text = '30 差不多了' } })
                    sender = @{ user_id = 1000000202; nickname = '示例群友丙'; card = '示例群友丙' }
                }
                $reply = @{ status = 'ok'; retcode = 0; data = $data; echo = $json.echo } |
                    ConvertTo-Json -Depth 10 -Compress
                Write-Output "REPLY get_msg(9901)"
            } else {
                $reply = @{ status = 'ok'; retcode = 0; data = @{ message_id = 1 }; echo = $json.echo } |
                    ConvertTo-Json -Depth 5 -Compress
            }
            Send-Payload -Payload $reply
        }
    } catch { }
}

try { $ws.CloseAsync([System.Net.WebSockets.WebSocketCloseStatus]::NormalClosure, 'done', [Threading.CancellationToken]::None).Wait(1200) } catch { }
$ws.Dispose()
Write-Output "DONE"
