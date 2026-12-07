# 复测表情发送：验证 file:// URI 修复后 send_meme 是否成功。
param([string]$Uri = 'ws://127.0.0.1:6198/ws')

$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$ws = [System.Net.WebSockets.ClientWebSocket]::new()
$ws.ConnectAsync([Uri]$Uri, [Threading.CancellationToken]::None).Wait()
Write-Output "CONNECTED $Uri"

$script:pending = $null
$script:images = @()
$script:failed = 0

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

$event = @{
    post_type = 'message'; message_type = 'group'; sub_type = 'normal'
    message_id = 9101; group_id = 1023401706; user_id = 2835772459; self_id = 3225109853
    raw_message = '发个表情'
    message = @(
        @{ type = 'at'; data = @{ qq = '3225109853' } },
        @{ type = 'text'; data = @{ text = ' 发个表情看看' } }
    )
    time = 1700000000
    sender = @{ user_id = 2835772459; nickname = 'test' }
} | ConvertTo-Json -Depth 10 -Compress

Send-Payload -Payload $event
Write-Output 'SENT: 发个表情看看'

$deadline = (Get-Date).AddSeconds(30)
while ((Get-Date) -lt $deadline) {
    $text = Receive-Payload -TimeoutMs 400
    if (-not $text) { continue }
    try {
        $json = $text | ConvertFrom-Json
        if ($json.PSObject.Properties.Name -contains 'action') {
            $action = [string]$json.action
            Write-Output "ACTION $action"

            if ($action -eq 'send_group_msg') {
                $preview = $json.params | ConvertTo-Json -Depth 6 -Compress
                if ($preview.Length -gt 320) { $preview = $preview.Substring(0, 320) + '...' }
                Write-Output "  $preview"
                foreach ($segment in $json.params.message) {
                    if ($segment.type -eq 'image') { $script:images += [string]$segment.data.file }
                }
            }

            $response = @{ status = 'ok'; retcode = 0; data = @{ message_id = 88888 }; echo = $json.echo } |
                ConvertTo-Json -Depth 5 -Compress
            Send-Payload -Payload $response
        }
    } catch { }
}

Write-Output ''
Write-Output '=== 发出去的图片地址 ==='
if ($script:images.Count -eq 0) {
    Write-Output '  (没有图片段)'
} else {
    foreach ($item in $script:images) { Write-Output "  $item" }
}

try { $ws.CloseAsync([System.Net.WebSockets.WebSocketCloseStatus]::NormalClosure, 'done', [Threading.CancellationToken]::None).Wait(1500) } catch { }
$ws.Dispose()
