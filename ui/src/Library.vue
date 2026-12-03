<script setup lang="ts">
import { computed, onMounted, ref } from 'vue'
import { api, apiUrl, date, errorText } from './api'

const props = defineProps<{ page: 'memes' | 'memory' }>()
type Meme = { id: string; caption: string; tags: string[]; category: string; animated: boolean; has_vector: boolean }
type MemeEdit = { entry: Meme; caption: string; tags: string }
type Event = { id: number; text: string; created_at: number; importance: number; indexed: boolean }
type Person = { qq: string; name?: string; profile?: string }
type Video = { id: number; title?: string; summary: string; link: string; watched_at: number }
type Edge = { a: string; b: string; kind: string; weight: number }
type Rows<T> = { rows: T[]; total: number }
type MemoryKind = 'events' | 'persons' | 'graph' | 'videos' | 'recall'
type MemoryRow = { key: string; title: string; text: string; deletion?: string; body?: Record<string, string> }

const query = ref('')
const group = ref('')
const kind = ref<MemoryKind>('events')
const animated = ref(false)
const message = ref('')
const error = ref('')
const busy = ref(false)
const memes = ref<MemeEdit[]>([])
const rows = ref<MemoryRow[]>([])
const total = ref(0)
const offset = ref(0)
const limit = 25
const stats = ref<Record<string, number>>({})
const paged = computed(() => kind.value !== 'recall' && kind.value !== 'graph')
const visibleMemes = computed(() => memes.value.filter(({ entry }) =>
  [entry.caption, entry.id, ...entry.tags].join(' ').toLowerCase().includes(query.value.toLowerCase())))
const memoryStats = [
  ['event', '事件'], ['person', '人物'], ['relation', '关系'], ['video', '视频'], ['pending', '待总结'],
]

function plugin(route: string, params?: Record<string, string | number>) {
  return apiUrl('plugins/' + (props.page === 'memes' ? 'meme' : 'memory') + '/' + route, params)
}
function image(route: string, id: string) {
  const token = sessionStorage.getItem('sesame-console-token')
  return plugin(route, token ? { id, token } : { id })
}

async function loadMemory() {
  const request = { q: query.value.trim(), group: kind.value === 'recall' ? group.value.trim() : '', limit, offset: offset.value }
  const catalog = plugin(kind.value, request)
  switch (kind.value) {
    case 'events': {
      const result = await api<Rows<Event>>(catalog)
      rows.value = result.rows.map(item => ({
        key: String(item.id), title: date(item.created_at) + ' · 重要度 ' + item.importance + (item.indexed ? '' : ' · 待索引'),
        text: item.text, deletion: 'delete_event', body: { id: String(item.id) },
      }))
      total.value = result.total
      break
    }
    case 'persons': {
      const result = await api<Rows<Person>>(catalog)
      rows.value = result.rows.map(item => ({
        key: item.qq, title: (item.name || '未命名') + ' · ' + item.qq, text: item.profile || '',
        deletion: 'delete_person', body: { qq: item.qq },
      }))
      total.value = result.total
      break
    }
    case 'videos': {
      const result = await api<Rows<Video>>(catalog)
      rows.value = result.rows.map(item => ({
        key: String(item.id), title: (item.title || '无标题') + ' · ' + date(item.watched_at),
        text: [item.summary, item.link].filter(Boolean).join('\n'), deletion: 'delete_video', body: { id: String(item.id) },
      }))
      total.value = result.total
      break
    }
    case 'graph': {
      const { nodes, edges } = await api<{ nodes: Person[]; edges: Edge[] }>(catalog)
      const names = new Map(nodes.map(item => [item.qq, item.name]))
      const label = (qq: string) => [names.get(qq), qq].filter(Boolean).join(' ')
      const kinds: Record<string, string> = { close: '亲近', admin: '管理', hate: '讨厌' }
      rows.value = edges.sort((a, b) => b.weight - a.weight).map(edge => ({
        key: [edge.a, edge.b, edge.kind].join('/'),
        title: label(edge.a) + (edge.kind === 'admin' ? ' → ' : ' ↔ ') + label(edge.b),
        text: (kinds[edge.kind] || edge.kind) + ' · ' + edge.weight,
      })).filter(row => (row.title + row.text).toLowerCase().includes(request.q.toLowerCase()))
      break
    }
    case 'recall': {
      const result = await api<{ text: string }>(catalog)
      rows.value = [{ key: 'recall', title: '召回结果', text: result.text }]
      break
    }
  }
}

async function load() {
  if (props.page === 'memes') {
    const result = await api<{ entries: Meme[]; total: number; with_vector: number }>(plugin('list'))
    memes.value = result.entries.map(entry => ({ entry, caption: entry.caption, tags: entry.tags.join(', ') }))
    total.value = result.total
    stats.value = { with_vector: result.with_vector }
  } else {
    const result = await api<{ counts: Record<string, number> }>(plugin('stats'))
    stats.value = result.counts
    await loadMemory()
    if (paged.value && !rows.value.length && offset.value && offset.value >= total.value) {
      offset.value = Math.max(0, Math.ceil(total.value / limit) - 1) * limit
      await loadMemory()
    }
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

function search() {
  void run(async () => { offset.value = 0; await load() })
}
function shift(amount: number) {
  void run(async () => { offset.value += amount; await load() })
}
function change(route: string, body: object, confirmText?: string) {
  if (confirmText && !window.confirm(confirmText)) return
  void run(async () => {
    const result = await api<{ indexed?: number; embedded?: number }>(plugin(route), body)
    await load()
    message.value = route === 'reindex' ? '已补齐 ' + (result.embedded ?? result.indexed ?? 0) + ' 条向量' : '操作完成'
  })
}
onMounted(() => { void run(load) })
</script>

<template>
  <section v-if="page === 'memes'" class="panel">
    <div class="panel-head toolbar">
      <input v-model="query" type="search" aria-label="筛选表情" placeholder="搜描述、标签或 ID" />
      <button :aria-pressed="animated" @click="animated = !animated">{{ animated ? '暂停动图' : '播放动图' }}</button>
      <button :disabled="busy" @click="change('reindex', {})">补齐向量</button>
      <button :disabled="busy" @click="run(load)">刷新</button>
    </div>
    <div class="section-content">
      <p class="muted">{{ total }} 张表情 · {{ stats.with_vector ?? 0 }} 张已索引</p>
      <p v-if="error || message || busy" role="status" class="notice" :class="{ error }">{{ error || message || '处理中…' }}</p>
      <div class="meme-grid">
        <form v-for="item in visibleMemes" :key="item.entry.id" class="meme"
          @submit.prevent="change('update', { id: item.entry.id, caption: item.caption, tags: item.tags })">
          <img :src="image(item.entry.animated && animated ? 'file' : 'thumb', item.entry.id)" :alt="item.entry.caption || '表情'" loading="lazy" />
          <small>{{ item.entry.category }} · {{ item.entry.id }} · {{ item.entry.has_vector ? '已索引' : '待索引' }}</small>
          <textarea v-model="item.caption" rows="2" aria-label="表情说明" required />
          <input v-model="item.tags" aria-label="标签" placeholder="标签，以逗号分隔" />
          <div class="actions">
            <a class="text-link" :href="image('file', item.entry.id)" target="_blank" rel="noopener">{{ item.entry.animated ? '动图' : '原图' }}</a>
            <button type="submit" :disabled="busy">保存</button>
            <button class="danger" type="button" :disabled="busy" @click="change('delete', { id: item.entry.id }, '删除这张表情？')">删除</button>
          </div>
        </form>
      </div>
      <p class="empty" v-if="!visibleMemes.length && !busy && !error">暂无匹配表情</p>
    </div>
  </section>

  <section v-else class="panel">
    <form class="panel-head toolbar" @submit.prevent="search">
      <select v-model="kind" :disabled="busy" aria-label="记录类型" @change="search">
        <option value="events">事件</option><option value="persons">人物</option><option value="graph">关系</option>
        <option value="videos">视频</option><option value="recall">语义召回</option>
      </select>
      <input v-model="query" type="search" aria-label="查询记忆" :placeholder="kind === 'recall' ? '想回忆什么' : '筛选记录'" />
      <input v-if="kind === 'recall'" v-model="group" inputmode="numeric" aria-label="群号" placeholder="群号，可留空" />
      <button class="primary" type="submit" :disabled="busy">查询</button>
      <button type="button" :disabled="busy" @click="change('reindex', {})">补齐向量</button>
    </form>
    <div class="section-content">
      <div class="chips"><span v-for="[key, label] in memoryStats" :key="key">{{ label }} {{ stats[key] ?? 0 }}</span></div>
      <p v-if="error || message || busy" role="status" class="notice" :class="{ error }">{{ error || message || '处理中…' }}</p>
      <article class="record" v-for="item in rows" :key="item.key">
        <strong>{{ item.title }}</strong><p v-if="item.text">{{ item.text }}</p>
        <div class="actions" v-if="item.body">
          <button v-if="kind === 'persons'" :disabled="busy" @click="change('rebuild_person', item.body!)">重建人物档案</button>
          <button v-if="item.deletion" :disabled="busy" class="danger"
            @click="change(item.deletion, item.body!, kind === 'persons' ? '删除人物及相关关系？' : '删除这条记录？')">删除</button>
        </div>
      </article>
      <p class="empty" v-if="!rows.length && !busy && !error">暂无匹配记录</p>
      <div class="actions pagination" v-if="paged">
        <button :disabled="busy || offset === 0" @click="shift(-limit)">上一页</button>
        <span>{{ Math.floor(offset / limit) + 1 }} / {{ Math.max(1, Math.ceil(total / limit)) }}</span>
        <button :disabled="busy || offset + limit >= total" @click="shift(limit)">下一页</button>
      </div>
    </div>
  </section>
</template>
