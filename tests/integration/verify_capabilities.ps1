# 验证角色卡人设、表情包插件与记忆插件是否真正生效。
# 做法：连接协议端口注入消息，收集机器人发出的动作与内容，再检查插件落盘数据。
param(
    [string]$Uri = 'ws://127.0.0.1:6198/ws',
    [long]$SelfId = 1000000301,
    [long]$GroupId = 1000000101,
    [long]$UserId = 1000000201,
    [string]$MemoryFile = 'data\memory\memory.jsonl'
)

$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$ws = [System.Net.WebSockets.ClientWebSocket]::new()
$ws.ConnectAsync([Uri]$Uri, [Threading.CancellationToken]::None).Wait()
Write-Output "CONNECTED $Uri"

$script:actions = @()
$script:replies = @()
$script:pending = $null

function Send-Json {
    param([string]$Json)
    $bytes = [Text.Encoding]::UTF8.GetBytes($Json)
    $segment = [ArraySegment[byte]]::new($bytes)
    $ws.SendAsync($segment, [System.Net.WebSockets.WebSocketMessageType]::Text, $true,
                  [Threading.CancellationToken]::None).Wait()
}

function Receive-Json {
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
    $deadline = (Get-Date).AddSeconds($Seconds)
    while ((Get-Date) -lt $deadline) {
        $text = Receive-Json -TimeoutMs 400
        if (-not $text) { continue }
        try {
            $json = $text | ConvertFrom-Json
            if ($json.PSObject.Properties.Name -contains 'action') {
                $action = [string]$json.action
                $script:actions += $action

                # 记录发送出去的内容，稍后检查语气与图片
                if ($action -eq 'send_group_msg' -and $json.params.message) {
                    foreach ($segment in $json.params.message) {
                        if ($segment.type -eq 'text') {
                            $script:replies += [string]$segment.data.text
                        } elseif ($segment.type -eq 'image') {
                            $script:replies += "[图片段]"
                        } elseif ($segment.type -eq 'record') {
                            $script:replies += "[语音段]"
                        }
                    }
                }

                $data = switch ($action) {
                    'get_msg' { @{ message_id = 1; message = @() } }
                    'send_group_msg' { @{ message_id = 77777 } }
                    default { @{} }
                }
                $reply = @{ status = 'ok'; retcode = 0; data = $data; echo = $json.echo } |
                    ConvertTo-Json -Depth 8 -Compress
                Send-Json -Json $reply
            }
        } catch { }
    }
}

function New-Event {
    param([long]$MessageId, $Segments, [string]$Raw = '')
    return (@{
        post_type = 'message'; message_type = 'group'; sub_type = 'normal'
        message_id = $MessageId; group_id = $GroupId; user_id = $UserId
        self_id = $SelfId; raw_message = $Raw; message = $Segments
        time = [int][double]::Parse((Get-Date -UFormat %s))
        sender = @{ user_id = $UserId; nickname = 'test'; card = '' }
    } | ConvertTo-Json -Depth 10 -Compress)
}

function At-Text {
    param([string]$Text)
    return @(
        @{ type = 'at'; data = @{ qq = [string]$SelfId } },
        @{ type = 'text'; data = @{ text = ' ' + $Text } }
    )
}

$at = @{ type = 'at'; data = @{ qq = [string]$SelfId } }

# 1) 人设：让它自我介绍，观察语气是否符合角色卡
$script:replies = @()
Send-Json -Json (New-Event -MessageId 7001 -Segments (At-Text '你介绍一下你自己') -Raw '你介绍一下你自己')
Write-Output 'SENT 1: persona check'
Pump -Seconds 10
Write-Output "REPLY1: $($script:replies -join ' | ')"

# 2) 表情包：明确要求发表情
$script:replies = @()
Send-Json -Json (New-Event -MessageId 7002 -Segments (At-Text '发个表情包') -Raw '发个表情包')
Write-Output 'SENT 2: meme check'
Pump -Seconds 12
Write-Output "REPLY2: $($script:replies -join ' | ')"

# 3) 记忆写入
$script:replies = @()
Send-Json -Json (New-Event -MessageId 7003 -Segments (At-Text '记住 示例群友甲最爱吃辣 无辣不欢') -Raw '记住 示例群友甲最爱吃辣')
Write-Output 'SENT 3: memory write'
Pump -Seconds 12
Write-Output "REPLY3: $($script:replies -join ' | ')"

# 4) 记忆读取
$script:replies = @()
Send-Json -Json (New-Event -MessageId 7004 -Segments (At-Text '我最爱吃什么') -Raw '我最爱吃什么')
Write-Output 'SENT 4: memory recall'
Pump -Seconds 14
Write-Output "REPLY4: $($script:replies -join ' | ')"

Write-Output ''
Write-Output '=== 动作汇总 ==='
$script:actions | Group-Object | ForEach-Object { "  $($_.Name) x$($_.Count)" }

Write-Output ''
Write-Output '=== 记忆落盘检查 ==='
if (Test-Path $MemoryFile) {
    $lines = Get-Content $MemoryFile -Encoding utf8
    "  条目数: $($lines.Count)"
    foreach ($line in $lines) {
        try {
            $item = $line | ConvertFrom-Json
            "  - $($item.text)"
        } catch { }
    }
} else {
    "  文件不存在: $MemoryFile"
}

try { $ws.CloseAsync([System.Net.WebSockets.WebSocketCloseStatus]::NormalClosure, 'done', [Threading.CancellationToken]::None).Wait(2000) } catch { }
$ws.Dispose()
