# Persistence test: verifies turns are written to SQLite and restored after restart.

param(
    [int]$ListenPort = 6193,
    [int]$RunSeconds = 18
)

$ErrorActionPreference = 'Stop'
$exe = Join-Path $PSScriptRoot '..\..\build\bin\sesamebot.exe'
if (-not (Test-Path $exe)) { Write-Output 'FAIL: executable not found'; exit 1 }
if (-not $env:DEEPSEEK_API_KEY) { Write-Output 'FAIL: DEEPSEEK_API_KEY not set'; exit 1 }

$binDir = Split-Path -Parent $exe
$dbPath = Join-Path $binDir 'data\persistence-test.db'
$logFile = Join-Path $env:TEMP 'sesame-persist-stdout.log'

# Start from a clean database
Remove-Item $dbPath -ErrorAction SilentlyContinue
Remove-Item "$dbPath-wal" -ErrorAction SilentlyContinue
Remove-Item "$dbPath-shm" -ErrorAction SilentlyContinue

$env:SESAME_LISTEN_HOST = '127.0.0.1'
$env:SESAME_LISTEN_PORT = "$ListenPort"
$env:SESAME_LOG_LEVEL = 'Debug'
$env:SESAME_STORAGE_PATH = $dbPath
$env:SESAME_PLUGIN_DIRECTORY = 'plugins'

$results = @()

# Runs one conversation turn and returns the bot log
function Invoke-Turn([int]$runSeconds) {
    Remove-Item $logFile -ErrorAction SilentlyContinue
    $env:SESAME_RUN_SECONDS = "$runSeconds"

    $process = Start-Process -FilePath $exe -WorkingDirectory $binDir `
        -RedirectStandardOutput $logFile -PassThru -WindowStyle Hidden
    Start-Sleep -Milliseconds 900

    $client = $null
    try {
        $client = [System.Net.WebSockets.ClientWebSocket]::new()
        $client.ConnectAsync([Uri]"ws://127.0.0.1:$ListenPort/ws",
            [System.Threading.CancellationToken]::None).GetAwaiter().GetResult()

        $event = @{
            post_type    = 'message'
            message_type = 'group'
            group_id     = 1023401706
            user_id      = 2835772459
            self_id      = 3225109853
            message_id   = (Get-Random -Minimum 1000000 -Maximum 2000000)
            message      = @(
                @{ type = 'at'; data = @{ qq = '3225109853' } },
                @{ type = 'text'; data = @{ text = ' say hi in one word' } }
            )
            sender       = @{ user_id = 2835772459; nickname = 'tester' }
        } | ConvertTo-Json -Depth 6 -Compress

        $bytes = [System.Text.Encoding]::UTF8.GetBytes($event)
        $client.SendAsync([ArraySegment[byte]]::new($bytes),
            [System.Net.WebSockets.WebSocketMessageType]::Text, $true,
            [System.Threading.CancellationToken]::None).GetAwaiter().GetResult() | Out-Null

        # Answer action requests so the send path can complete
        $cts = [System.Threading.CancellationTokenSource]::new()
        $cts.CancelAfter(($runSeconds - 10) * 1000)
        $token = $cts.Token
        while ($client.State -eq [System.Net.WebSockets.WebSocketState]::Open) {
            $buffer = [byte[]]::new(65536)
            try { $received = $client.ReceiveAsync([ArraySegment[byte]]::new($buffer), $token).GetAwaiter().GetResult() }
            catch { break }
            if ($received.MessageType -eq [System.Net.WebSockets.WebSocketMessageType]::Close) { break }
            $text = [System.Text.Encoding]::UTF8.GetString($buffer, 0, $received.Count)
            if (-not $text) { continue }
            $node = $text | ConvertFrom-Json
            if ($node.action) {
                $reply = @{ status = 'ok'; retcode = 0; data = @{ message_id = 999 }; echo = $node.echo } |
                    ConvertTo-Json -Depth 5 -Compress
                $replyBytes = [System.Text.Encoding]::UTF8.GetBytes($reply)
                $client.SendAsync([ArraySegment[byte]]::new($replyBytes),
                    [System.Net.WebSockets.WebSocketMessageType]::Text, $true, $token).GetAwaiter().GetResult() | Out-Null
            }
        }
        # Wait for the process to exit on its own so stdout is fully flushed
        $process.WaitForExit(($runSeconds + 8) * 1000) | Out-Null
    }
    finally {
        if ($null -ne $client) { try { $client.Dispose() } catch { } }
        if (-not $process.HasExited) { try { $process.Kill() } catch { } }
    }

    Start-Sleep -Milliseconds 200
    if (Test-Path $logFile) {
        return (Get-Content $logFile -Raw -Encoding utf8)
    }
    return ''
}

# Phase 1: first run creates and fills the database
$log1 = Invoke-Turn $RunSeconds
if ($log1 -match 'database ready at') { $results += 'PASS: database opened' }
else { $results += 'FAIL: database not opened' }

if ((Test-Path $dbPath) -and (Get-Item $dbPath).Length -gt 0) {
    $results += ("PASS: database file created ({0} bytes)" -f (Get-Item $dbPath).Length)
}
else { $results += 'FAIL: database file missing or empty' }

# Phase 2: second run must restore history from the database.
# Restoring two turns proves the first run persisted both the user and the
# assistant side, which is stronger evidence than a stdout line that can be
# lost when the process is killed.
$log2 = Invoke-Turn $RunSeconds
$restoredCount = 0
$restoredMatch = [regex]::Match([string]$log2, 'restored (\d+) turns for group:1023401706')
if ($restoredMatch.Success) {
    $restoredCount = [int]$restoredMatch.Groups[1].Value
}

if ($restoredCount -ge 2) { $results += "PASS: history restored ($restoredCount turns after restart)" }
elseif ($restoredCount -eq 1) { $results += 'FAIL: only user turn persisted, assistant missing' }
else { $results += 'FAIL: history not restored after restart' }

Write-Output '===== results ====='
$results | ForEach-Object { Write-Output $_ }

Write-Output ''
Write-Output '===== phase 1 key lines ====='
($log1 -split "`n") | Where-Object { $_ -match 'wake |skipped |agent |llm |store |database' } |
    ForEach-Object { Write-Output $_.Trim() }

Write-Output ''
Write-Output '===== phase 2 key lines ====='
($log2 -split "`n") | Where-Object { $_ -match 'wake |skipped |agent |llm |store |restored' } |
    ForEach-Object { Write-Output $_.Trim() }

$failed = ($results | Where-Object { $_ -like 'FAIL*' }).Count
if ($failed -gt 0) { Write-Output "===== conclusion: $failed failed ====="; exit 1 }
Write-Output '===== conclusion: persistence passed ====='
exit 0
