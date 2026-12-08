<script setup lang="ts">
import { computed, onMounted, ref } from 'vue'
import AppIcon from '../components/AppIcon'
import UiDialog from '../components/UiDialog.vue'
import { askConfirm } from '../lib/dialog'
import { api, apiUrl, errorText } from '../lib/api'
import { notify } from '../lib/toast'

type Choice = { provider: string; model: string }
type Provider = {
  id: string
  name: string
  baseUrl: string
  models: string[]
  inherited?: boolean
  keyConfigured?: boolean
}
type Draft = Provider & { modelText: string; apiKey: string; clearKey: boolean }
type Settings = {
  revision: number
  providers: Provider[]
  chat: Choice
  vision: Choice | null
  plugins: Record<string, Choice>
  loadedPlugins: string[]
}

const settings = ref<Settings>()
const drafts = ref<Draft[]>([])
const chat = ref('')
const vision = ref('')
const overrides = ref<Record<string, string>>({})
const snapshot = ref('')
const busy = ref(false)
const error = ref('')
const message = ref('')

const dialogOpen = ref(false)
const form = ref<Draft>()
const formError = ref('')

const imagePlugins = ['view_image', 'bili_feed', 'watch_video', 'meme']

const trimModels = (value: string) => value.split(/\r?\n/).map(line => line.trim()).filter(Boolean)
const toKey = (choice: Choice | null) => choice ? JSON.stringify([choice.provider, choice.model]) : ''

const modelOptions = computed(() => drafts.value.flatMap(provider =>
  [...new Set(trimModels(provider.modelText))].map(model => ({
    key: toKey({ provider: provider.id, model }),
    label: (provider.name.trim() || '未命名提供商') + ' / ' + model,
  }))))

const pluginNames = computed(() => Array.from(new Set([
  ...(settings.value?.loadedPlugins || []),
  ...Object.keys(overrides.value),
])).sort())

const signature = computed(() => JSON.stringify({
  chat: chat.value,
  vision: vision.value,
  providers: drafts.value.map(item => [item.id, item.name, item.baseUrl, trimModels(item.modelText), item.apiKey.trim(), item.clearKey, item.inherited ?? false]),
  overrides: Object.entries(overrides.value).sort(),
}))

const dirty = computed(() => snapshot.value !== '' && signature.value !== snapshot.value)
const liveLabel = (key: string) => modelOptions.value.find(option => option.key === key)?.label || '请选择模型'
const keyChip = (provider: Draft) => provider.inherited ? '环境变量' : provider.apiKey.trim() ? '本次填入' : provider.keyConfigured ? '已保存' : '未配置'

function usage(name: string) {
  if (name === 'memory') return '事件摘要、人物卡和关系重算'
  if (imagePlugins.includes(name)) return '工具返回的图片'
  return '插件通过框架发起的模型调用'
}

function display(config: Settings) {
  settings.value = config
  drafts.value = config.providers.map(provider => ({
    ...provider, modelText: provider.models.join('\n'), apiKey: '', clearKey: false,
  }))
  chat.value = toKey(config.chat)
  vision.value = toKey(config.vision)
  overrides.value = Object.fromEntries([
    ...config.loadedPlugins.map(id => [id, '']),
    ...Object.entries(config.plugins).map(([id, value]) => [id, toKey(value)]),
  ])
  snapshot.value = signature.value
}

async function run(work: () => Promise<void>, success?: string) {
  if (busy.value) return
  busy.value = true
  error.value = ''
  message.value = ''
  try {
    await work()
    if (success) message.value = success
  } catch (failure) {
    error.value = errorText(failure)
  } finally {
    busy.value = false
  }
}

const reload = () => run(async () => display(await api<Settings>(apiUrl('models'))))

function parseChoice(key: string): Choice {
  if (!modelOptions.value.some(option => option.key === key)) throw new Error('请选择仍在列表中的模型。')
  const [provider, model] = JSON.parse(key) as [string, string]
  return { provider, model }
}

function openAdd() {
  formError.value = ''
  form.value = {
    id: crypto.randomUUID(), name: '', baseUrl: '', models: [], modelText: '',
    apiKey: '', clearKey: false, keyConfigured: false,
  }
  dialogOpen.value = true
}

function openEdit(draft: Draft) {
  if (draft.inherited) return
  formError.value = ''
  form.value = { ...draft }
  dialogOpen.value = true
}

function commitForm() {
  const current = form.value
  if (!current) return
  if (!current.name.trim() || !current.baseUrl.trim() || !trimModels(current.modelText).length) {
    formError.value = '名称、API 地址与至少一个模型 ID 都需要填写。'
    return
  }
  const existing = drafts.value.findIndex(item => item.id === current.id)
  if (existing >= 0) drafts.value.splice(existing, 1, { ...current })
  else drafts.value.push({ ...current })
  dialogOpen.value = false
  form.value = undefined
}

async function remove(draft: Draft) {
  const used = [chat.value, vision.value, ...Object.values(overrides.value)]
    .some(key => key && JSON.parse(key)[0] === draft.id)
  if (used) {
    error.value = '请先把正在使用这家提供商的模型换成别的，再移除。'
    return
  }
  const confirmed = await askConfirm({
    title: '移除提供商「' + (draft.name || '未命名') + '」？',
    text: '只会从本地模型配置中删除，不会影响提供商本身。',
    confirm: '移除',
    danger: true,
  })
  if (!confirmed) return
  drafts.value = drafts.value.filter(item => item.id !== draft.id)
  notify('已移除提供商，记得保存', 'ok')
}

function save() {
  if (!settings.value) return
  void run(async () => {
    const providers = drafts.value.filter(item => !item.inherited).map(item => ({
      id: item.id,
      name: item.name.trim(),
      baseUrl: item.baseUrl.trim(),
      models: trimModels(item.modelText),
      ...(item.apiKey.trim() ? { apiKey: item.apiKey.trim() } : { clearKey: item.clearKey }),
    }))
    if (providers.some(item => !item.name || !item.baseUrl || !item.models.length)) {
      throw new Error('请填写每个提供商的名称、API 地址和模型 ID。')
    }
    const plugins = Object.fromEntries(Object.entries(overrides.value)
      .filter(([, key]) => key)
      .map(([name, key]) => [name, parseChoice(key)]))
    display(await api<Settings>(apiUrl('models'), {
      revision: settings.value!.revision,
      providers,
      chat: parseChoice(chat.value),
      vision: vision.value ? parseChoice(vision.value) : null,
      plugins,
    }))
    notify('模型配置已保存，新请求立即生效', 'ok')
  }, '已保存，新请求将使用这组模型。')
}

onMounted(reload)
</script>

<template>
  <div class="page">
    <div class="page-head">
      <div>
        <h1 class="page-title">模型提供商</h1>
        <p class="page-sub">
          OpenAI 兼容接口 · 密钥由当前 Windows 用户加密保存在本机
          <span v-if="dirty" class="chip chip--warn">有未保存的改动</span>
        </p>
      </div>
      <div class="page-actions">
        <button class="btn btn--outline" :disabled="busy" @click="reload">
          <AppIcon name="refresh" :size="15" />重新加载
        </button>
        <button class="btn btn--primary" :disabled="busy || !settings" @click="save">
          <AppIcon name="check" :size="15" />保存模型设置
        </button>
      </div>
    </div>

    <p v-if="error" class="banner banner--err">
      <span class="banner__icon"><AppIcon name="alert" :size="15" /></span>{{ error }}
    </p>
    <p v-else-if="message" class="banner banner--ok">
      <span class="banner__icon"><AppIcon name="check" :size="15" /></span>{{ message }}
    </p>

    <template v-if="settings">
      <section class="card">
        <div class="card__head">
          <h2 class="card__title">默认模型</h2>
          <span class="card__sub">对话模型需要支持工具调用，视觉模型需要支持图片输入</span>
        </div>
        <div class="card__body">
          <div class="model-row">
            <div class="model-row__label">
              <strong>对话模型</strong>
              <small>文本与工具调用的默认模型</small>
            </div>
            <select v-model="chat" class="select" :disabled="busy">
              <option v-if="!modelOptions.length" value="">请先添加提供商</option>
              <option v-for="option in modelOptions" :key="option.key" :value="option.key">{{ option.label }}</option>
            </select>
          </div>
          <div class="model-row">
            <div class="model-row__label">
              <strong>视觉模型</strong>
              <small>处理图片消息时使用，留空则跟随对话模型</small>
            </div>
            <select v-model="vision" class="select" :disabled="busy">
              <option value="">跟随对话模型</option>
              <option v-for="option in modelOptions" :key="option.key" :value="option.key">{{ option.label }}</option>
            </select>
          </div>
        </div>
      </section>

      <section class="card">
        <div class="card__head">
          <h2 class="card__title">提供商<span class="count">{{ drafts.length }}</span></h2>
          <button class="btn btn--tonal btn--sm" :disabled="busy" @click="openAdd">
            <AppIcon name="plus" :size="14" />添加提供商
          </button>
        </div>
        <div class="rows">
          <article v-for="draft in drafts" :key="draft.id" class="provider">
            <span class="provider__mark">{{ (draft.name || '新').slice(0, 1).toUpperCase() }}</span>
            <div class="provider__main">
              <div class="provider__title">
                <span class="ellipsis">{{ draft.name || '未命名提供商' }}</span>
                <span v-if="draft.inherited" class="chip chip--muted">框架配置</span>
                <span v-else class="chip" :class="draft.keyConfigured || draft.apiKey ? 'chip--ok' : 'chip--muted'">
                  <AppIcon name="key" :size="11" />{{ keyChip(draft) }}
                </span>
              </div>
              <div class="provider__url ellipsis">{{ draft.baseUrl || '未填写 API 地址' }}</div>
              <div class="provider__meta">
                <span class="chip chip--muted">{{ trimModels(draft.modelText).length }} 个模型</span>
                <span v-for="model in trimModels(draft.modelText).slice(0, 3)" :key="model" class="chip">{{ model }}</span>
                <span v-if="trimModels(draft.modelText).length > 3" class="chip chip--muted">…</span>
              </div>
            </div>
            <div class="row__actions">
              <button class="btn btn--outline btn--sm" :disabled="busy || draft.inherited" @click="openEdit(draft)">
                <AppIcon name="sliders" :size="13" />编辑
              </button>
              <button class="btn btn--danger btn--sm" :disabled="busy || draft.inherited" @click="remove(draft)">
                <AppIcon name="trash" :size="13" />
              </button>
            </div>
          </article>
          <div v-if="!drafts.length" class="empty">
            <span class="empty__icon"><AppIcon name="cpu" :size="18" /></span>
            <span>还没有配置提供商，先添加一个 OpenAI 兼容接口</span>
          </div>
        </div>
        <div class="card__foot">
          <span class="card__sub">修改后需要点击右上角「保存模型设置」才会写入配置</span>
          <span class="card__sub mono">revision {{ settings.revision }}</span>
        </div>
      </section>

      <section class="card">
        <div class="card__head">
          <h2 class="card__title">插件模型</h2>
          <span class="card__sub">默认跟随全局模型，可单独为插件指定</span>
        </div>
        <div class="card__body">
          <div v-for="name in pluginNames" :key="name" class="model-row">
            <div class="model-row__label">
              <strong class="mono">{{ name }}</strong>
              <small>{{ usage(name) }}</small>
            </div>
            <select v-model="overrides[name]" class="select" :disabled="busy">
              <option value="">跟随默认 · {{ liveLabel(imagePlugins.includes(name) ? vision || chat : chat) }}</option>
              <option v-for="option in modelOptions" :key="option.key" :value="option.key">{{ option.label }}</option>
            </select>
          </div>
          <p v-if="!pluginNames.length" class="field__hint">暂无已加载插件。</p>
        </div>
      </section>
    </template>

    <div v-else-if="busy" class="card">
      <div class="empty"><span>正在读取模型配置…</span></div>
    </div>

    <UiDialog
      :open="dialogOpen"
      :title="form && drafts.some(item => item.id === form!.id) ? '编辑提供商' : '添加提供商'"
      sub="填写 OpenAI 兼容接口地址，模型 ID 每行一个"
      @close="dialogOpen = false"
    >
      <template v-if="form">
        <div class="field">
          <label class="field__label" for="provider-name">名称</label>
          <input id="provider-name" v-model="form.name" class="input" placeholder="例如 本地 Ollama / DeepSeek" />
        </div>
        <div class="field">
          <label class="field__label" for="provider-url">API Base URL</label>
          <input id="provider-url" v-model="form.baseUrl" class="input input--mono" placeholder="http://127.0.0.1:11434/v1" />
        </div>
        <div class="field">
          <label class="field__label" for="provider-models">模型 ID</label>
          <textarea id="provider-models" v-model="form.modelText" class="textarea textarea--mono" rows="4" placeholder="每行一个模型 ID，例如 deepseek-chat" />
          <span class="field__hint">列表会被用于默认模型与插件模型的下拉选项。</span>
        </div>
        <div class="field">
          <label class="field__label" for="provider-key">API Key</label>
          <input
            id="provider-key"
            v-model="form.apiKey"
            class="input"
            type="password"
            autocomplete="new-password"
            :placeholder="form.keyConfigured ? '已配置，留空保留原密钥' : '本地服务可以留空'"
          />
          <span class="field__hint">更换 API 地址时请重新填写密钥；密钥不会回显。</span>
        </div>
        <label v-if="form.keyConfigured && !form.apiKey" class="inline">
          <input v-model="form.clearKey" type="checkbox" />保存时清除这个提供商的密钥
        </label>
        <p v-if="formError" class="banner banner--err">
          <span class="banner__icon"><AppIcon name="alert" :size="15" /></span>{{ formError }}
        </p>
      </template>
      <template #foot>
        <button class="btn btn--ghost" @click="dialogOpen = false">取消</button>
        <button class="btn btn--primary" @click="commitForm">确定</button>
      </template>
    </UiDialog>
  </div>
</template>
