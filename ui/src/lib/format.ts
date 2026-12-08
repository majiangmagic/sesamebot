const pad = (value: number) => String(value).padStart(2, '0')

/** 秒级时间戳 → 2026-12-08 19:00 */
export function date(seconds: number) {
  if (!seconds) return '—'
  const time = new Date(seconds * 1000)
  return time.toLocaleString('zh-CN', { hour12: false, month: '2-digit', day: '2-digit', hour: '2-digit', minute: '2-digit' })
}

/** 秒级时间戳 → 12-08 19:00:31 */
export function dateTime(seconds: number) {
  if (!seconds) return '—'
  return new Date(seconds * 1000).toLocaleString('zh-CN', { hour12: false })
}

/** 秒 → 2 天 4 小时 / 3 小时 12 分 / 5 分 08 秒 */
export function uptime(seconds: number) {
  if (!seconds || seconds < 0) return '—'
  const days = Math.floor(seconds / 86400)
  const hours = Math.floor(seconds / 3600) % 24
  const minutes = Math.floor(seconds / 60) % 60
  if (days) return days + ' 天 ' + hours + ' 小时'
  if (hours) return hours + ' 小时 ' + minutes + ' 分'
  if (minutes) return minutes + ' 分 ' + pad(seconds % 60) + ' 秒'
  return seconds + ' 秒'
}

/** 相对时间，用于会话列表 */
export function relative(seconds: number) {
  if (!seconds) return '—'
  const diff = Math.max(0, Math.floor(Date.now() / 1000) - seconds)
  if (diff < 60) return '刚刚'
  if (diff < 3600) return Math.floor(diff / 60) + ' 分钟前'
  if (diff < 86400) return Math.floor(diff / 3600) + ' 小时前'
  if (diff < 86400 * 7) return Math.floor(diff / 86400) + ' 天前'
  return date(seconds)
}

export function bytes(value: number) {
  if (!value) return '0 B'
  if (value < 1024) return value + ' B'
  if (value < 1024 * 1024) return (value / 1024).toFixed(1) + ' KB'
  return (value / 1024 / 1024).toFixed(1) + ' MB'
}

export type LogLine = {
  time: string
  level: '' | 'DEBUG' | 'INFO' | 'WARN' | 'ERROR' | 'TRACE'
  module: string
  message: string
  tone: 'debug' | 'info' | 'warn' | 'error' | 'plain'
}

const LINE = /^(\d{4}-\d{2}-\d{2}) (\d{2}:\d{2}:\d{2}(?:\.\d+)?) \[(\w+)\s*\]\s*(?:\[([^\]]+)\]\s*)?(.*)$/

/** 解析 C++ 日志器的文本行；不匹配的行原样作为纯文本展示。 */
export function parseLogLine(raw: string): LogLine {
  const match = LINE.exec(raw)
  if (!match) return { time: '', level: '', module: '', message: raw, tone: 'plain' }
  const level = (match[3] || '').toUpperCase()
  let tone: LogLine['tone'] = 'info'
  if (level === 'DEBUG' || level === 'TRACE') tone = 'debug'
  else if (level === 'WARN' || level === 'WARNING') tone = 'warn'
  else if (level === 'ERROR' || level === 'FATAL') tone = 'error'
  return {
    time: match[2],
    level: level as LogLine['level'],
    module: match[4] || '',
    message: match[5] || '',
    tone,
  }
}

export function levelOf(raw: string) {
  const match = /\[(DEBUG|TRACE|INFO|WARN|WARNING|ERROR|FATAL)\s*\]/.exec(raw)
  return match ? match[1].toUpperCase() : ''
}

export const initials = (text: string) => {
  const clean = (text || '').replace(/\s+/g, '')
  if (!clean) return '·'
  return clean.slice(0, 2)
}

/** 稳定地把字符串映射到 1..4 号色调，避免每次刷新颜色跳动。 */
export function toneOf(text: string) {
  let hash = 0
  for (let index = 0; index < text.length; index++) hash = (hash * 31 + text.charCodeAt(index)) % 100000
  return 'avatar--tone-' + (hash % 4 + 1)
}
