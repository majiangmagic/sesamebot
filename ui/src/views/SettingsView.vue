<script setup lang="ts">
import { computed, ref } from 'vue'
import AppIcon from '../components/AppIcon'
import { api, apiUrl, errorText } from '../lib/api'
import { pollMs, rail } from '../lib/prefs'
import { bot, status, statusLabel } from '../lib/status'
import { themeMode, themeOptions } from '../lib/theme'
import { notify } from '../lib/toast'

const kind = ref<'group' | 'private'>('group')
const target = ref('')
const text = ref('')
const sending = ref(false)
const sendError = ref('')
const sendMessage = ref('')

const intervals = [
  { value: 1000, label: '1 秒' },
  { value: 1500, label: '1.5 秒' },
  { value: 3000, label: '3 秒' },
  { value: 5000, label: '5 秒' },
]

const rows = computed(() => [
  { k: '托管进程', v: status.value?.pid ? 'PID ' + status.value.pid : '未托管' },
  { k: '连接状态', v: statusLabel.value },
  { k: 'OneBot 连接数', v: String(bot.value?.connections ?? '—') },
  { k: '会话 / 插件 / 工具', v: bot.value ? bot.value.sessionCount + ' / ' + bot.value.pluginCount + ' / ' + bot.value.toolCount : '—' },
  { k: '对话模型', v: bot.value?.model || '—' },
  { k: '视觉模型', v: bot.value?.visionModel || '—' },
  { k: '续聊窗口', v: bot.value ? bot.value.continuationWindowSeconds + ' 秒' : '—' },
])

async function send() {
  sending.value = true
  sendError.value = ''
  sendMessage.value = ''
  try {
    await api(apiUrl('send'), { kind: kind.value, target: target.value.trim(), text: text.value.trim() })
    text.value = ''
    sendMessage.value = '已发送'
    notify('消息已发送', 'ok')
  } catch (error) {
    sendError.value = errorText(error)
    notify(sendError.value, 'err')
  } finally {
    sending.value = false
  }
}
</script>

<template>
  <div class="page">
    <div class="page-head">
      <div>
        <h1 class="page-title">偏好设置</h1>
        <p class="page-sub">控制台的显示与刷新行为只保存在本机浏览器中</p>
      </div>
    </div>

    <div class="grid grid--2">
      <section class="card">
        <div class="card__head">
          <h2 class="card__title">外观与行为</h2>
          <span class="card__sub">仅影响这个控制台</span>
        </div>
        <div class="card__body">
          <div class="model-row">
            <div class="model-row__label">
              <strong>主题</strong>
              <small>跟随系统时会自动响应系统深色模式</small>
            </div>
            <div class="segmented">
              <button
                v-for="option in themeOptions"
                :key="option.value"
                :class="{ 'is-active': themeMode === option.value }"
                @click="themeMode = option.value"
              >{{ option.label }}</button>
            </div>
          </div>
          <div class="model-row">
            <div class="model-row__label">
              <strong>状态刷新频率</strong>
              <small>轮询机器人接口的间隔，日志页固定 2.5 秒</small>
            </div>
            <div class="segmented">
              <button
                v-for="option in intervals"
                :key="option.value"
                :class="{ 'is-active': pollMs === option.value }"
                @click="pollMs = option.value"
              >{{ option.label }}</button>
            </div>
          </div>
          <div class="model-row">
            <div class="model-row__label">
              <strong>紧凑侧栏</strong>
              <small>只显示图标，给日志与对话留出更多宽度</small>
            </div>
            <button class="switch" :aria-pressed="rail" @click="rail = !rail">
              <span class="switch__track"><span class="switch__knob"></span></span>{{ rail ? '已收起' : '已展开' }}
            </button>
          </div>
        </div>
      </section>

      <section class="card">
        <div class="card__head">
          <h2 class="card__title">运行参数</h2>
          <span class="chip chip--muted">只读</span>
        </div>
        <div class="card__body">
          <dl class="kv">
            <div v-for="row in rows" :key="row.k" class="kv__row">
              <dt class="kv__k">{{ row.k }}</dt>
              <dd class="kv__v mono">{{ row.v }}</dd>
            </div>
          </dl>
        </div>
      </section>
    </div>

    <section class="card">
      <div class="card__head">
        <h2 class="card__title">手动发送</h2>
        <span class="card__sub">以机器人身份直接发送一条纯文本消息</span>
      </div>
      <form class="card__body" @submit.prevent="send">
        <div class="send-grid">
          <div class="field">
            <label class="field__label" for="send-kind">会话类型</label>
            <select id="send-kind" v-model="kind" class="select">
              <option value="group">群聊</option>
              <option value="private">私聊</option>
            </select>
          </div>
          <div class="field">
            <label class="field__label" for="send-target">{{ kind === 'group' ? '群号' : 'QQ 号' }}</label>
            <input id="send-target" v-model="target" class="input input--mono" inputmode="numeric" pattern="[0-9]+" placeholder="例如 123456789" required />
          </div>
          <div class="field field--grow">
            <label class="field__label" for="send-text">正文</label>
            <input id="send-text" v-model="text" class="input" placeholder="要发送的内容" required />
          </div>
          <button class="btn btn--primary" type="submit" :disabled="sending">
            <AppIcon name="send" :size="15" />发送
          </button>
        </div>
        <p v-if="sendError" class="banner banner--err">
          <span class="banner__icon"><AppIcon name="alert" :size="15" /></span>{{ sendError }}
        </p>
        <p v-else-if="sendMessage" class="banner banner--ok">
          <span class="banner__icon"><AppIcon name="check" :size="15" /></span>{{ sendMessage }}
        </p>
      </form>
    </section>
  </div>
</template>

<style scoped>
.send-grid { display: grid; grid-template-columns: 140px 170px minmax(0, 1fr) auto; gap: 12px; align-items: end; }
.field--grow { min-width: 0; }
@media (max-width: 900px) {
  .send-grid { grid-template-columns: minmax(0, 1fr); }
}
</style>
