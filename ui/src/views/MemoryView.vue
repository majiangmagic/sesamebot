<script setup lang="ts">
import { computed, onMounted, ref } from 'vue'
import AppIcon from '../components/AppIcon'
import { api, apiUrl, errorText } from '../lib/api'
import { askConfirm } from '../lib/dialog'
import { date } from '../lib/format'
import { notify } from '../lib/toast'

type Person = { qq: string; name?: string; profile?: string }
type Event = { id: number; text: string; created_at: number; importance: number; indexed: boolean }
type Video = { id: number; title?: string; summary: string; link: string; watched_at: number }
type Edge = { a: string; b: string; kind: string; weight: number }
type Row = { key: string; title: string; text: string; deletion?: string; body?: Record<string, string> }

const kinds = [
  { value: 'events', label: '事件' },
  { value: 'persons', label: '人物' },
  { value: 'graph', label: '关系' },
  { value: 'videos', label: '视频' },
  { value: 'recall', label: '语义召回' },
] as const

type Kind = typeof kinds[number]['value']

const kind = ref<Kind>('events')
const query = ref('')
const group = ref('')
const rows = ref<Row[]>([])
const total = ref(0)
const offset = ref(0)
const counts = ref<Record<string, number>>({})
const busy = ref(false)
const error = ref('')
const message = ref('')
const limit = 25

const paged = computed(() => kind.value !== 'recall' && kind.value !== 'graph')
const summary = [
  ['event', '事件'], ['person', '人物'], ['relation', '关系'], ['video', '视频'], ['pending', '待总结'],
]

const memory = (route: string, params?: Record<string, string | number>) => apiUrl('plugins/memory/' + route, params)

async function loadMemory() {
  const params = {
    q: query.value.trim(),
    group: kind.value === 'recall' ? group.value.trim() : '',
    limit,
    offset: offset.value,
  }
  const url = memory(kind.value, params)
  switch (kind.value) {
    case 'events': {
      const result = await api<{ rows: Event[]; total: number }>(url)
      rows.value = result.rows.map(item => ({
        key: String(item.id),
        title: date(item.created_at) + ' · 重要度 ' + item.importance + (item.indexed ? '' : ' · 待索引'),
        text: item.text,
        deletion: 'delete_event',
        body: { id: String(item.id) },
      }))
      total.value = result.total
      break
    }
    case 'persons': {
      const result = await api<{ rows: Person[]; total: number }>(url)
      rows.value = result.rows.map(item => ({
        key: item.qq,
        title: (item.name || '未命名') + ' · ' + item.qq,
        text: item.profile || '',
        deletion: 'delete_person',
        body: { qq: item.qq },
      }))
      total.value = result.total
      break
    }
    case 'videos': {
      const result = await api<{ rows: Video[]; total: number }>(url)
      rows.value = result.rows.map(item => ({
        key: String(item.id),
        title: (item.title || '无标题') + ' · ' + date(item.watched_at),
        text: [item.summary, item.link].filter(Boolean).join('\n'),
        deletion: 'delete_video',
        body: { id: String(item.id) },
      }))
      total.value = result.total
      break
    }
    case 'graph': {
      const result = await api<{ nodes: Person[]; edges: Edge[] }>(url)
      const names = new Map(result.nodes.map(item => [item.qq, item.name]))
      const label = (qq: string) => [names.get(qq), qq].filter(Boolean).join(' ')
      const labels: Record<string, string> = { close: '亲近', admin: '管理', hate: '讨厌' }
      const needle = query.value.trim().toLowerCase()
      rows.value = result.edges
        .slice()
        .sort((a, b) => b.weight - a.weight)
        .map(edge => ({
          key: [edge.a, edge.b, edge.kind].join('/'),
          title: label(edge.a) + (edge.kind === 'admin' ? ' → ' : ' ↔ ') + label(edge.b),
          text: (labels[edge.kind] || edge.kind) + ' · 权重 ' + edge.weight,
        }))
        .filter(row => (row.title + row.text).toLowerCase().includes(needle))
      break
    }
    case 'recall': {
      const result = await api<{ text: string }>(url)
      rows.value = [{ key: 'recall', title: '召回结果', text: result.text }]
      break
    }
  }
}

async function load() {
  const stats = await api<{ counts: Record<string, number> }>(memory('stats'))
  counts.value = stats.counts
  await loadMemory()
  if (paged.value && !rows.value.length && offset.value && offset.value >= total.value) {
    offset.value = Math.max(0, Math.ceil(total.value / limit) - 1) * limit
    await loadMemory()
  }
}

async function run(work: () => Promise<void>) {
  if (busy.value) return
  busy.value = true
  error.value = ''
  message.value = ''
  try { await work() }
  catch (failure) { error.value = errorText(failure) }
  finally { busy.value = false }
}

const search = () => run(async () => { offset.value = 0; await load() })
const shift = (amount: number) => run(async () => { offset.value += amount; await load() })

function change(route: string, body: object, confirmText?: string) {
  void run(async () => {
    if (confirmText && !(await askConfirm({ title: confirmText, confirm: '删除', danger: true }))) return
    const result = await api<{ indexed?: number; embedded?: number }>(memory(route), body)
    await load()
    message.value = route === 'reindex' ? '已补齐 ' + (result.embedded ?? result.indexed ?? 0) + ' 条向量' : '操作完成'
  })
}

onMounted(() => { void run(load) })
</script>

<template>
  <div class="page">
    <div class="page-head">
      <div>
        <h1 class="page-title">长期记忆</h1>
        <p class="page-sub">事件、人物、关系与视频摘要都保存在本地向量库中</p>
      </div>
      <div class="page-actions">
        <button class="btn btn--outline btn--sm" :disabled="busy" @click="change('reindex', {})">
          <AppIcon name="refresh" :size="14" />补齐向量
        </button>
      </div>
    </div>

    <p v-if="error" class="banner banner--err">
      <span class="banner__icon"><AppIcon name="alert" :size="15" /></span>{{ error }}
    </p>
    <p v-else-if="message" class="banner banner--ok">
      <span class="banner__icon"><AppIcon name="check" :size="15" /></span>{{ message }}
    </p>

    <div class="grid grid--2">
      <section class="card">
        <div class="card__head">
          <h2 class="card__title">记忆统计</h2>
          <span class="card__sub">按记录类型</span>
        </div>
        <div class="card__body">
          <div class="inline">
            <span v-for="[key, label] in summary" :key="key" class="chip chip--muted">{{ label }} {{ counts[key] ?? 0 }}</span>
          </div>
        </div>
      </section>

      <section class="card">
        <div class="card__head">
          <h2 class="card__title">检索</h2>
          <span class="card__sub">{{ kinds.find(item => item.value === kind)?.label }}</span>
        </div>
        <form class="card__body" @submit.prevent="search">
          <div class="tabs">
            <button
              v-for="item in kinds"
              :key="item.value"
              class="tab"
              :class="{ 'is-active': kind === item.value }"
              type="button"
              @click="kind = item.value; search()"
            >{{ item.label }}</button>
          </div>
          <div class="inline">
            <div class="search grow">
              <span class="search__icon"><AppIcon name="search" :size="15" /></span>
              <input v-model="query" class="input" type="search" :placeholder="kind === 'recall' ? '想回忆什么' : '筛选记录'" />
            </div>
            <input v-if="kind === 'recall'" v-model="group" class="input input--mono w-150" inputmode="numeric" placeholder="群号，可留空" />
            <button class="btn btn--primary" type="submit" :disabled="busy">查询</button>
          </div>
        </form>
      </section>
    </div>

    <section class="card">
      <div class="card__head">
        <h2 class="card__title">记录<span class="count">{{ rows.length }}</span></h2>
        <span class="card__sub">{{ paged ? '第 ' + (Math.floor(offset / limit) + 1) + ' / ' + Math.max(1, Math.ceil(total / limit)) + ' 页' : '不分页' }}</span>
      </div>
      <div class="rows">
        <article v-for="item in rows" :key="item.key" class="row">
          <div class="row__main">
            <div class="row__title">{{ item.title }}</div>
            <p v-if="item.text" class="row__desc record-text">{{ item.text }}</p>
          </div>
          <div v-if="item.body" class="row__actions">
            <button v-if="kind === 'persons'" class="btn btn--outline btn--sm" :disabled="busy" @click="change('rebuild_person', item.body!)">
              重建档案
            </button>
            <button v-if="item.deletion" class="btn btn--danger btn--sm" :disabled="busy"
              @click="change(item.deletion, item.body!, kind === 'persons' ? '删除人物及相关关系？' : '删除这条记录？')">
              <AppIcon name="trash" :size="13" />
            </button>
          </div>
        </article>
        <div v-if="!rows.length && !busy" class="empty">
          <span class="empty__icon"><AppIcon name="database" :size="18" /></span>
          <span>暂无匹配记录</span>
        </div>
      </div>
      <div v-if="paged" class="card__foot">
        <button class="btn btn--outline btn--sm" :disabled="busy || offset === 0" @click="shift(-limit)">上一页</button>
        <span class="card__sub">{{ offset + 1 }} – {{ Math.min(offset + limit, total) }} / 共 {{ total }}</span>
        <button class="btn btn--outline btn--sm" :disabled="busy || offset + limit >= total" @click="shift(limit)">下一页</button>
      </div>
    </section>
  </div>
</template>

<style scoped>
.record-text { white-space: pre-wrap; }
.grow { flex: 1 1 auto; }
</style>
