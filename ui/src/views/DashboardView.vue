<script setup lang="ts">
import { computed, onMounted, onUnmounted, ref } from 'vue'
import AppIcon from '../components/AppIcon'
import LogTerminal from '../components/LogTerminal.vue'
import { api, apiUrl, errorText } from '../lib/api'
import { uptime } from '../lib/format'
import { bot, busy, control, loadStatus, status, statusError, statusLabel, statusTone } from '../lib/status'
import { notify } from '../lib/toast'

const logs = ref('')
const events = ref<string[]>([])
const controlling = ref(false)
let timer: number | undefined

const transportText = computed(() => {
  const state = bot.value?.transportState
  if (state === 'connected') return 'OneBot 已连接'
  if (state === 'listening') return '监听中，等待连接'
  if (state === 'stopped') return '已停止'
  return '未知'
})

const stats = computed(() => [
  { label: '活跃会话', value: bot.value?.sessionCount, icon: 'chat', tone: 'primary', foot: bot.value ? '历史消息可回看' : '接口未就绪' },
  { label: '已加载插件', value: bot.value?.pluginCount, icon: 'blocks', tone: 'info', foot: bot.value ? '可在插件与工具中查看' : '接口未就绪' },
  { label: '可用工具', value: bot.value?.toolCount, icon: 'package', tone: 'success', foot: '供模型调用的函数' },
  { label: 'OneBot 连接', value: bot.value?.connections, icon: 'server', tone: bot.value?.connected ? 'success' : 'warning', foot: transportText.value },
])

async function loadLogs() {
  try {
    const result = await api<{ text: string; events?: string[] }>(
      apiUrl(status.value ? 'console/logs' : 'logs', { lines: 160 }),
    )
    logs.value = result.text
    events.value = result.events || []
  } catch (error) {
    if (!logs.value) logs.value = errorText(error)
  }
}

async function act(action: 'start' | 'stop' | 'restart') {
  controlling.value = true
  try {
    const ok = await control(action)
    if (ok) notify(action === 'stop' ? '已发送停止指令' : action === 'restart' ? '正在重启机器人' : '正在启动机器人', 'ok')
    else if (statusError.value) notify(statusError.value, 'err')
    await loadLogs()
  } finally {
    controlling.value = false
  }
}

onMounted(async () => {
  await Promise.all([loadStatus(), loadLogs()])
  timer = window.setInterval(() => void loadLogs(), 3000)
})
onUnmounted(() => { if (timer) window.clearInterval(timer) })
</script>

<template>
  <div class="page">
    <div class="page-head">
      <div>
        <h1 class="page-title">概览</h1>
        <p class="page-sub">
          <template v-if="status?.pid">PID {{ status.pid }} · 已运行 {{ uptime(bot?.uptimeSeconds || 0) }}</template>
          <template v-else>本机实例尚未托管进程，可使用右侧按钮启动</template>
        </p>
      </div>
      <div class="page-actions">
        <button class="btn btn--outline" :disabled="controlling" @click="loadStatus(); loadLogs()">
          <AppIcon name="refresh" :size="15" />刷新
        </button>
        <button v-if="status?.pid" class="btn btn--danger" :disabled="controlling || busy" @click="act('stop')">
          <AppIcon name="stop" :size="14" />停止
        </button>
        <button class="btn btn--primary" :disabled="controlling || busy" @click="act(status?.pid ? 'restart' : 'start')">
          <AppIcon :name="status?.pid ? 'restart' : 'play'" :size="14" />
          {{ status?.operation === 'starting' ? '启动中…' : status?.operation === 'stopping' ? '停止中…' : status?.pid ? '重启机器人' : '启动机器人' }}
        </button>
      </div>
    </div>

    <p v-if="statusError" class="banner banner--err">
      <span class="banner__icon"><AppIcon name="alert" :size="15" /></span>{{ statusError }}
    </p>

    <section class="stats">
      <article v-for="item in stats" :key="item.label" class="stat">
        <div class="stat__top">
          <span class="stat__label">{{ item.label }}</span>
          <span class="stat__icon" :class="'tone-' + item.tone"><AppIcon :name="item.icon" :size="16" /></span>
        </div>
        <div class="stat__value">{{ item.value ?? '—' }}</div>
        <div class="stat__foot">{{ item.foot }}</div>
      </article>
    </section>

    <div class="grid grid--split">
      <section class="card">
        <div class="card__head">
          <h2 class="card__title">运行状态</h2>
          <span class="chip" :class="statusTone === 'ok' ? 'chip--ok' : statusTone === 'warn' ? 'chip--warn' : 'chip--muted'">
            <span class="dot" :class="statusTone === 'ok' ? 'dot--ok' : statusTone === 'warn' ? 'dot--warn' : ''"></span>{{ statusLabel }}
          </span>
        </div>
        <div class="card__body">
          <dl class="kv">
            <div class="kv__row"><dt class="kv__k">连接协议</dt><dd class="kv__v">{{ transportText }}</dd></div>
            <div class="kv__row"><dt class="kv__k">托管进程</dt><dd class="kv__v mono">{{ status?.pid ? 'PID ' + status.pid : '未托管' }}</dd></div>
            <div class="kv__row"><dt class="kv__k">运行时长</dt><dd class="kv__v">{{ uptime(bot?.uptimeSeconds || 0) }}</dd></div>
            <div class="kv__row"><dt class="kv__k">对话模型</dt><dd class="kv__v mono">{{ bot?.model || '—' }}</dd></div>
            <div class="kv__row"><dt class="kv__k">视觉模型</dt><dd class="kv__v mono">{{ bot?.visionModel || '—' }}</dd></div>
            <div class="kv__row">
              <dt class="kv__k">模型密钥</dt>
              <dd class="kv__v">
                <span class="chip" :class="bot?.apiKeyConfigured ? 'chip--ok' : 'chip--warn'">{{ bot?.apiKeyConfigured ? '已配置' : '未配置' }}</span>
              </dd>
            </div>
          </dl>
        </div>
      </section>

      <section class="card">
        <div class="card__head">
          <h2 class="card__title">人格与唤醒</h2>
          <a class="btn btn--ghost btn--sm" href="#personas">角色卡<AppIcon name="chevron-right" :size="14" /></a>
        </div>
        <div class="card__body">
          <dl class="kv">
            <div class="kv__row">
              <dt class="kv__k">当前角色</dt>
              <dd class="kv__v">
                {{ bot?.persona || '—' }}
                <span class="chip chip--muted" v-if="bot">共 {{ bot.personaCards }} 张</span>
              </dd>
            </div>
            <div class="kv__row"><dt class="kv__k">续聊窗口</dt><dd class="kv__v">{{ bot ? bot.continuationWindowSeconds + ' 秒' : '—' }}</dd></div>
            <div class="kv__row">
              <dt class="kv__k">唤醒词</dt>
              <dd class="kv__v">
                <span v-if="bot?.wakeWords?.length" class="inline">
                  <span v-for="word in bot.wakeWords" :key="word" class="chip">{{ word }}</span>
                </span>
                <span v-else class="muted">未配置</span>
              </dd>
            </div>
          </dl>
          <p class="field__hint">角色卡与模型偏好在左侧「配置」分组中调整，保存后会作用于后续请求。</p>
        </div>
      </section>
    </div>

    <section class="card">
      <div class="card__head">
        <h2 class="card__title">最近日志</h2>
        <a class="btn btn--ghost btn--sm" href="#logs">查看全部<AppIcon name="external" :size="14" /></a>
      </div>
      <div class="card__body">
        <LogTerminal :text="logs" variant="compact" :label="status?.pid ? 'sesamebot.log · 实时' : 'sesamebot.log'" empty="等待日志输出…" />
      </div>
    </section>

    <section v-if="events.length" class="card">
      <div class="card__head">
        <h2 class="card__title">启动器记录</h2>
        <span class="card__sub">最近 {{ Math.min(events.length, 6) }} 条</span>
      </div>
      <div class="rows">
        <div v-for="(line, index) in events.slice(-6).reverse()" :key="index" class="row">
          <span class="stat__icon"><AppIcon name="activity" :size="15" /></span>
          <div class="row__main"><span class="row__desc mono">{{ line }}</span></div>
        </div>
      </div>
      <div class="card__foot">
        <span class="card__sub">由控制台进程记录，时间戳为本地时间</span>
        <span class="card__sub mono">已记录 {{ events.length }} 条</span>
      </div>
    </section>
  </div>
</template>
