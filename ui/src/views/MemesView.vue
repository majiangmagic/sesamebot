<script setup lang="ts">
import { computed, onMounted, ref } from 'vue'
import AppIcon from '../components/AppIcon'
import { api, apiUrl, errorText, pluginImage } from '../lib/api'
import { askConfirm } from '../lib/dialog'
import { notify } from '../lib/toast'

type Meme = { id: string; caption: string; tags: string[]; category: string; animated: boolean; has_vector: boolean }
type Edit = { entry: Meme; caption: string; tags: string }

const memes = ref<Edit[]>([])
const total = ref(0)
const withVector = ref(0)
const query = ref('')
const playAnimated = ref(false)
const busy = ref(false)
const error = ref('')
const message = ref('')

const visible = computed(() => {
  const needle = query.value.trim().toLowerCase()
  if (!needle) return memes.value
  return memes.value.filter(({ entry }) => [entry.caption, entry.id, ...entry.tags].join(' ').toLowerCase().includes(needle))
})

const fileUrl = (entry: Meme) => pluginImage('meme', entry.animated && playAnimated.value ? 'file' : 'thumb', entry.id)

async function run(work: () => Promise<void>) {
  if (busy.value) return
  busy.value = true
  error.value = ''
  message.value = ''
  try { await work() }
  catch (failure) { error.value = errorText(failure) }
  finally { busy.value = false }
}

const load = () => run(async () => {
  const result = await api<{ entries: Meme[]; total: number; with_vector: number }>(apiUrl('plugins/meme/list'))
  memes.value = result.entries.map(entry => ({ entry, caption: entry.caption, tags: entry.tags.join(', ') }))
  total.value = result.total
  withVector.value = result.with_vector
})

const save = (item: Edit) => run(async () => {
  await api(apiUrl('plugins/meme/update'), { id: item.entry.id, caption: item.caption, tags: item.tags })
  message.value = '已更新「' + item.entry.id + '」'
  await load()
})

const remove = (item: Edit) => run(async () => {
  const confirmed = await askConfirm({
    title: '删除这张表情？',
    text: item.entry.caption || item.entry.id,
    confirm: '删除',
    danger: true,
  })
  if (!confirmed) return
  await api(apiUrl('plugins/meme/delete'), { id: item.entry.id })
  notify('已删除表情', 'ok')
  await load()
})

const reindex = () => run(async () => {
  const result = await api<{ indexed?: number; embedded?: number }>(apiUrl('plugins/meme/reindex'), {})
  message.value = '已补齐 ' + (result.embedded ?? result.indexed ?? 0) + ' 条向量'
  await load()
})

onMounted(() => { void load() })
</script>

<template>
  <div class="page">
    <div class="page-head">
      <div>
        <h1 class="page-title">表情库</h1>
        <p class="page-sub">{{ total }} 张表情 · {{ withVector }} 张已建立向量索引</p>
      </div>
      <div class="page-actions">
        <div class="search">
          <span class="search__icon"><AppIcon name="search" :size="15" /></span>
          <input v-model="query" class="input" type="search" placeholder="搜描述、标签或 ID" aria-label="搜索表情" />
        </div>
        <button class="btn btn--outline btn--sm" :aria-pressed="playAnimated" @click="playAnimated = !playAnimated">
          <AppIcon :name="playAnimated ? 'pause' : 'play'" :size="14" />{{ playAnimated ? '暂停动图' : '播放动图' }}
        </button>
        <button class="btn btn--outline btn--sm" :disabled="busy" @click="reindex">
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

    <section class="card">
      <div class="card__head">
        <h2 class="card__title">表情素材<span class="count">{{ visible.length }}</span></h2>
        <span class="card__sub">说明与标签会参与语义检索</span>
      </div>
      <div class="card__body">
        <div v-if="visible.length" class="meme-grid">
          <form v-for="item in visible" :key="item.entry.id" class="meme" @submit.prevent="save(item)">
            <div class="meme__frame">
              <img :src="fileUrl(item.entry)" :alt="item.entry.caption || '表情'" loading="lazy" />
            </div>
            <div class="meme__meta">
              <span class="chip chip--muted">{{ item.entry.category || '未分类' }}</span>
              <span class="mono ellipsis">{{ item.entry.id }}</span>
              <span class="chip" :class="item.entry.has_vector ? 'chip--ok' : ''">{{ item.entry.has_vector ? '已索引' : '待索引' }}</span>
            </div>
            <textarea v-model="item.caption" class="textarea" rows="2" aria-label="表情说明" required />
            <input v-model="item.tags" class="input" aria-label="标签" placeholder="标签，以逗号分隔" />
            <div class="meme__actions">
              <a class="btn btn--ghost btn--sm" :href="pluginImage('meme', 'file', item.entry.id)" target="_blank" rel="noopener">
                <AppIcon name="external" :size="13" />原图
              </a>
              <span class="toolbar__spacer"></span>
              <button class="btn btn--outline btn--sm" type="submit" :disabled="busy">保存</button>
              <button class="btn btn--danger btn--sm" type="button" :disabled="busy" @click="remove(item)">
                <AppIcon name="trash" :size="13" />
              </button>
            </div>
          </form>
        </div>
        <div v-else-if="!busy" class="empty">
          <span class="empty__icon"><AppIcon name="image" :size="18" /></span>
          <span>{{ query ? '没有匹配的表情' : '表情库还是空的' }}</span>
        </div>
      </div>
    </section>
  </div>
</template>
