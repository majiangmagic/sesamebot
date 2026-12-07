# 假协议端：连接 sesamebot 的 6199 端口，注入 OneBot 事件并响应动作请求。
# 用途：在不依赖真实 QQ 消息的情况下验证唤醒、窗口、图片解析与工具链路。
param(
    [string]$Uri = 'ws://127.0.0.1:6199/ws',
    [long]$SelfId = 3225109853,
    [long]$GroupId = 1023401706,
    [long]$UserId = 2835772459,
    [string]$ImageUrl = 'https://www.python.org/static/img/python-logo.png'
)

$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$ws = [System.Net.WebSockets.ClientWebSocket]::new()
$ws.ConnectAsync([Uri]$Uri, [Threading.CancellationToken]::None).Wait()
Write-Output "CONNECTED $Uri"

$script:actions = @()
$script:events = 0

function Send-Json {
    param([string]$Json)
    $bytes = [Text.Encoding]::UTF8.GetBytes($Json)
    $segment = [ArraySegment[byte]]::new($bytes)
    $ws.SendAsync($segment, [System.Net.WebSockets.WebSocketMessageType]::Text, $true,
                  [Threading.CancellationToken]::None).Wait()
}

# 读取一条消息，超时返回 $null。
# 注意：不能对 ReceiveAsync 用 CancellationToken 取消——那会让整个连接进入 Aborted 状态。
# 这里复用同一个 pending 接收任务，超时只是本次不取结果。
$script:pendingReceive = $null

function Receive-Json {
    param([int]$TimeoutMs = 400)

    if (-not $script:pendingReceive) {
        $buffer = New-Object byte[] 262144
        $segment = [ArraySegment[byte]]::new($buffer)
        $script:pendingReceive = @{
            Task   = $ws.ReceiveAsync($segment, [Threading.CancellationToken]::None)
            Buffer = $buffer
        }
    }

    if (-not $script:pendingReceive.Task.Wait($TimeoutMs)) {
        return $null
    }

    $result = $script:pendingReceive.Task.Result
    $buffer = $script:pendingReceive.Buffer
    $script:pendingReceive = $null

    if ($result.Count -le 0) { return $null }
    return [Text.Encoding]::UTF8.GetString($buffer, 0, $result.Count)
}

# 在指定时间内持续读，自动响应动作请求
function Pump {
    param([int]$Seconds = 3)
    $deadline = (Get-Date).AddSeconds($Seconds)
    while ((Get-Date) -lt $deadline) {
        $text = Receive-Json -TimeoutMs 400
        if (-not $text) { continue }
        $script:events++
        Write-Output "RECV $text"

        try {
            $json = $text | ConvertFrom-Json
            if ($json.PSObject.Properties.Name -contains 'action') {
                $action = [string]$json.action
                $echo = $json.echo
                $script:actions += $action

                $data = switch ($action) {
                    'get_msg' {
                        # 返回一条带图片的消息，供引用回查使用
                        @{ message_id = 9003; message = @(
                            @{ type = 'image'; data = @{ url = $ImageUrl } }
                        ) }
                    }
                    'send_group_msg' { @{ message_id = 88888 } }
                    'send_private_msg' { @{ message_id = 88889 } }
                    default { @{} }
                }
                $reply = @{ status = 'ok'; retcode = 0; data = $data; echo = $echo } |
                    ConvertTo-Json -Depth 8 -Compress
                Send-Json -Json $reply
            }
        } catch { }
    }
}

function New-GroupEvent {
    param([long]$MessageId, $Segments, [string]$RawText = '')
    $payload = @{
        post_type      = 'message'
        message_type   = 'group'
        sub_type       = 'normal'
        message_id     = $MessageId
        group_id       = $GroupId
        user_id        = $UserId
        self_id        = $SelfId
        raw_message    = $RawText
        message        = $Segments
        time           = [int][double]::Parse((Get-Date -UFormat %s))
        sender         = @{ user_id = $UserId; nickname = 'test'; card = '' }
    }
    return ($payload | ConvertTo-Json -Depth 10 -Compress)
}

# 1) @ 机器人，触发唤醒
$mentionSegments = @(
    @{ type = 'at'; data = @{ qq = [string]$SelfId } },
    @{ type = 'text'; data = @{ text = ' 在吗 看一下这个' } }
)
Send-Json -Json (New-GroupEvent -MessageId 9001 -Segments $mentionSegments -RawText '在吗 看一下这个')
Write-Output 'SENT 1: mention'
Pump -Seconds 8

# 2) 窗口内普通消息，不带 @
$plainSegments = @(@{ type = 'text'; data = @{ text = '你觉得怎么样' } })
Send-Json -Json (New-GroupEvent -MessageId 9002 -Segments $plainSegments -RawText '你觉得怎么样')
Write-Output 'SENT 2: window plain text'
Pump -Seconds 8

# 3) 带图片的消息，图片地址在 image 段里
$imageSegments = @(
    @{ type = 'image'; data = @{ url = $ImageUrl; file = 'test.png' } }
)
Send-Json -Json (New-GroupEvent -MessageId 9003 -Segments $imageSegments)
Write-Output 'SENT 3: image only'
Pump -Seconds 10

# 4) 引用上一条图片消息
$replySegments = @(
    @{ type = 'reply'; data = @{ id = '9003' } },
    @{ type = 'text'; data = @{ text = '这个是什么' } }
)
Send-Json -Json (New-GroupEvent -MessageId 9004 -Segments $replySegments -RawText '这个是什么')
Write-Output 'SENT 4: reply to image'
Pump -Seconds 12

Write-Output ''
Write-Output '=== 收到的动作汇总 ==='
if ($script:actions.Count -eq 0) {
    Write-Output '  (none)'
} else {
    $script:actions | Group-Object | ForEach-Object { "  $($_.Name) x$($_.Count)" }
}
Write-Output "总接收帧数: $($script:events)"

try { $ws.CloseAsync([System.Net.WebSockets.WebSocketCloseStatus]::NormalClosure, 'done', [Threading.CancellationToken]::None).Wait(2000) } catch { }
$ws.Dispose()
