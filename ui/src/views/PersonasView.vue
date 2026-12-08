<script setup lang="ts">
import { computed, onMounted, ref } from 'vue'
import AppIcon from '../components/AppIcon'
import { askConfirm } from '../lib/dialog'
import { api, apiUrl, errorText } from '../lib/api'
import { bytes } from '../lib/format'
import { notify } from '../lib/toast'

type Card = { name: string; active: boolean; preview?: string; lines?: number; sizeBytes?: number }

const cards = ref<Card[]>([])
const directory = ref('')
const activeName = ref('')
const current = ref('')
const name = ref('')
const content = ref('')
const busy = ref(false)
const error = ref('')
const message = ref('')

const editing = computed(() => Boolean(current.value))
const size = computed(() => new Blob([content.value]).size)

async function detail(card: string) {
  const data = await api<{ name: string; content: string }>(apiUrl('persona', { name: card }))
  current.value = data.name
  name.value = data.name
  content.value = data.content
}

async function loadCards() {
  const data = await api<{ items: Card[]; active: string; directory?: string }>(apiUrl('personas'))
  cards.value = data.items
  activeName.value = data.active
  directory.value = data.directory || ''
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

function blank() {
  current.value = ''
  name.value = ''
  content.value = ''
  error.value = ''
  message.value = ''
}

function change(action: 'save' | 'switch' | 'delete') {
  void run(async () => {
    const card = name.value.trim()
    if (!card) throw new Error('请输入角色卡名称')
    if (action === 'delete') {
      const confirmed = await askConfirm({
        title: '删除角色卡「' + current.value + '」？',
        text: '文件会从 personas 目录移除，无法恢复。',
        confirm: '删除',
        danger: true,
      })
      if (!confirmed) return
      await api(apiUrl('persona/delete'), { name: current.value })
      blank()
    } else if (action === 'switch') {
      await api(apiUrl('personas/switch'), { name: current.value })
    } else {
      await api(apiUrl(current.value ? 'persona/save' : 'persona/create'), { name: card, content: content.value })
      await detail(card)
    }
    await loadCards()
    if (!current.value && activeName.value) await detail(activeName.value)
    message.value = action === 'delete' ? '已删除' : action === 'switch' ? '已设为当前角色' : '已保存'
    if (action !== 'delete') notify(message.value, 'ok')
  })
}

onMounted(() => {
  void run(async () => {
    await loadCards()
    const card = cards.value.find(item => item.name === activeName.value) ?? cards.value[0]
    if (card) await detail(card.name)
  })
})
</script>

<template>
  <div class="page">
    <div class="page-head">
      <div>
        <h1 class="page-title">角色卡</h1>
        <p class="page-sub">人设正文会作为系统提示词注入；切换后立即作用于新会话</p>
      </div>
      <div class="page-actions">
        <button class="btn btn--outline" :disabled="busy" @click="blank">
          <AppIcon name="plus" :size="15" />新建角色卡
        </button>
        <button class="btn btn--ghost btn--icon" title="重新加载" :disabled="busy" @click="run(async () => { await loadCards(); if (current) await detail(current) })">
          <AppIcon name="refresh" :size="16" />
        </button>
      </div>
    </div>

    <div class="grid grid--panel">
      <section class="card">
        <div class="card__head">
          <h2 class="card__title">全部角色卡<span class="count">{{ cards.length }}</span></h2>
        </div>
        <div class="rows">
          <button
            v-for="card in cards"
            :key="card.name"
            class="persona-item"
            :class="{ 'is-active': current === card.name }"
            :disabled="busy"
            @click="run(() => detail(card.name))"
          >
            <span class="persona-item__top">
              <span class="persona-item__name">{{ card.name }}</span>
              <span v-if="card.name === activeName" class="chip chip--ok">启用中</span>
            </span>
            <span class="persona-item__preview clamp-2">{{ card.preview || '（空白角色卡）' }}</span>
            <span class="session-item__meta">
              <span>{{ card.lines || 1 }} 行</span>
              <span>·</span>
              <span>{{ bytes(card.sizeBytes || 0) }}</span>
            </span>
          </button>
          <div v-if="!cards.length" class="empty">
            <span class="empty__icon"><AppIcon name="user" :size="18" /></span>
            <span>还没有角色卡，点右上角新建一张</span>
          </div>
        </div>
        <div class="card__foot">
          <span class="card__sub nowrap">存放目录</span>
          <span class="card__sub mono ellipsis" :title="directory">{{ directory || 'personas' }}</span>
        </div>
      </section>

      <section class="card">
        <div class="card__head">
          <h2 class="card__title">
            {{ editing ? current : '新角色卡' }}
            <span v-if="editing && current === activeName" class="chip chip--ok">当前启用</span>
          </h2>
          <span class="card__sub">{{ bytes(size) }}</span>
        </div>
        <form class="card__body editor" @submit.prevent="change('save')">
          <div class="field">
            <label class="field__label" for="persona-name">名称</label>
            <input
              id="persona-name"
              v-model="name"
              class="input"
              placeholder="角色卡名（不含扩展名）"
              :readonly="editing"
              required
            />
          </div>
          <div class="field">
            <label class="field__label" for="persona-content">人设正文</label>
            <textarea
              id="persona-content"
              v-model="content"
              class="textarea textarea--mono editor__body"
              placeholder="写下角色设定、说话风格、行为边界…"
              spellcheck="false"
            />
          </div>
          <div class="editor__actions">
            <button class="btn btn--primary" type="submit" :disabled="busy">
              <AppIcon name="check" :size="15" />保存
            </button>
            <button class="btn btn--tonal" type="button" :disabled="busy || !editing || current === activeName" @click="change('switch')">
              <AppIcon name="play" :size="14" />设为启用
            </button>
            <span class="toolbar__spacer"></span>
            <button class="btn btn--danger" type="button" :disabled="busy || !editing" @click="change('delete')">
              <AppIcon name="trash" :size="14" />删除
            </button>
          </div>
          <p v-if="error" class="banner banner--err">
            <span class="banner__icon"><AppIcon name="alert" :size="15" /></span>{{ error }}
          </p>
          <p v-else-if="message" class="banner banner--ok">
            <span class="banner__icon"><AppIcon name="check" :size="15" /></span>{{ message }}
          </p>
        </form>
      </section>
    </div>
  </div>
</template>
