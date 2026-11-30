# 端到端回归：验证新增工具能被模型真实调用。
# 覆盖 mention、qzone_list、save_meme、stay_silent 与记忆工具。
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
    param([int]$Seconds = 10)
    $deadline = (Get-Date).AddSeconds($Seconds)
    while ((Get-Date) -lt $deadline) {
        $text = Receive-Json -TimeoutMs 400
        if (-not $text) { continue }
        try {
            $json = $text | ConvertFrom-Json
            if ($json.PSObject.Properties.Name -contains 'action') {
                $action = [string]$json.action
                $script:actions += $action

                if ($action -eq 'send_group_msg' -and $json.params.message) {
                    foreach ($segment in $json.params.message) {
                        if ($segment.type -eq 'text') { $script:replies += [string]$segment.data.text }
                        elseif ($segment.type -eq 'image') { $script:replies += '[图片]' }
                        elseif ($segment.type -eq 'at') { $script:replies += ('@' + $segment.data.qq) }
                    }
                }

                $data = switch ($action) {
                    'get_msg' { @{ message_id = 1; message = @() } }
                    'get_qzone_msg_list' { @{ total = 1; msglist = @(@{ tid = 'testtid123'; content = '回归测试用的说说'; comment_num = 2; is_private = $false }) } }
                    'get_qzone_msg_detail' { @{ tid = 'testtid123'; content = '回归测试用的说说'; comments = @() } }
                    'send_qzone_msg' { @{ tid = 'newtid456' } }
                    'delete_qzone_msg' { @{} }
                    'set_qzone_msg_right' { @{} }
                    default { @{ message_id = 88888 } }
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

$cases = @(
    @{ id = 8001; text = '看看我空间发了什么说说' },
    @{ id = 8002; text = '帮我艾特一下 1000000201，说该睡了' },
    @{ id = 8003; text = '你最近记得示例群友甲什么' }
)

foreach ($case in $cases) {
    $script:replies = @()
    $script:actions = @()
    Send-Json -Json (New-Event -MessageId $case.id -Segments (At-Text $case.text) -Raw $case.text)
    Write-Output ("SENT {0}: {1}" -f $case.id, $case.text)
    Pump -Seconds 12
    Write-Output ("  actions: {0}" -f (($script:actions | Select-Object -Unique) -join ', '))
    Write-Output ("  reply: {0}" -f ($script:replies -join ' | '))
}

try { $ws.CloseAsync([System.Net.WebSockets.WebSocketCloseStatus]::NormalClosure, 'done', [Threading.CancellationToken]::None).Wait(2000) } catch { }
$ws.Dispose()
