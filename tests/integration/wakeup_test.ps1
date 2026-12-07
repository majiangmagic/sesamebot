# Wakeup policy test: verifies mention, wake word, continuation window and skip.
# Source is pure ASCII on purpose: Windows PowerShell reads BOM-less files as GBK,
# so any non-ASCII literal here would corrupt the script. Chinese text used by the
# test is built from code points instead.

param(
    [int]$ListenPort = 6199,
    [int]$RunSeconds = 25,
    [long]$SelfId = 3225109853,
    [long]$GroupId = 1023401706
)

$ErrorActionPreference = 'Stop'
$exe = Join-Path $PSScriptRoot '..\..\build\bin\sesamebot.exe'
if (-not (Test-Path $exe)) { Write-Output 'FAIL: executable not found'; exit 1 }

# Build "大肥鱼" (U+5927 U+80A5 U+9C7C) without writing non-ASCII literals
$wakeWord = [string]::Join('', @([char]0x5927, [char]0x80A5, [char]0x9C7C))

$stdoutFile = Join-Path $env:TEMP 'sesame-wakeup-stdout.log'
Remove-Item $stdoutFile -ErrorAction SilentlyContinue

$env:SESAME_LISTEN_HOST = '127.0.0.1'
$env:SESAME_LISTEN_PORT = "$ListenPort"
$env:SESAME_RUN_SECONDS = "$RunSeconds"
$env:SESAME_LOG_LEVEL = 'Debug'
$env:SESAME_LLM_TIMEOUT_SECONDS = '10'

# Clear API key on purpose: this test validates wake decisions only,
# so model calls should fail fast instead of hitting the network.
$savedKey = $env:DEEPSEEK_API_KEY
Remove-Item Env:DEEPSEEK_API_KEY -ErrorAction SilentlyContinue

$process = Start-Process -FilePath $exe -RedirectStandardOutput $stdoutFile -PassThru -WindowStyle Hidden
Start-Sleep -Milliseconds 900

$results = @()
$client = $null

function Send-Json($client, $payload) {
    $bytes = [System.Text.Encoding]::UTF8.GetBytes($payload)
    $client.SendAsync([ArraySegment[byte]]::new($bytes),
        [System.Net.WebSockets.WebSocketMessageType]::Text, $true,
        [System.Threading.CancellationToken]::None).GetAwaiter().GetResult() | Out-Null
}

function Build-Event($segments) {
    $msgId = Get-Random -Minimum 100000 -Maximum 999999
    $msg = @{
        post_type    = 'message'
        message_type = 'group'
        group_id     = $GroupId
        user_id      = 10001
        message_id   = $msgId
        self_id      = $SelfId
        message      = $segments
        sender       = @{ user_id = 10001; nickname = 'tester' }
    }
    return ($msg | ConvertTo-Json -Depth 8 -Compress)
}

try {
    $client = [System.Net.WebSockets.ClientWebSocket]::new()
    $client.ConnectAsync([Uri]"ws://127.0.0.1:$ListenPort/ws",
        [System.Threading.CancellationToken]::None).GetAwaiter().GetResult()
    $results += 'PASS: connected'

    # 1) plain group message without mention or wake word -> skip
    Send-Json $client (Build-Event @(@{ type = 'text'; data = @{ text = 'just chatting here' } }))
    Start-Sleep -Milliseconds 700

    # 2) explicit mention of the bot -> wake reason=mention
    Send-Json $client (Build-Event @(
        @{ type = 'at'; data = @{ qq = "$SelfId" } },
        @{ type = 'text'; data = @{ text = ' are you there' } }))
    Start-Sleep -Milliseconds 1500

    # 3) wake word in text -> wake reason=wake-word
    Send-Json $client (Build-Event @(@{ type = 'text'; data = @{ text = "$wakeWord please answer" } }))
    Start-Sleep -Milliseconds 1500

    # 4) plain text right after a wake -> continuation window
    Send-Json $client (Build-Event @(@{ type = 'text'; data = @{ text = 'continue talking' } }))
    Start-Sleep -Milliseconds 1500

    $process.WaitForExit(4000) | Out-Null
}
catch {
    $results += "FAIL: $($_.Exception.Message)"
}
finally {
    if ($null -ne $client) { try { $client.Dispose() } catch { } }
    if (-not $process.HasExited) { try { $process.Kill() } catch { } }
    if ($savedKey) { $env:DEEPSEEK_API_KEY = $savedKey }
}

Start-Sleep -Milliseconds 300
$log = if (Test-Path $stdoutFile) { Get-Content $stdoutFile -Raw -Encoding utf8 } else { '' }

$checks = @(
    @{ Name = 'skip plain message'; Pattern = 'skipped group:' + $GroupId + ' reason=no-trigger' },
    @{ Name = 'wake on mention'; Pattern = 'wake group:' + $GroupId + ' reason=mention' },
    @{ Name = 'wake on wake word'; Pattern = 'wake group:' + $GroupId + ' reason=wake-word:' },
    @{ Name = 'persona loaded or fallback'; Pattern = 'persona (loaded from|fallback in use)' }
)

# 续聊窗口需要一次成功的机器人回复才会打开，属于分支逻辑，
# 已由离线单元测试 sesame-tests 覆盖，这里不再重复依赖网络。

foreach ($check in $checks) {
    if ($log -match $check.Pattern) { $results += "PASS: $($check.Name)" }
    else { $results += "FAIL: $($check.Name) (no match for $($check.Pattern))" }
}

Write-Output '===== results ====='
$results | ForEach-Object { Write-Output $_ }
Write-Output ''
Write-Output '===== wake decisions ====='
($log -split "`n") | Where-Object { $_ -match 'skipped group:|wake group:' } | ForEach-Object { Write-Output $_.Trim() }

$failed = ($results | Where-Object { $_ -like 'FAIL*' }).Count
if ($failed -gt 0) { Write-Output "===== conclusion: $failed failed ====="; exit 1 }
Write-Output '===== conclusion: all wakeup checks passed ====='
exit 0
