# 验证续聊窗口：@ 打开窗口后，连发多条不 @ 的消息，看是否都能进模型。
param(
    [string]$Uri = 'ws://127.0.0.1:6198/ws',
    [long]$SelfId = 1000000301,
    [long]$GroupId = 1000000101,
    [long]$UserId = 1000000201
)

$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$ws = [System.Net.WebSockets.ClientWebSocket]::new()
$ws.ConnectAsync([Uri]$Uri, [Threading.CancellationToken]::None).Wait()
Write-Output "CONNECTED $Uri"

$script:pending = $null
$script:replyCount = 0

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

function Pump {
    param([int]$Seconds = 8)
    $script:replyCount = 0
    $deadline = (Get-Date).AddSeconds($Seconds)
    while ((Get-Date) -lt $deadline) {
        $text = Receive-Payload -TimeoutMs 400
        if (-not $text) { continue }
        try {
            $json = $text | ConvertFrom-Json
            if ($json.PSObject.Properties.Name -contains 'action') {
                if ($json.action -eq 'send_group_msg') { $script:replyCount++ }
                $response = @{ status = 'ok'; retcode = 0; data = @{ message_id = 777 }; echo = $json.echo } |
                    ConvertTo-Json -Depth 5 -Compress
                Send-Payload -Payload $response
            }
        } catch { }
    }
    return $script:replyCount
}

function New-Event {
    param([long]$MessageId, [string]$Text, [switch]$Mention)
    $segments = @()
    if ($Mention) {
        $segments += @{ type = 'at'; data = @{ qq = [string]$SelfId } }
    }
    $segments += @{ type = 'text'; data = @{ text = (' ' + $Text) } }

    return (@{
        post_type = 'message'; message_type = 'group'; sub_type = 'normal'
        message_id = $MessageId; group_id = $GroupId; user_id = $UserId; self_id = $SelfId
        raw_message = $Text; message = $segments; time = 1700000000
        sender = @{ user_id = $UserId; nickname = 'test' }
    } | ConvertTo-Json -Depth 10 -Compress)
}

# 先 @ 一次打开续聊窗口
Send-Payload -Payload (New-Event -MessageId 9200 -Text '在吗 聊会儿' -Mention)
$opened = Pump -Seconds 12
Write-Output "AT 打开窗口: 产生 $opened 条消息"
Write-Output ''

$texts = @('今天好累啊', '刚吃了碗面', '外面天都黑了', '你觉得怎么办', '行吧就这样')
$index = 9201
$replied = 0
foreach ($item in $texts) {
    Send-Payload -Payload (New-Event -MessageId $index -Text $item)
    $count = Pump -Seconds 9
    if ($count -gt 0) { $replied++ }
    Write-Output ("不@ [{0}] -> {1} 条" -f $item, $count)
    $index++
}

Write-Output ''
Write-Output ("统计: {0}/{1} 条不 @ 消息得到了响应" -f $replied, $texts.Count)

try { $ws.CloseAsync([System.Net.WebSockets.WebSocketCloseStatus]::NormalClosure, 'done', [Threading.CancellationToken]::None).Wait(1500) } catch { }
$ws.Dispose()
