<script setup lang="ts">
import { computed, nextTick, onMounted, onUnmounted, ref } from 'vue'
import AppIcon from '../components/AppIcon'
import LogTerminal from '../components/LogTerminal.vue'
import { api, apiUrl, errorText } from '../lib/api'
import { levelOf } from '../lib/format'
import { status } from '../lib/status'

const text = ref('')
const events = ref<string[]>([])
const query = ref('')
const level = ref('')
const paused = ref(false)
const follow = ref(true)
const error = ref('')
const loading = ref(false)
let timer: number | undefined

const levels = ['', 'INFO', 'WARN', 'ERROR', 'DEBUG']

const raw = computed(() => text.value.split(/\r?\n/).filter(line => line.trim().length))
const counts = computed(() => {
  const tally: Record<string, number> = { '': raw.value.length }
  for (const line of raw.value) {
    const value = levelOf(line)
    if (value) tally[value] = (tally[value] || 0) + 1
  }
  return tally
})
const filtered = computed(() => {
  const needle = query.value.trim().toLowerCase()
  return raw.value.filter(line => {
    if (level.value && levelOf(line) !== level.value) return false
    if (needle && !line.toLowerCase().includes(needle)) return false
    return true
  })
})
const view = computed(() => filtered.value.join('\n'))

async function load() {
  if (loading.value) return
  loading.value = true
  try {
    const result = await api<{ text: string; events?: string[] }>(
      apiUrl(status.value ? 'console/logs' : 'logs', { lines: 800 }),
    )
    text.value = result.text || ''
    events.value = result.events || []
    error.value = ''
  } catch (failure) {
    error.value = errorText(failure)
  } finally {
    loading.value = false
  }
}

function togglePause() {
  paused.value = !paused.value
  if (!paused.value) void load()
}

const jump = async () => {
  follow.value = false
  await nextTick()
  follow.value = true
}

onMounted(async () => {
  await load()
  timer = window.setInterval(() => { if (!paused.value) void load() }, 2500)
})
onUnmounted(() => { if (timer) window.clearInterval(timer) })
</script>

<template>
  <div class="page page--fill">
    <div class="page-head">
      <div>
        <h1 class="page-title">实时日志</h1>
        <p class="page-sub">读取运行日志尾部 · 每 2.5 秒刷新 · {{ paused ? '已暂停' : '正在跟随' }}</p>
      </div>
      <div class="page-actions">
        <button class="btn btn--outline btn--sm" :disabled="loading" @click="load">
          <AppIcon name="refresh" :size="14" />刷新
        </button>
        <button class="btn" :class="paused ? 'btn--tonal' : 'btn--outline btn--sm'" :disabled="loading" @click="togglePause">
          <AppIcon :name="paused ? 'play' : 'pause'" :size="14" />{{ paused ? '继续跟随' : '暂停' }}
        </button>
        <button class="btn btn--outline btn--sm" title="滚动到最新" @click="jump">
          <AppIcon name="arrow-down" :size="14" />最新
        </button>
      </div>
    </div>

    <p v-if="error" class="banner banner--err">
      <span class="banner__icon"><AppIcon name="alert" :size="15" /></span>{{ error }}
    </p>

    <section class="card card--grow">
      <div class="card__head">
        <div class="search search--toolbar">
          <span class="search__icon"><AppIcon name="search" :size="15" /></span>
          <input v-model="query" class="input" type="search" placeholder="筛选日志内容、模块或时间" aria-label="筛选日志" />
        </div>
        <div class="inline">
          <div class="segmented" role="group" aria-label="日志级别">
            <button v-for="item in levels" :key="item" :class="{ 'is-active': level === item }" @click="level = item">
              {{ item || '全部' }}<span v-if="counts[item]" class="faint">{{ counts[item] }}</span>
            </button>
          </div>
          <button class="switch" :aria-pressed="follow" @click="follow = !follow">
            <span class="switch__track"><span class="switch__knob"></span></span>自动滚动
          </button>
        </div>
      </div>
      <div class="card__body">
        <LogTerminal
          :text="view"
          variant="tall"
          :follow="follow && !paused"
          :label="'sesamebot.log · ' + (events.length ? '控制台托管' : '直接读取')"
          :empty="raw.length ? '没有匹配当前筛选条件的日志' : '暂无日志输出'"
        />
      </div>
      <div class="card__foot">
        <span class="card__sub">共 {{ raw.length }} 行 · 当前显示 {{ filtered.length }} 行</span>
        <span class="card__sub mono">{{ events.length ? events[events.length - 1] : '等待启动器记录' }}</span>
      </div>
    </section>
  </div>
</template>
