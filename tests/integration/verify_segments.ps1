# 验证多段消息渲染：reply + at + text + face + json卡片 + image
param([string]$Uri = 'ws://127.0.0.1:6199/ws')

$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$ws = [System.Net.WebSockets.ClientWebSocket]::new()
$ws.ConnectAsync([Uri]$Uri, [Threading.CancellationToken]::None).Wait()
Write-Output "CONNECTED $Uri"

$script:pending = $null

function Send-Payload {
    param([string]$Payload)
    $bytes = [Text.Encoding]::UTF8.GetBytes($Payload)
    $segment = [ArraySegment[byte]]::new($bytes)
    $ws.SendAsync($segment, [System.Net.WebSockets.WebSocketMessageType]::Text, $true,
                  [Threading.CancellationToken]::None).Wait()
}

function Receive-Payload {
    param([int]$TimeoutMs = 400)
    if (-not $script:pending) {
        $buffer = New-Object byte[] 262144
        $segment = [ArraySegment[byte]]::new($buffer)
        $script:pending = @{
            Task   = $ws.ReceiveAsync($segment, [Threading.CancellationToken]::None)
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

$card = '{"app":"com.tencent.structmsg","view":"news","prompt":"【影视飓风】去了一趟纽约。","meta":{"news":{"title":"【影视飓风】去了一趟纽约。","desc":"这次我们去了纽约，拍下了这些画面","jumpUrl":"https://www.bilibili.com/video/BV1xx"}}}'

$event = @{
    post_type = 'message'
    message_type = 'group'
    sub_type = 'normal'
    message_id = 9901
    group_id = 1023401706
    user_id = 211679827
    self_id = 3225109853
    raw_message = '带各种段的消息'
    message = @(
        @{ type = 'reply'; data = @{ id = '1598462628' } }
        @{ type = 'at'; data = @{ qq = '3225109853' } }
        @{ type = 'text'; data = @{ text = ' 你看这个' } }
        @{ type = 'face'; data = @{ id = '178' } }
        @{ type = 'json'; data = @{ data = $card } }
        @{ type = 'image'; data = @{ summary = '[动画表情]'; file = 'x.gif' } }
    )
    time = 1700000000
    sender = @{ user_id = 211679827; nickname = 'AAA麻酱批发零售老麻'; card = '老麻' }
} | ConvertTo-Json -Depth 12 -Compress

Send-Payload -Payload $event
Write-Output 'SENT: 多段消息'

Start-Sleep -Seconds 8
while ($true) {
    $text = Receive-Payload -TimeoutMs 500
    if (-not $text) { break }
    try {
        $json = $text | ConvertFrom-Json
        if ($json.PSObject.Properties.Name -contains 'action') {
            $response = @{ status = 'ok'; retcode = 0; data = @{ message_id = 1 }; echo = $json.echo } |
                ConvertTo-Json -Depth 5 -Compress
            Send-Payload -Payload $response
        }
    } catch { }
}

try { $ws.CloseAsync([System.Net.WebSockets.WebSocketCloseStatus]::NormalClosure, 'done', [Threading.CancellationToken]::None).Wait(1500) } catch { }
$ws.Dispose()
