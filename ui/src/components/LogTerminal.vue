<script setup lang="ts">
import { computed, nextTick, onMounted, ref, watch } from 'vue'
import { parseLogLine } from '../lib/format'

const props = withDefaults(defineProps<{
  text: string
  variant?: 'compact' | 'tall' | 'plain'
  follow?: boolean
  label?: string
  empty?: string
  dense?: boolean
}>(), { variant: 'plain', follow: true, label: 'sesamebot.log', empty: '暂无日志' })

const body = ref<HTMLElement | null>(null)
const lines = computed(() => props.text.split(/\r?\n/).filter(line => line.trim().length))
const parsed = computed(() => lines.value.map(parseLogLine))

async function toBottom() {
  await nextTick()
  const element = body.value
  if (element) element.scrollTop = element.scrollHeight
}

watch(() => props.text, () => { if (props.follow) void toBottom() })
onMounted(() => { if (props.follow) void toBottom() })
</script>

<template>
  <div class="term" :class="variant === 'compact' ? 'term--compact' : variant === 'tall' ? 'term--tall' : ''">
    <div class="term__bar">
      <span class="term__lights"><i></i><i></i><i></i></span>
      <span>{{ label }}</span>
      <span class="spacer"></span>
      <span>{{ lines.length }} 行</span>
    </div>
    <div class="term__body" ref="body">
      <div v-for="(line, index) in parsed" :key="index" class="term__line" :class="'term__line--' + line.tone">
        <span v-if="line.time" class="term__time">{{ line.time }}</span>
        <span v-if="line.level" class="term__level">{{ line.level }}</span>
        <span v-if="line.module" class="term__mod">{{ line.module }}</span>
        <span class="term__msg">{{ line.message }}</span>
      </div>
      <p v-if="!parsed.length" class="term__empty">{{ empty }}</p>
    </div>
  </div>
</template>
