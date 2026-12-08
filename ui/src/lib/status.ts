import { computed, shallowRef } from 'vue'
import { api, apiUrl, errorText } from './api'

export type BotStatus = {
  connected: boolean
  transportState: 'connected' | 'listening' | 'stopped' | string
  connections: number
  uptimeSeconds: number
  model: string
  modelProvider?: string
  visionModel: string
  toolCount: number
  pluginCount: number
  sessionCount: number
  persona: string
  personaLoaded: boolean
  personaCards: number
  wakeWords: string[]
  continuationWindowSeconds: number
  apiKeyConfigured: boolean
}

export type ConsoleStatus = {
  pid: number | null
  operation: string
  error: string
  bot: BotStatus | null
}

export const status = shallowRef<ConsoleStatus | null>(null)
export const statusError = shallowRef('')
export const bot = computed(() => status.value?.bot ?? null)

export const operationText: Record<string, string> = {
  stopping: '正在停止…',
  starting: '正在启动…',
  connecting: '等待 OneBot 连接…',
}

export const busy = computed(() => Boolean(status.value?.operation))

export const statusLabel = computed(() => {
  const operation = status.value?.operation
  if (operation) return operationText[operation] || '处理中…'
  if (bot.value) return bot.value.connected ? 'OneBot 已连接' : '等待 OneBot 连接'
  return status.value?.pid ? '机器人接口未就绪' : '机器人未运行'
})

export const statusTone = computed<'ok' | 'warn' | 'off'>(() => {
  if (status.value?.operation) return 'warn'
  if (bot.value?.connected) return 'ok'
  if (bot.value || status.value?.pid) return 'warn'
  return 'off'
})

/** 状态接口失败时退回 C++ 侧的 /api/status，尽量还能显示模型与会话信息。 */
export async function loadStatus() {
  try {
    const state = await api<ConsoleStatus>(apiUrl('console/status'))
    status.value = state
    statusError.value = state.error
    return
  } catch (error) {
    if (error instanceof Error && /接口不存在|无效数据|404/.test(error.message)) {
      status.value = { pid: null, operation: '', error: '', bot: null }
    } else {
      status.value = null
      statusError.value = errorText(error)
    }
  }
  try {
    const fallback = await api<BotStatus>(apiUrl('status'))
    status.value = { pid: null, operation: '', error: '', bot: fallback }
    statusError.value = ''
  } catch (error) {
    statusError.value = errorText(error)
  }
}

export async function control(action: 'start' | 'stop' | 'restart') {
  try {
    await api(apiUrl('console/' + action), {})
    statusError.value = ''
    await loadStatus()
    return true
  } catch (error) {
    statusError.value = errorText(error)
    return false
  }
}
