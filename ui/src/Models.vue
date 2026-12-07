<script setup lang="ts">
import { computed, onMounted, ref } from 'vue'
import { api, apiUrl, errorText } from './api'

type Choice = { provider: string; model: string }
type Provider = {
  id: string; name: string; baseUrl: string; models: string[]
  inherited?: boolean; keyConfigured?: boolean
}
type Draft = Provider & { modelText: string; apiKey: string; clearKey: boolean }
type Settings = {
  revision: number; providers: Provider[]; chat: Choice; vision: Choice | null
  plugins: Record<string, Choice>; loadedPlugins: string[]
}
const emit = defineEmits<{ changed: [] }>()
const settings = ref<Settings>()
const drafts = ref<Draft[]>([])
const selected = ref('')
const chat = ref('')
const vision = ref('')
const overrides = ref<Record<string, string>>({})
const busy = ref(false)
const error = ref('')
const message = ref('')
const editor = computed(() => drafts.value.find(item => item.id === selected.value))
const pluginNames = computed(() => Array.from(new Set([
  ...(settings.value?.loadedPlugins || []), ...Object.keys(overrides.value),
])).sort())
const toKey = (choice: Choice | null) => choice ? JSON.stringify([choice.provider, choice.model]) : ''
const trimModels = (value: string) => value.split(/\r?\n/).map(line => line.trim()).filter(Boolean)
const modelOptions = computed(() => drafts.value.flatMap(provider =>
  [...new Set(trimModels(provider.modelText))].map(model => ({
    key: toKey({ provider: provider.id, model }),
    label: (provider.name.trim() || '未命名提供商') + ' / ' + model,
  }))))
const liveLabel = (key: string) => modelOptions.value.find(option => option.key === key)?.label || '请选择模型'
const imagePlugins = ['view_image', 'bili_feed', 'watch_video', 'meme']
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
  if (!drafts.value.some(item => item.id === selected.value)) selected.value = drafts.value[0]?.id || ''
  chat.value = toKey(config.chat)
  vision.value = toKey(config.vision)
  overrides.value = Object.fromEntries([
    ...config.loadedPlugins.map(id => [id, '']),
    ...Object.entries(config.plugins).map(([id, value]) => [id, toKey(value)]),
  ])
}
async function run(work: () => Promise<void>) {
  busy.value = true
  error.value = ''
  message.value = ''
  try { await work() }
  catch (failure) { error.value = errorText(failure) }
  finally { busy.value = false }
}
function addProvider() {
  const id = crypto.randomUUID()
  drafts.value.push({ id, name: '', baseUrl: '', models: [], modelText: '', apiKey: '', clearKey: false })
  selected.value = id
}
function removeProvider(id: string) {
  if ([chat.value, vision.value, ...Object.values(overrides.value)].some(key => key && JSON.parse(key)[0] === id)) {
    error.value = '请先切换正在使用此提供商的模型，再移除。'
    return
  }
  drafts.value = drafts.value.filter(item => item.id !== id)
  selected.value = drafts.value[0]?.id || ''
  error.value = ''
}
function parseChoice(key: string): Choice {
  if (!modelOptions.value.some(option => option.key === key)) throw new Error('请选择仍在列表中的模型。')
  const [provider, model] = JSON.parse(key) as [string, string]
  return { provider, model }
}
function reload() { return run(async () => display(await api<Settings>(apiUrl('models')))) }
function save() {
  if (!settings.value) return
  void run(async () => {
    const providers = drafts.value.filter(item => !item.inherited).map(item => ({
      id: item.id, name: item.name.trim(), baseUrl: item.baseUrl.trim(), models: trimModels(item.modelText),
      ...(item.apiKey.trim() ? { apiKey: item.apiKey.trim() } : { clearKey: item.clearKey }),
    }))
    if (providers.some(item => !item.name || !item.baseUrl || !item.models.length))
      throw new Error('请填写每个提供商的名称、API 地址和模型 ID。')
    const plugins = Object.fromEntries(Object.entries(overrides.value)
      .filter(([, key]) => key).map(([name, key]) => [name, parseChoice(key)]))
    display(await api<Settings>(apiUrl('models'), {
      revision: settings.value!.revision, providers, chat: parseChoice(chat.value),
      vision: vision.value ? parseChoice(vision.value) : null, plugins,
    }))
    emit('changed')
    message.value = '已保存，新请求将使用这组模型。'
  })
}
onMounted(reload)
</script>

<template>
  <div class="model-actions">
    <button @click="reload" :disabled="busy">重新加载</button>
    <button class="primary" @click="save" :disabled="busy || !settings">保存模型设置</button>
  </div>
  <p v-if="error || message" :class="error ? 'model-error' : 'muted'" role="status">{{ error || message }}</p>
  <template v-if="settings">
    <section class="panel">
      <div class="panel-head"><h2>默认模型</h2></div>
      <div class="model-defaults section-content">
        <label>对话模型
          <select v-model="chat" :disabled="busy">
            <option v-for="option in modelOptions" :key="option.key" :value="option.key">{{ option.label }}</option>
          </select>
          <small>请选择支持工具调用的模型。</small>
        </label>
        <label>视觉模型
          <select v-model="vision" :disabled="busy">
            <option value="">跟随对话模型</option>
            <option v-for="option in modelOptions" :key="option.key" :value="option.key">{{ option.label }}</option>
          </select>
          <small>请选择支持图片输入的模型。</small>
        </label>
      </div>
    </section>

    <section class="panel">
      <div class="panel-head">
        <h2>提供商 <small>OpenAI 兼容</small></h2>
        <button @click="addProvider" :disabled="busy">添加提供商</button>
      </div>
      <div class="editor-layout section-content">
        <div class="stack">
          <button v-for="provider in drafts" :key="provider.id" class="list-item"
            :class="{ selected: provider.id === selected }" @click="selected = provider.id">
            <strong>{{ provider.name || '新提供商' }}</strong>
            <small>{{ trimModels(provider.modelText).length }} 个模型</small>
          </button>
        </div>
        <div v-if="editor" class="model-editor">
          <label>名称 <input v-model="editor.name" :disabled="editor.inherited || busy" placeholder="例如本地 Ollama" /></label>
          <label>API Base URL <input v-model="editor.baseUrl" :disabled="editor.inherited || busy" placeholder="http://127.0.0.1:11434/v1" /></label>
          <label>模型 ID <textarea v-model="editor.modelText" :disabled="editor.inherited || busy" rows="3" placeholder="每行一个模型 ID" /></label>
          <template v-if="!editor.inherited">
            <label>API Key
              <input v-model="editor.apiKey" type="password" autocomplete="new-password" :disabled="busy"
                :placeholder="editor.keyConfigured ? '已配置，留空保留' : '本地服务可以留空'" />
            </label>
            <small>更换 API 地址时请重新填写密钥。密钥由当前 Windows 用户加密保存。</small>
            <div class="model-actions">
              <label v-if="editor.keyConfigured && !editor.apiKey" class="clear-key"><input v-model="editor.clearKey" type="checkbox" /> 保存时清除密钥</label>
              <button class="danger" @click="removeProvider(editor.id)" :disabled="busy">移除提供商</button>
            </div>
          </template>
          <small v-else>沿用框架配置，密钥从环境变量读取。</small>
        </div>
      </div>
    </section>

    <section class="panel">
      <div class="panel-head"><h2>插件模型</h2></div>
      <div class="section-content model-overrides">
        <p class="muted">插件的文本调用跟随默认对话模型，图片跟随默认视觉模型。插件可以单独指定模型。</p>
        <div v-for="name in pluginNames" :key="name" class="model-override">
          <label :for="'model-plugin-' + name"><strong>{{ name }}</strong><small>{{ usage(name) }}</small></label>
          <select :id="'model-plugin-' + name" v-model="overrides[name]" :disabled="busy">
            <option value="">跟随默认 · {{ liveLabel(imagePlugins.includes(name) ? vision || chat : chat) }}</option>
            <option v-for="option in modelOptions" :key="option.key" :value="option.key">{{ option.label }}</option>
          </select>
        </div>
        <p v-if="!pluginNames.length" class="muted">暂无已加载插件。</p>
      </div>
    </section>
  </template>
</template>

<style scoped>
.model-actions { display: flex; gap: 10px; align-items: center; justify-content: flex-end; flex-wrap: wrap; }
.model-error { color: var(--red); }
.model-defaults { display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 16px; }
.model-editor, .model-overrides { display: grid; gap: 13px; }
label { display: grid; gap: 6px; min-width: 0; }
.clear-key { display: flex; align-items: center; color: var(--muted); }
.model-override { display: grid; grid-template-columns: minmax(130px, 1fr) minmax(0, 2fr); gap: 12px; align-items: center; border-top: 1px solid var(--line); padding-top: 12px; }
@media (max-width: 700px) {
  .model-defaults, .model-override { grid-template-columns: 1fr; }
}
</style>
