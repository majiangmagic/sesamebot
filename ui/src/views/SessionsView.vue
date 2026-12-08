<script setup lang="ts">
import { computed, nextTick, onMounted, ref } from 'vue'
import AppIcon from '../components/AppIcon'
import { api, apiUrl, errorText } from '../lib/api'
import { date, relative, toneOf } from '../lib/format'

type Session = { sessionId: string; turnCount: number; lastAt: number; lastText: string }
type Turn = { speaker: string; text: string; createdAt: number }

const sessions = ref<Session[]>([])
const active = ref('')
const turns = ref<Turn[]>([])
const query = ref('')
const error = ref('')
const detailError = ref('')
const loading = ref(false)
const thread = ref<HTMLElement | null>(null)

const visible = computed(() => {
  const needle = query.value.trim().toLowerCase()
  if (!needle) return sessions.value
  return sessions.value.filter(item => (item.sessionId + ' ' + item.lastText).toLowerCase().includes(needle))
})
const activeSession = computed(() => sessions.value.find(item => item.sessionId === active.value))
const botTurns = computed(() => turns.value.filter(turn => turn.speaker === 'assistant').length)

async function scrollDown() {
  await nextTick()
  const element = thread.value
  if (element) element.scrollTop = element.scrollHeight
}

async function open(sessionId: string) {
  active.value = sessionId
  detailError.value = ''
  turns.value = []
  try {
    const result = await api<{ items: Turn[] }>(apiUrl('turns', { sessionId, limit: 200 }))
    turns.value = result.items
    await scrollDown()
  } catch (failure) {
    detailError.value = errorText(failure)
  }
}

async function load(keepActive = true) {
  loading.value = true
  error.value = ''
  try {
    const result = await api<{ items: Session[] }>(apiUrl('sessions'))
    sessions.value = result.items
    const target = keepActive && result.items.some(item => item.sessionId === active.value)
      ? active.value
      : result.items[0]?.sessionId || ''
    if (target) await open(target)
    else { active.value = ''; turns.value = [] }
  } catch (failure) {
    error.value = errorText(failure)
  } finally {
    loading.value = false
  }
}

const badge = (sessionId: string) => sessionId.startsWith('group') ? '群' : sessionId.startsWith('private') ? '私' : '·'

onMounted(() => { void load() })
</script>

<template>
  <div class="page">
    <div class="page-head">
      <div>
        <h1 class="page-title">会话记录</h1>
        <p class="page-sub">保存在本地数据库中的最近 50 个会话，选择左侧会话查看完整对话</p>
      </div>
      <div class="page-actions">
        <button class="btn btn--outline" :disabled="loading" @click="load(true)">
          <AppIcon name="refresh" :size="15" />刷新
        </button>
      </div>
    </div>

    <p v-if="error" class="banner banner--err">
      <span class="banner__icon"><AppIcon name="alert" :size="15" /></span>{{ error }}
    </p>

    <div class="sessions">
      <section class="card">
        <div class="card__head">
          <h2 class="card__title">会话<span class="count">{{ sessions.length }}</span></h2>
          <span class="card__sub">{{ loading ? '加载中…' : '按最近活动排序' }}</span>
        </div>
        <div class="card__body">
          <div class="search">
            <span class="search__icon"><AppIcon name="search" :size="15" /></span>
            <input v-model="query" class="input" type="search" placeholder="搜索会话 ID 或内容" aria-label="搜索会话" />
          </div>
        </div>
        <div class="card__body card__body--flush">
          <div class="session-list">
            <button
              v-for="item in visible"
              :key="item.sessionId"
              class="session-item"
              :class="{ 'is-active': item.sessionId === active }"
              @click="open(item.sessionId)"
            >
              <span class="avatar" :class="toneOf(item.sessionId)">{{ badge(item.sessionId) }}</span>
              <span class="session-item__body">
                <span class="session-item__id">{{ item.sessionId }}</span>
                <span class="session-item__meta">
                  <span>{{ item.turnCount }} 条消息</span>
                  <span>·</span>
                  <span>{{ relative(item.lastAt) }}</span>
                </span>
                <span class="session-item__text clamp-2">{{ item.lastText || '（无文本内容）' }}</span>
              </span>
            </button>
          </div>
          <div v-if="!visible.length" class="empty">
            <span class="empty__icon"><AppIcon name="chat" :size="18" /></span>
            <span>{{ query ? '没有匹配的会话' : '还没有会话记录' }}</span>
          </div>
        </div>
      </section>

      <section class="card">
        <div class="card__head">
          <h2 class="card__title">
            <span class="mono ellipsis">{{ active || '未选择会话' }}</span>
            <span v-if="activeSession" class="count">{{ activeSession.turnCount }}</span>
          </h2>
          <div class="inline">
            <span v-if="turns.length" class="chip chip--muted">模型回复 {{ botTurns }}</span>
            <span v-if="activeSession" class="chip">{{ date(activeSession.lastAt) }}</span>
            <button class="btn btn--ghost btn--icon btn--sm" :disabled="!active" title="重新加载对话" @click="active && open(active)">
              <AppIcon name="refresh" :size="15" />
            </button>
          </div>
        </div>
        <div class="thread" ref="thread">
          <div v-if="!active" class="empty thread__empty">
            <span class="empty__icon"><AppIcon name="chat" :size="18" /></span>
            <span>选择左侧会话查看对话</span>
          </div>
          <div v-else-if="!turns.length && !detailError" class="empty thread__empty">
            <span class="empty__icon"><AppIcon name="clock" :size="18" /></span>
            <span>这个会话还没有留存消息</span>
          </div>
          <template v-for="(turn, index) in turns" :key="index">
            <article class="turn" :class="turn.speaker === 'assistant' ? 'turn--bot' : 'turn--user'">
              <span class="avatar" :class="turn.speaker === 'assistant' ? 'avatar--bot' : toneOf(turn.text || 'user')">
                <AppIcon v-if="turn.speaker === 'assistant'" name="cpu" :size="15" />
                <template v-else>我</template>
              </span>
              <div class="turn__stack">
                <div class="turn__meta">
                  <span>{{ turn.speaker === 'assistant' ? '机器人' : '收到消息' }}</span>
                  <span>·</span>
                  <span>{{ date(turn.createdAt) }}</span>
                </div>
                <div class="turn__bubble">{{ turn.text }}</div>
              </div>
            </article>
          </template>
          <p v-if="detailError" class="banner banner--err">
            <span class="banner__icon"><AppIcon name="alert" :size="15" /></span>{{ detailError }}
          </p>
        </div>
      </section>
    </div>
  </div>
</template>
