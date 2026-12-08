<script setup lang="ts">
import { computed, onMounted, onUnmounted, ref, watch } from 'vue'
import AppIcon from './components/AppIcon'
import ConfirmHost from './components/ConfirmHost.vue'
import ToastHost from './components/ToastHost.vue'
import ConsoleView from './views/ConsoleView.vue'
import DashboardView from './views/DashboardView.vue'
import ExtensionsView from './views/ExtensionsView.vue'
import MemesView from './views/MemesView.vue'
import MemoryView from './views/MemoryView.vue'
import PersonasView from './views/PersonasView.vue'
import ProvidersView from './views/ProvidersView.vue'
import SessionsView from './views/SessionsView.vue'
import SettingsView from './views/SettingsView.vue'
import { isDark, themeMode } from './lib/theme'
import { pollMs, rail } from './lib/prefs'
import { bot, loadStatus, statusLabel, statusTone } from './lib/status'

const views = {
  overview: DashboardView,
  logs: ConsoleView,
  sessions: SessionsView,
  tools: ExtensionsView,
  memes: MemesView,
  memory: MemoryView,
  models: ProvidersView,
  personas: PersonasView,
  settings: SettingsView,
}

type PageId = keyof typeof views
type NavItem = { id: PageId; label: string; icon: string }

const navigation: { group: string; items: NavItem[] }[] = [
  {
    group: '运行',
    items: [
      { id: 'overview', label: '概览', icon: 'dashboard' },
      { id: 'logs', label: '实时日志', icon: 'terminal' },
      { id: 'sessions', label: '会话记录', icon: 'chat' },
    ],
  },
  {
    group: '能力',
    items: [
      { id: 'tools', label: '插件与工具', icon: 'blocks' },
      { id: 'memes', label: '表情库', icon: 'image' },
      { id: 'memory', label: '长期记忆', icon: 'database' },
    ],
  },
  {
    group: '配置',
    items: [
      { id: 'models', label: '模型提供商', icon: 'cpu' },
      { id: 'personas', label: '角色卡', icon: 'user' },
      { id: 'settings', label: '偏好设置', icon: 'sliders' },
    ],
  },
]

function readRoute(): PageId {
  const id = location.hash.slice(1)
  return (id in views ? id : 'overview') as PageId
}

const page = ref<PageId>(readRoute())
const view = computed(() => views[page.value])
const current = computed(() => navigation.flatMap(group => group.items).find(item => item.id === page.value) ?? navigation[0].items[0])
const tone = computed(() => statusTone.value === 'ok' ? 'ok' : statusTone.value === 'warn' ? 'warn' : 'off')
const pluginBadge = computed(() => bot.value?.pluginCount ?? 0)

const sync = () => { page.value = readRoute() }
const flipTheme = () => { themeMode.value = isDark.value ? 'light' : 'dark' }

let timer: number | undefined
function schedule() {
  if (timer) window.clearInterval(timer)
  timer = window.setInterval(() => void loadStatus(), pollMs.value)
}

watch(page, value => { document.title = 'SesameBot 控制台 · ' + (navigation.flatMap(g => g.items).find(i => i.id === value)?.label || '') })
watch(pollMs, schedule)

onMounted(async () => {
  addEventListener('hashchange', sync)
  sync()
  document.title = 'SesameBot 控制台 · ' + current.value.label
  await loadStatus()
  schedule()
})

onUnmounted(() => {
  removeEventListener('hashchange', sync)
  if (timer) window.clearInterval(timer)
})
</script>

<template>
  <div class="app" :data-rail="rail ? 'true' : 'false'">
    <aside class="sidebar">
      <a class="side-brand" href="#overview" title="SesameBot 控制台">
        <span class="brand-mark">S</span>
        <span class="brand-text">
          <strong class="brand-name">SesameBot</strong>
          <span class="brand-sub">本机控制台</span>
        </span>
      </a>

      <nav class="side-nav">
        <div v-for="section in navigation" :key="section.group" class="nav-group">
          <p class="nav-group__title">{{ section.group }}</p>
          <a
            v-for="item in section.items"
            :key="item.id"
            class="nav-item"
            :class="{ 'is-active': item.id === page }"
            :href="'#' + item.id"
            :aria-current="item.id === page ? 'page' : undefined"
            :title="item.label"
          >
            <span class="nav-icon"><AppIcon :name="item.icon" :size="17" /></span>
            <span class="nav-label">{{ item.label }}</span>
            <span v-if="item.id === 'tools' && pluginBadge" class="nav-badge">{{ pluginBadge }}</span>
          </a>
        </div>
      </nav>

      <div class="side-foot">
        <div class="side-status" :title="statusLabel">
          <span class="dot" :class="tone === 'ok' ? 'dot--ok dot--pulse' : tone === 'warn' ? 'dot--warn' : ''"></span>
          <div class="side-status__text">
            <strong>{{ statusLabel }}</strong>
            <span>{{ bot?.model || '未加载模型' }}</span>
          </div>
        </div>
        <div class="side-foot-actions">
          <button class="btn btn--ghost btn--icon btn--sm" :title="rail ? '展开侧栏' : '收起侧栏'" @click="rail = !rail">
            <AppIcon :name="rail ? 'expand' : 'collapse'" :size="16" />
          </button>
          <button class="btn btn--ghost btn--icon btn--sm" :title="isDark ? '切换到浅色' : '切换到深色'" @click="flipTheme">
            <AppIcon :name="isDark ? 'sun' : 'moon'" :size="16" />
          </button>
        </div>
      </div>
    </aside>

    <main class="main">
      <header class="topbar">
        <div class="topbar-crumbs">
          <span>控制台</span>
          <span class="faint">/</span>
          <strong>{{ current.label }}</strong>
        </div>
        <span class="topbar-spacer"></span>
        <div class="topbar-actions">
          <span class="chip" :class="tone === 'ok' ? 'chip--ok' : tone === 'warn' ? 'chip--warn' : 'chip--muted'">
            <span class="dot" :class="tone === 'ok' ? 'dot--ok' : tone === 'warn' ? 'dot--warn' : ''"></span>
            {{ statusLabel }}
          </span>
          <button class="btn btn--ghost btn--icon" title="刷新状态" @click="loadStatus()">
            <AppIcon name="refresh" :size="17" />
          </button>
        </div>
      </header>

      <component :is="view" />
    </main>

    <ConfirmHost />
    <ToastHost />
  </div>
</template>
