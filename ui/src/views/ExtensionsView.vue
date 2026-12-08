<script setup lang="ts">
import { computed, onMounted, ref } from 'vue'
import AppIcon from '../components/AppIcon'
import { api, apiUrl, errorText } from '../lib/api'

type Plugin = { name: string }
type Tool = { name: string; description: string }

const plugins = ref<Plugin[]>([])
const tools = ref<Tool[]>([])
const query = ref('')
const expanded = ref('')
const error = ref('')
const loading = ref(false)

const visibleTools = computed(() => {
  const needle = query.value.trim().toLowerCase()
  if (!needle) return tools.value
  return tools.value.filter(tool => (tool.name + ' ' + tool.description).toLowerCase().includes(needle))
})
const visiblePlugins = computed(() => {
  const needle = query.value.trim().toLowerCase()
  if (!needle) return plugins.value
  return plugins.value.filter(plugin => plugin.name.toLowerCase().includes(needle))
})

async function load() {
  loading.value = true
  error.value = ''
  try {
    const [pluginList, toolList] = await Promise.all([
      api<{ items: Plugin[] }>(apiUrl('plugins')),
      api<{ items: Tool[] }>(apiUrl('tools')),
    ])
    plugins.value = pluginList.items
    tools.value = toolList.items
  } catch (failure) {
    error.value = errorText(failure)
  } finally {
    loading.value = false
  }
}

onMounted(() => { void load() })
</script>

<template>
  <div class="page">
    <div class="page-head">
      <div>
        <h1 class="page-title">插件与工具</h1>
        <p class="page-sub">插件由框架加载，对外暴露为模型可调用的工具函数</p>
      </div>
      <div class="page-actions">
        <div class="search">
          <span class="search__icon"><AppIcon name="search" :size="15" /></span>
          <input v-model="query" class="input" type="search" placeholder="搜索插件或工具" aria-label="搜索插件或工具" />
        </div>
        <button class="btn btn--outline" :disabled="loading" @click="load">
          <AppIcon name="refresh" :size="15" />刷新
        </button>
      </div>
    </div>

    <p v-if="error" class="banner banner--err">
      <span class="banner__icon"><AppIcon name="alert" :size="15" /></span>{{ error }}
    </p>

    <section class="card">
      <div class="card__head">
        <h2 class="card__title">已加载插件<span class="count">{{ plugins.length }}</span></h2>
        <span class="card__sub">来自 plugins 目录</span>
      </div>
      <div class="card__body">
        <div v-if="visiblePlugins.length" class="plugin-grid">
          <article v-for="plugin in visiblePlugins" :key="plugin.name" class="plugin-tile">
            <span class="stat__icon"><AppIcon name="blocks" :size="16" /></span>
            <div class="plugin-tile__body">
              <strong class="ellipsis">{{ plugin.name }}</strong>
              <span class="session-item__meta">框架已加载</span>
            </div>
            <span class="dot dot--ok"></span>
          </article>
        </div>
        <div v-else-if="!loading" class="empty">
          <span class="empty__icon"><AppIcon name="blocks" :size="18" /></span>
          <span>{{ query ? '没有匹配的插件' : '当前没有已加载的插件' }}</span>
        </div>
      </div>
    </section>

    <section class="card">
      <div class="card__head">
        <h2 class="card__title">可用工具<span class="count">{{ visibleTools.length }}</span></h2>
        <span class="card__sub">点击工具查看完整描述</span>
      </div>
      <div class="rows">
        <button
          v-for="tool in visibleTools"
          :key="tool.name"
          class="tool-row"
          :aria-expanded="expanded === tool.name"
          @click="expanded = expanded === tool.name ? '' : tool.name"
        >
          <span class="stat__icon"><AppIcon name="package" :size="15" /></span>
          <span class="row__main">
            <span class="row__title mono">{{ tool.name }}</span>
            <span class="row__desc" :class="{ 'clamp-2': expanded !== tool.name }">{{ tool.description || '（无描述）' }}</span>
          </span>
          <span class="row__actions">
            <AppIcon :name="expanded === tool.name ? 'chevron-up' : 'chevron-down'" :size="16" />
          </span>
        </button>
        <div v-if="!visibleTools.length && !loading" class="empty">
          <span class="empty__icon"><AppIcon name="package" :size="18" /></span>
          <span>{{ query ? '没有匹配的工具' : '当前没有注册任何工具' }}</span>
        </div>
      </div>
      <div class="card__foot">
        <span class="card__sub">工具描述会直接进入模型的函数调用上下文</span>
        <span class="card__sub">{{ plugins.length }} 个插件 · {{ tools.length }} 个工具</span>
      </div>
    </section>
  </div>
</template>

<style scoped>
.plugin-grid { display: grid; grid-template-columns: repeat(auto-fill, minmax(212px, 1fr)); gap: 10px; }
.plugin-tile {
  display: flex;
  align-items: center;
  gap: 10px;
  padding: 11px 12px;
  border: 1px solid rgb(var(--line) / 9%);
  border-radius: var(--r-md);
  background: rgb(var(--surface));
  min-width: 0;
}
.plugin-tile__body { display: grid; gap: 3px; min-width: 0; flex: 1 1 auto; }
.plugin-tile__body strong { font-size: 13px; font-weight: 650; }
.tool-row {
  display: flex;
  align-items: flex-start;
  gap: 12px;
  width: 100%;
  padding: 11px 16px;
  border: 0;
  border-bottom: 1px solid rgb(var(--line) / 7%);
  background: transparent;
  text-align: left;
  cursor: pointer;
  min-width: 0;
}
.tool-row:last-child { border-bottom: 0; }
.tool-row:hover { background: rgb(var(--surface-2) / 60%); }
</style>
