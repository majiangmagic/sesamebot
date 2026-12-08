import { execFile, spawn } from 'node:child_process'
import { randomBytes } from 'node:crypto'
import { createServer } from 'node:http'
import { access, open, readFile, writeFile, unlink } from 'node:fs/promises'
import { resolve, extname, dirname, basename } from 'node:path'
import { fileURLToPath } from 'node:url'
import { promisify } from 'node:util'
import { setTimeout as delay } from 'node:timers/promises'

const here = dirname(fileURLToPath(import.meta.url))
const staticRoot = resolve(here, 'dist')
const run = promisify(execFile)
const powershell = process.platform === 'win32'
  ? resolve(process.env.SystemRoot || 'C:/Windows', 'System32/WindowsPowerShell/v1.0/powershell.exe')
  : ''
const args = new Set(process.argv.slice(2))

try {
  process.loadEnvFile(process.env.SESAME_CONSOLE_ENV_FILE || resolve(here, '../../.env'))
} catch (error) {
  if (error.code !== 'ENOENT') throw error
}

const runtime = resolve(process.env.SESAME_CONSOLE_RUNTIME || resolve(here, '../build/bin'))
const executable = resolve(runtime, 'sesamebot.exe')
const build = dirname(runtime)
const projectConfig = resolve(build, '../config')
let configDirectory = resolve(runtime, 'config')
if (process.env.SESAME_CONFIG_DIRECTORY) {
  configDirectory = resolve(runtime, process.env.SESAME_CONFIG_DIRECTORY)
} else if (basename(runtime).toLowerCase() === 'bin' && basename(build).toLowerCase() === 'build') {
  try {
    await access(resolve(projectConfig, 'framework.json'))
    configDirectory = projectConfig
  } catch (error) {
    if (error.code !== 'ENOENT') throw error
  }
}
const frameworkFile = resolve(configDirectory, 'framework.json')

async function readFrameworkConfig() {
  const text = await readFile(frameworkFile, 'utf8').catch(error => {
    if (error.code !== 'ENOENT') throw error
    return '{}'
  })
  try {
    const config = JSON.parse(text.replace(/^\uFEFF/, ''))
    if (!config || typeof config !== 'object' || Array.isArray(config)) throw new Error()
    return config
  } catch {
    throw new Error('需要有效的 JSON 对象 · ' + frameworkFile)
  }
}

function port(value, fallback) {
  const number = Number(value || fallback)
  if (!Number.isInteger(number) || number < 1 || number > 65535) throw new Error('端口无效')
  return number
}

function configPort(config, key, environment, fallback) {
  const value = config[key]
  if (value == null) return port(process.env[environment], fallback)
  if (typeof value !== 'number' || !Number.isInteger(value) || value < 1 || value > 65535) {
    throw new Error('端口无效 · ' + key + ' · ' + frameworkFile)
  }
  return value
}

function botSettings(config) {
  const botPort = configPort(config, 'webui_port', 'SESAME_WEBUI_PORT', 5098)
  if (botPort === consolePort) throw new Error('控制台和 C++ 接口需要使用不同端口')
  for (const key of ['webui_token', 'log_path']) {
    if (config[key] != null && typeof config[key] !== 'string') {
      throw new Error('需要字符串 · ' + key + ' · ' + frameworkFile)
    }
  }
  const token = config.webui_token ?? process.env.SESAME_WEBUI_TOKEN
  const logPath = config.log_path ?? (process.env.SESAME_LOG_PATH || 'logs/sesamebot.log')
  return {
    origin: 'http://127.0.0.1:' + botPort,
    headers: token ? { Authorization: 'Bearer ' + token } : {},
    logPath: logPath ? resolve(runtime, logPath) : '',
  }
}

const initialConfig = await readFrameworkConfig()
const consolePort = configPort(initialConfig, 'console_port', 'SESAME_CONSOLE_PORT', 5100)
const host = '127.0.0.1:' + consolePort
const origin = 'http://' + host
let bot = botSettings(initialConfig)
const session = randomBytes(24).toString('hex')
const mime = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8',
  '.css': 'text/css; charset=utf-8', '.ico': 'image/x-icon' }

await access(resolve(staticRoot, 'index.html'))

let child
let stopFile
let processId = null
let operation = ''
let operationError = ''
const events = []
function log(event) {
  const time = new Date().toLocaleTimeString('zh-CN', { hour12: false })
  events.push(time + '  ' + event)
  if (events.length > 24) events.shift()
  console.log(event)
}

async function findProcess() {
  if (child?.pid && child.exitCode === null && child.signalCode === null) return child.pid
  if (!powershell) return null
  const { stdout } = await run(powershell, ['-NoProfile', '-NonInteractive', '-Command',
    '(Get-Process -Name sesamebot -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $env:SESAME_MANAGED_EXE }).Id'],
  { env: { ...process.env, SESAME_MANAGED_EXE: executable }, windowsHide: true, timeout: 5000 })
  const result = stdout.trim().split(/\s+/).filter(Boolean).map(Number)
  if (result.length > 1) throw new Error('有多个机器人进程使用同一个运行目录')
  return result[0] || null
}

async function stopBot(pid) {
  operation = 'stopping'
  log('正在停止机器人 · PID ' + pid)
  if (child?.pid === pid) {
    await writeFile(stopFile, '', { flag: 'wx' }).catch(error => {
      if (error.code !== 'EEXIST') throw error
    })
    for (let attempt = 0; attempt < 40; attempt++) {
      if (child?.pid !== pid) {
        if (operationError) throw new Error(operationError)
        return
      }
      await delay(500)
    }
    throw new Error('机器人还在完成当前工作，请稍后重试')
  }
  // An instance started outside this console has no shutdown signal for us.
  await run(powershell, ['-NoProfile', '-NonInteractive', '-Command',
    '$proc = Get-Process -Id ([int]$env:SESAME_MANAGED_PID) -ErrorAction SilentlyContinue; ' +
    'if ($proc -and $proc.Path -eq $env:SESAME_MANAGED_EXE) { Stop-Process -InputObject $proc -ErrorAction Stop; $proc.WaitForExit(10000) }'],
  { env: { ...process.env, SESAME_MANAGED_PID: String(pid), SESAME_MANAGED_EXE: executable },
    windowsHide: true, timeout: 12000 })
  if (await findProcess() === pid) throw new Error('机器人进程尚未退出')
}

async function startBot(settings) {
  operation = 'starting'
  await access(executable)
  bot = settings
  stopFile = resolve(runtime, '.console-stop-' + randomBytes(16).toString('hex'))
  const signalPath = stopFile
  const instance = spawn(executable, [], {
    cwd: runtime, windowsHide: true, stdio: ['ignore', 'pipe', 'pipe'],
    env: { ...process.env, SESAME_CONSOLE_STOP_FILE: signalPath,
      SESAME_CONFIG_DIRECTORY: configDirectory, SESAME_WEBUI_DIRECTORY: staticRoot,
      PYTHONIOENCODING: 'utf-8' },
  })
  child = instance
  instance.stdout.resume()
  instance.stderr.resume()
  instance.once('exit', (code, signal) => {
    void unlink(signalPath).catch(() => {})
    if (child === instance) {
      child = undefined
      processId = null
    }
    log('机器人已退出 · ' + (code ?? '终止'))
    if (code !== 0) operationError = '机器人异常退出 · ' + (code ?? signal)
  })
  await new Promise((ready, failed) => {
    instance.once('spawn', ready)
    instance.once('error', error => {
      if (child === instance) child = undefined
      failed(error)
    })
  })
  processId = instance.pid
  log('正在启动机器人 · PID ' + processId)
  for (let attempt = 0; attempt < 120; attempt++) {
    if (child !== instance) throw new Error('机器人启动后退出，请查看日志')
    const response = await fetch(bot.origin + '/api/status', {
      headers: bot.headers, signal: AbortSignal.timeout(600),
    }).catch(() => null)
    if (response?.ok) {
      log('机器人接口已就绪')
      operation = 'connecting'
      const end = Date.now() + 10000
      while (Date.now() < end && child === instance) {
        const status = await botStatus()
        if (status?.connected) {
          log('OneBot 已连接')
          return
        }
        await delay(750)
      }
      if (child !== instance) throw new Error('机器人进程已退出')
      log('机器人已运行，等待 OneBot 连接')
      void logDelayedOneBotConnection(instance)
      return
    }
    await delay(500)
  }
  throw new Error('机器人接口启动超时，请查看日志')
}

function control(action) {
  if (operation) return false
  operation = action === 'start' ? 'starting' : 'stopping'
  operationError = ''
  void (async () => {
    try {
      processId = await findProcess()
      const settings = action !== 'stop' && (!processId || action === 'restart')
        ? botSettings(await readFrameworkConfig()) : null
      if (processId && action !== 'start') {
        await stopBot(processId)
        processId = null
      }
      if (settings) await startBot(settings)
    } catch (error) {
      operationError = error.message
      log(operationError)
    } finally {
      operation = ''
    }
  })()
  return true
}

async function botStatus() {
  try {
    const response = await fetch(bot.origin + '/api/status', {
      headers: bot.headers, signal: AbortSignal.timeout(800),
    })
    return response.ok ? await response.json() : null
  } catch {
    return null
  }
}

async function logDelayedOneBotConnection(instance) {
  while (child === instance) {
    await delay(2000, undefined, { ref: false })
    if (child !== instance) return
    const status = await botStatus()
    if (child === instance && status?.connected) {
      log('OneBot 已连接')
      return
    }
  }
}

async function tail() {
  if (!bot.logPath) return ''
  let file
  try {
    file = await open(bot.logPath)
    const { size } = await file.stat()
    const length = Math.min(180000, size)
    const buffer = Buffer.alloc(length)
    const { bytesRead } = await file.read(buffer, 0, length, size - length)
    const lines = buffer.subarray(0, bytesRead).toString('utf8').trimEnd().split(/\r?\n/)
    if (length < size) lines.shift()
    return lines.slice(-280).join('\n')
  } catch (error) {
    if (error.code !== 'ENOENT') throw error
    return ''
  } finally {
    await file?.close()
  }
}

function json(response, status, data) {
  response.writeHead(status, { 'Content-Type': 'application/json; charset=utf-8' })
  response.end(JSON.stringify(data))
}

async function body(request) {
  const pieces = []
  let size = 0
  for await (const part of request) {
    size += part.length
    if (size > 1024 * 1024) throw new Error('请求内容超过 1 MB')
    pieces.push(part)
  }
  return Buffer.concat(pieces)
}

const server = createServer(async (request, response) => {
  response.setHeader('Cache-Control', 'no-store')
  response.setHeader('X-Content-Type-Options', 'nosniff')
  response.setHeader('Content-Security-Policy', "default-src 'self'; img-src 'self' data:; frame-ancestors 'none'; base-uri 'self'; form-action 'self'")
  if (request.headers.host !== host || !request.url?.startsWith('/') ||
      request.url.startsWith('//') || request.url.includes('\\')) {
    return json(response, 403, { error: '仅允许本机控制台访问' })
  }
  try {
    const url = new URL(request.url, origin)
    const path = url.pathname
    if (request.method === 'GET' && (path === '/' || /^\/assets\/[\w.-]+$/.test(path))) {
      const asset = resolve(staticRoot, path === '/' ? 'index.html' : path.slice(1))
      const content = await readFile(asset).catch(error => {
        if (error.code !== 'ENOENT') throw error
        return null
      })
      if (!content) return json(response, 404, { error: '页面文件不存在' })
      if (path === '/') response.setHeader('Set-Cookie', 'sesame_console=' + session + '; Path=/; HttpOnly; SameSite=Strict')
      response.writeHead(200, { 'Content-Type': mime[extname(asset)] || 'application/octet-stream' })
      return response.end(content)
    }
    const hasSession = request.headers.cookie?.split(/;\s*/).includes('sesame_console=' + session)
    const write = request.method === 'POST'
    if (!hasSession || (write && request.headers.origin !== origin)) {
      return json(response, 403, { error: '请重新打开本机控制台' })
    }
    if (!write && request.method !== 'GET') return json(response, 405, { error: '请求方法无效' })

    if (path === '/api/console/status' && !write) {
      return json(response, 200, { pid: processId, operation, error: operationError, bot: await botStatus() })
    }
    if (path === '/api/console/logs' && !write) {
      return json(response, 200, { text: await tail(), events })
    }
    if (/^\/api\/console\/(?:start|stop|restart)$/.test(path) && write) {
      const accepted = control(path.split('/').at(-1))
      return json(response, accepted ? 202 : 409, accepted ? { ok: true } : { error: '已有进程操作在执行' })
    }
    if (!/^\/api\/[a-z][a-z0-9_/-]*$/i.test(path) || path.startsWith('/api/console/')) {
      return json(response, 404, { error: '接口不存在' })
    }

    url.searchParams.delete('token')
    const payload = write ? await body(request) : undefined
    const upstream = await fetch(bot.origin + path + url.search, {
      method: request.method, headers: { ...bot.headers, ...(write && { 'Content-Type': 'application/json' }) },
      body: payload, redirect: 'manual', signal: AbortSignal.timeout(120000),
    })
    if (upstream.status >= 300 && upstream.status < 400) return json(response, 502, { error: '接口返回了重定向' })
    response.writeHead(upstream.status, { 'Content-Type': upstream.headers.get('content-type') || 'application/octet-stream' })
    response.end(Buffer.from(await upstream.arrayBuffer()))
  } catch (error) {
    if (response.headersSent) return response.destroy()
    json(response, 503, { error: error.cause?.code === 'ECONNREFUSED' ? '机器人接口暂不可用' : error.message })
  }
})

async function openBrowserWindow() {
  const edge = resolve(process.env['ProgramFiles(x86)'] || 'C:/Program Files (x86)', 'Microsoft/Edge/Application/msedge.exe')
  try {
    await access(edge)
    const window = spawn(edge, ['--app=' + origin], { detached: true, stdio: 'ignore' })
    window.unref()
  } catch {
    const window = spawn('rundll32.exe', ['url.dll,FileProtocolHandler', origin], { detached: true, stdio: 'ignore' })
    window.unref()
  }
}

async function openWindow() {
  const nativeWindow = resolve(runtime, 'sesame-console.exe')
  try {
    await access(nativeWindow)
  } catch {
    return openBrowserWindow()
  }
  const window = spawn(nativeWindow, [String(consolePort)], { detached: true, stdio: 'ignore' })
  window.once('error', () => { void openBrowserWindow() })
  window.once('exit', code => { if (code === 1) void openBrowserWindow() })
  window.unref()
}

server.on('error', async error => {
  if (error.code === 'EADDRINUSE' && args.has('--open')) {
    const existing = await fetch(origin, { signal: AbortSignal.timeout(1000) }).catch(() => null)
    if (existing?.headers.get('set-cookie')?.startsWith('sesame_console=')) {
      await openWindow()
      return
    }
  }
  console.error(error.message)
  process.exitCode = 1
})
server.listen(consolePort, '127.0.0.1', async () => {
  log('控制台 ' + origin)
  if (args.has('--open')) void openWindow()
  try {
    processId = await findProcess()
    if (processId) log('已接入机器人 · PID ' + processId)
    else if (args.has('--start')) control('start')
  } catch (error) {
    operationError = error.message
    log(operationError)
  }
})
setInterval(async () => {
  if (operation || child) return
  try {
    processId = await findProcess()
  } catch (error) {
    operationError = error.message
  }
}, 5000).unref()
