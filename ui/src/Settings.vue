<script setup lang="ts">
import { onMounted, ref } from 'vue'
import { api, apiUrl, errorText } from './api'

const emit = defineEmits<{ changed: [] }>()
type Card = { name: string; active: boolean; preview?: string; lines?: number }
const cards = ref<Card[]>([])
const current = ref('')
const active = ref('')
const name = ref('')
const content = ref('')
const busy = ref(false)
const message = ref('')
const error = ref('')
const kind = ref('group')
const target = ref('')
const text = ref('')
const sendPending = ref(false)
const sendMessage = ref('')
const sendError = ref(false)

async function detail(card: string) {
  const data = await api<{ name: string; content: string }>(apiUrl('persona', { name: card }))
  current.value = data.name
  name.value = data.name
  content.value = data.content
}
async function loadCards() {
  const data = await api<{ items: Card[]; active: string }>(apiUrl('personas'))
  cards.value = data.items
  active.value = data.active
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
function newCard() {
  current.value = ''
  name.value = ''
  content.value = ''
  message.value = ''
  error.value = ''
}
function change(action: 'save' | 'switch' | 'delete') {
  if (action === 'delete' && !window.confirm('删除这张角色卡？')) return
  void run(async () => {
    const card = name.value.trim()
    if (!card) throw new Error('请输入角色卡名称')
    if (action === 'delete') {
      await api(apiUrl('persona/delete'), { name: current.value })
      newCard()
    } else if (action === 'switch') {
      await api(apiUrl('personas/switch'), { name: current.value })
    } else {
      await api(apiUrl(current.value ? 'persona/save' : 'persona/create'), { name: card, content: content.value })
      await detail(card)
    }
    await loadCards()
    if (!current.value && active.value) await detail(active.value)
    emit('changed')
    message.value = action === 'delete' ? '已删除' : action === 'switch' ? '已启用' : '已保存'
  })
}
async function send() {
  sendPending.value = true
  sendMessage.value = ''
  sendError.value = false
  try {
    await api(apiUrl('send'), { kind: kind.value, target: target.value.trim(), text: text.value.trim() })
    text.value = ''
    sendMessage.value = '已发送'
  } catch (error) {
    sendMessage.value = errorText(error)
    sendError.value = true
  } finally { sendPending.value = false }
}
onMounted(() => { void run(async () => {
  await loadCards()
  const card = cards.value.find(item => item.name === active.value) ?? cards.value[0]
  if (card) await detail(card.name)
}) })
</script>

<template>
  <section class="panel">
    <div class="panel-head"><h2>角色卡</h2><button :disabled="busy" @click="newCard">新建角色卡</button></div>
    <div class="editor-layout section-content">
      <div class="stack">
        <button v-for="card in cards" :key="card.name" class="list-item" :class="{ selected: current === card.name }"
          :disabled="busy" @click="run(() => detail(card.name))">
          <strong>{{ card.name }}</strong><small v-if="card.active">当前启用</small><span>{{ card.preview }}</span>
        </button>
        <p v-if="!cards.length" class="empty">暂无角色卡</p>
      </div>
      <form class="editor" @submit.prevent="change('save')">
        <label>名称<input v-model="name" placeholder="角色卡名（不含扩展名）" :readonly="!!current" required /></label>
        <label>正文<textarea v-model="content" placeholder="人设正文" rows="13" spellcheck="false" /></label>
        <div class="actions">
          <button class="primary" type="submit" :disabled="busy">保存</button>
          <button type="button" :disabled="busy || !current || current === active" @click="change('switch')">设为启用</button>
          <button class="danger" type="button" :disabled="busy || !current" @click="change('delete')">删除</button>
        </div>
        <p v-if="error || message" class="notice" :class="{ error }" role="status">{{ error || message }}</p>
      </form>
    </div>
  </section>
  <section class="panel">
    <div class="panel-head"><h2>手动发送</h2></div>
    <form class="section-content toolbar" @submit.prevent="send">
      <select v-model="kind" aria-label="会话类型"><option value="group">群聊</option><option value="private">私聊</option></select>
      <input v-model="target" inputmode="numeric" pattern="[0-9]+" placeholder="群号 / QQ 号" aria-label="群号或 QQ 号" required />
      <input v-model="text" placeholder="要发送的内容" aria-label="消息正文" required />
      <button type="submit" class="primary" :disabled="sendPending">发送</button>
      <span v-if="sendMessage" :class="{ error: sendError }" role="status">{{ sendMessage }}</span>
    </form>
  </section>
</template>
