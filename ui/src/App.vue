<script setup lang="ts">
import { computed, nextTick, onMounted, onUnmounted, ref, watch } from 'vue'
import { api, apiUrl, errorText, date, type Items } from './api'
import Library from './Library.vue'
import Settings from './Settings.vue'
import Models from './Models.vue'

const navigation = [
  { id: 'overview', label: '运行总览', icon: '◈' },
  { id: 'logs', label: '实时日志', icon: '▤' },
  { id: 'sessions', label: '会话记录', icon: '▱' },
  { id: 'tools', label: '插件与工具', icon: '⊞' },
  { id: 'memes', label: '表情库', icon: '◉' },
  { id: 'memory', label: '长期记忆', icon: '◇' },
  { id: 'models', label: '模型提供商', icon: '✧' },
  { id: 'settings', label: '设置', icon: '⚙' },
] as const
type Page = typeof navigation[number]['id']
type Bot = {
  connected: boolean
  uptimeSeconds: number
  model: string
  modelProvider?: string
  visionModel: string
  toolCount: number
  pluginCount: number
  sessionCount: number
  connections: number
  persona: string
  wakeWords: string[]
  continuationWindowSeconds: number
}
type Controller = { pid: number | null; operation: string; error: string; bot: Bot | null }
type Session = { sessionId: string; turnCount: number; lastAt: number; lastText: string }
type Turn = { speaker: string; text: string; createdAt: number }
type Tool = { name: string; description: string }

function route(): Page {
  return navigation.find(item => item.id === location.hash.slice(1))?.id ?? 'overview'
}

const page = ref<Page>(route())
const bot = ref<Bot | null>(null)
const controller = ref<Controller | null>(null)
const statusError = ref('')
const detailError = ref('')
const controlling = ref(false)
const paused = ref(false)
const logContent = ref('')
const launcherEvents = ref<string[]>([])
const logBox = ref<HTMLElement | null>(null)
const logQuery = ref('')
const logLevel = ref('')
const sessions = ref<Session[]>([])
const activeSession = ref('')
const turns = ref<Turn[]>([])
const plugins = ref<{ name: string }[]>([])
const tools = ref<Tool[]>([])
const toolQuery = ref('')
const expandedTool = ref('')
const selectedPage = computed(() => navigation.find(item => item.id === page.value)!)
const operations: Record<string, string> = { stopping: '正在停止', starting: '正在启动', connecting: '等待 OneBot 连接' }
const statusLabel = computed(() => {
  if (controller.value?.operation) return operations[controller.value.operation]
  if (bot.value) return bot.value.connected ? 'OneBot 已连接' : '等待 OneBot 连接'
  return controller.value?.pid ? '机器人接口未就绪' : '机器人未运行'
})
const tone = computed(() => controller.value?.operation ? 'waiting' : bot.value?.connected ? 'online'
  : bot.value || controller.value?.pid ? 'waiting' : 'offline')
const filteredTools = computed(() => tools.value.filter(tool =>
  (tool.name + ' ' + tool.description).toLowerCase().includes(toolQuery.value.trim().toLowerCase())))
const lines = computed(() => logContent.value.split(/\r?\n/).filter(line => line && (
  page.value === 'overview' || (line.toLowerCase().includes(logQuery.value.toLowerCase()) &&
    (!logLevel.value || line.includes('[' + logLevel.value) || line.includes(' ' + logLevel.value + ' '))))))
const visibleLogs = computed(() => page.value === 'overview' ? lines.value.slice(-8) : lines.value)
const uptime = computed(() => {
  if (!bot.value) return '—'
  const seconds = bot.value.uptimeSeconds
  return [Math.floor(seconds / 3600) + ' 小时', Math.floor(seconds / 60) % 60 + ' 分'].join(' ')
})
const stats = computed(() => [
  { title: '活跃会话', number: bot.value?.sessionCount, icon: '▱' },
  { title: '已加载插件', number: bot.value?.pluginCount, icon: '⊞' },
  { title: '可用工具', number: bot.value?.toolCount, icon: '✧' },
  { title: 'OneBot 连接', number: bot.value?.connections, icon: '↔' },
])
let timer: number | undefined
let tickBusy = false
let selection = 0
let turnRequest = 0

async function loadStatus() {
  try {
    const state = await api<Controller>(apiUrl('console/status'))
    controller.value = state
    bot.value = state.bot
    statusError.value = state.error
    return
  } catch {
    controller.value = null
  }
  try {
    bot.value = await api<Bot>(apiUrl('status'))
    statusError.value = ''
  } catch (error) {
    bot.value = null
    statusError.value = errorText(error)
  }
}

async function loadLogs() {
  const keepAtBottom = !logBox.value || logBox.value.scrollHeight - logBox.value.scrollTop - logBox.value.clientHeight < 35
  try {
    const result = await api<{ text: string; events?: string[] }>(apiUrl(controller.value ? 'console/logs' : 'logs', { lines: 280 }))
    logContent.value = result.text
    launcherEvents.value = result.events || []
    if (keepAtBottom) {
      await nextTick()
      logBox.value?.scrollTo(0, logBox.value.scrollHeight)
    }
  } catch (error) {
    if (!logContent.value) logContent.value = errorText(error)
  }
}

async function tick() {
  if (tickBusy) return
  tickBusy = true
  try {
    await loadStatus()
    if (page.value === 'overview' || (page.value === 'logs' && !paused.value)) await loadLogs()
  } finally {
    tickBusy = false
  }
}

async function control(action: 'start' | 'stop' | 'restart') {
  controlling.value = true
  statusError.value = ''
  try {
    await api(apiUrl('console/' + action), {})
    await tick()
  } catch (error) {
    statusError.value = errorText(error)
  } finally {
    controlling.value = false
  }
}

async function openSession(session: string) {
  const request = ++turnRequest
  activeSession.value = session
  turns.value = []
  detailError.value = ''
  try {
    const result = await api<Items<Turn>>(apiUrl('turns', { sessionId: session, limit: 80 }))
    if (request === turnRequest) turns.value = result.items
  } catch (error) {
    if (request === turnRequest) detailError.value = errorText(error)
  }
}

async function loadPage(current: Page) {
  const request = ++selection
  detailError.value = ''
  try {
    if (current === 'sessions') {
      const result = await api<Items<Session>>(apiUrl('sessions'))
      if (request !== selection) return
      sessions.value = result.items
      const session = result.items.find(item => item.sessionId === activeSession.value) ?? result.items[0]
      if (session) await openSession(session.sessionId)
    }
    if (current === 'tools') {
      const [pluginList, toolList] = await Promise.all([
        api<Items<{ name: string }>>(apiUrl('plugins')),
        api<Items<Tool>>(apiUrl('tools')),
      ])
      if (request !== selection) return
      plugins.value = pluginList.items
      tools.value = toolList.items
    }
    if (current === 'logs') await loadLogs()
  } catch (error) {
    if (request === selection) detailError.value = errorText(error)
  }
}

function logClass(line: string) {
  if (/\[(ERROR|FATAL)/.test(line)) return 'log-error'
  if (/\[WARN/.test(line)) return 'log-warn'
  if (/\[DEBUG|\[TRACE/.test(line)) return 'log-debug'
  return ''
}

const navigate = () => { page.value = route() }
watch(page, current => { void loadPage(current) })
onMounted(async () => {
  addEventListener('hashchange', navigate)
  await tick()
  void loadPage(page.value)
  timer = window.setInterval(tick, 1500)
})
onUnmounted(() => {
  removeEventListener('hashchange', navigate)
  clearInterval(timer)
})
</script>

<template>
  <div class="shell">
    <aside class="sidebar">
      <a class="brand" href="#overview"><span class="brand-icon">S</span><span><strong>SesameBot</strong><small>控制台</small></span></a>
      <nav aria-label="控制台导航">
        <a v-for="item in navigation" :key="item.id" :href="'#' + item.id"
           :class="{ active: item.id === page }" :aria-current="item.id === page ? 'page' : undefined">
          <span class="nav-icon" aria-hidden="true">{{ item.icon }}</span>{{ item.label }}
        </a>
      </nav>
      <div class="side-status"><i class="dot" :class="tone"></i><div>{{ statusLabel }}<small>本机实例</small></div></div>
    </aside>

    <main>
      <header class="topbar">
        <span>控制台 <span class="crumb">/</span> {{ selectedPage.label }}</span>
        <span class="local"><i class="dot" :class="tone"></i>{{ statusLabel }}</span>
      </header>

      <div class="content">
        <div class="page-head">
          <h1>{{ selectedPage.label }}</h1>
          <div class="actions" v-if="page === 'overview' && controller">
            <button v-if="controller.pid" :disabled="controlling || !!controller.operation" @click="control('stop')">停止</button>
            <button class="primary" :disabled="controlling || !!controller.operation" @click="control(controller.pid ? 'restart' : 'start')">
              <span aria-hidden="true">{{ controller.pid ? '↻' : '▷' }}</span>
              {{ controller.operation ? operations[controller.operation] : controller.pid ? '重启机器人' : '启动机器人' }}
            </button>
          </div>
          <button v-if="page === 'sessions' || page === 'tools'" @click="loadPage(page)">刷新</button>
        </div>
        <p class="notice error" v-if="statusError" role="status">{{ statusError }}</p>
        <p class="notice error" v-if="detailError" role="status">{{ detailError }}</p>

        <template v-if="page === 'overview'">
          <section class="hero panel" aria-label="进程状态">
            <div class="hero-copy">
              <span class="eyebrow">机器人进程</span>
              <div class="hero-status"><i class="dot" :class="tone"></i>{{ statusLabel }}</div>
              <p><span v-if="controller?.pid">PID {{ controller.pid }} <b>·</b> </span>运行时长 {{ uptime }}</p>
            </div>
            <a class="hero-model" href="#models" title="配置模型"><small>对话模型</small><strong>{{ bot?.model || '—' }}</strong><small v-if="bot?.modelProvider">{{ bot.modelProvider }}</small></a>
          </section>

          <section class="stats" aria-label="实例统计">
            <article v-for="item in stats" :key="item.title" class="panel stat">
              <span>{{ item.title }} <i aria-hidden="true">{{ item.icon }}</i></span>
              <strong>{{ item.number ?? '—' }}</strong>
            </article>
          </section>

          <div class="overview-grid">
            <section class="panel log-panel">
              <div class="panel-head"><h2>最近日志</h2><a href="#logs" class="text-link">查看全部 <span aria-hidden="true">↗</span></a></div>
              <div class="terminal compact" ref="logBox" aria-label="最近日志">
                <div v-for="(line, index) in visibleLogs" :key="index" :class="logClass(line)">{{ line }}</div>
                <span v-if="!visibleLogs.length">等待日志…</span>
              </div>
            </section>
            <section class="panel">
              <div class="panel-head"><h2>当前配置</h2><a class="text-link" href="#settings">设置</a></div>
              <dl class="properties">
                <dt>角色卡</dt><dd>{{ bot?.persona || '—' }}</dd>
                <dt>看图模型</dt><dd>{{ bot?.visionModel || '—' }}</dd>
                <dt>续聊窗口</dt><dd>{{ bot ? bot.continuationWindowSeconds + ' 秒' : '—' }}</dd>
                <dt>唤醒词</dt><dd>{{ bot?.wakeWords?.join('、') || '—' }}</dd>
              </dl>
            </section>
          </div>
          <section v-if="launcherEvents.length" class="panel activity">
            <div class="panel-head"><h2>启动器记录</h2></div>
            <ul><li v-for="(line, index) in launcherEvents.slice(-5).reverse()" :key="index">{{ line }}</li></ul>
          </section>
        </template>

        <section class="panel log-panel" v-else-if="page === 'logs'">
          <div class="panel-head toolbar">
            <input v-model="logQuery" type="search" placeholder="筛选日志" aria-label="筛选日志" />
            <select v-model="logLevel" aria-label="日志级别">
              <option value="">全部级别</option><option>INFO</option><option>DEBUG</option><option>WARN</option><option>ERROR</option>
            </select>
            <button @click="paused = !paused">{{ paused ? '继续更新' : '暂停更新' }}</button>
            <button @click="loadLogs">刷新</button>
          </div>
          <div class="terminal" ref="logBox" aria-label="运行日志">
            <div v-for="(line, index) in visibleLogs" :key="index" :class="logClass(line)">{{ line }}</div>
            <span v-if="!visibleLogs.length">暂无匹配日志</span>
          </div>
        </section>

        <div v-else-if="page === 'sessions'" class="split">
          <section class="panel">
            <div class="panel-head"><h2>会话</h2><small>{{ sessions.length }}</small></div>
            <div class="stack">
              <button v-for="item in sessions" :key="item.sessionId" class="list-item"
                :class="{ selected: item.sessionId === activeSession }" @click="openSession(item.sessionId)">
                <strong>{{ item.sessionId }}</strong><small>{{ item.turnCount }} 条 · {{ date(item.lastAt) }}</small>
                <span class="ellipsis">{{ item.lastText }}</span>
              </button>
              <p v-if="!sessions.length" class="empty">暂无会话</p>
            </div>
          </section>
          <section class="panel">
            <div class="panel-head"><h2>{{ activeSession || '消息' }}</h2></div>
            <div class="stack turns">
              <article class="turn" v-for="(turn, index) in turns" :key="index" :class="{ outgoing: turn.speaker === 'assistant' }">
                <small>{{ turn.speaker === 'assistant' ? '机器人' : '收到' }} · {{ date(turn.createdAt) }}</small>
                <p>{{ turn.text }}</p>
              </article>
              <p v-if="!turns.length" class="empty">暂无消息</p>
            </div>
          </section>
        </div>

        <template v-else-if="page === 'tools'">
          <section class="panel"><div class="panel-head"><h2>已加载插件 <small>{{ plugins.length }}</small></h2></div>
            <div class="chips"><span v-for="plugin in plugins" :key="plugin.name">{{ plugin.name }}</span><small v-if="!plugins.length">暂无已加载插件</small></div>
          </section>
          <section class="panel">
            <div class="panel-head"><h2>可用工具 <small>{{ filteredTools.length }}</small></h2>
              <input v-model="toolQuery" type="search" placeholder="按工具名或描述搜索" aria-label="搜索工具" />
            </div>
            <div class="stack">
              <article v-for="tool in filteredTools" :key="tool.name" class="tool">
                <button class="list-item" :aria-expanded="expandedTool === tool.name" @click="expandedTool = expandedTool === tool.name ? '' : tool.name">
                  <strong>{{ tool.name }}</strong><span aria-hidden="true">{{ expandedTool === tool.name ? '−' : '+' }}</span>
                </button>
                <p v-if="expandedTool === tool.name">{{ tool.description }}</p>
              </article>
              <p v-if="!filteredTools.length" class="empty">暂无匹配工具</p>
            </div>
          </section>
        </template>

        <Library v-else-if="page === 'memes' || page === 'memory'" :key="page" :page="page" />
        <Models v-else-if="page === 'models'" @changed="loadStatus" />
        <Settings v-else-if="page === 'settings'" @changed="loadStatus" />
      </div>
    </main>
  </div>
</template>
