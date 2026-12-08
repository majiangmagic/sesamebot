<script setup lang="ts">
import { onMounted, onUnmounted } from 'vue'
import AppIcon from './AppIcon'

const props = withDefaults(defineProps<{
  open: boolean
  title: string
  sub?: string
  wide?: boolean
  closable?: boolean
}>(), { wide: false, closable: true })

const emit = defineEmits<{ close: [] }>()

function onKey(event: KeyboardEvent) {
  if (props.open && event.key === 'Escape' && props.closable) emit('close')
}

onMounted(() => addEventListener('keydown', onKey))
onUnmounted(() => removeEventListener('keydown', onKey))
</script>

<template>
  <Teleport to="body">
    <div v-if="open" class="scrim" @click.self="closable && emit('close')">
      <div class="dialog" :class="{ 'dialog--wide': wide }" role="dialog" aria-modal="true">
        <div class="dialog__head">
          <div>
            <h3>{{ title }}</h3>
            <p v-if="sub">{{ sub }}</p>
          </div>
          <span class="topbar-spacer"></span>
          <button v-if="closable" class="btn btn--ghost btn--icon btn--sm" title="关闭" @click="emit('close')">
            <AppIcon name="close" :size="16" />
          </button>
        </div>
        <div class="dialog__body">
          <slot />
        </div>
        <div class="dialog__foot">
          <slot name="foot" />
        </div>
      </div>
    </div>
  </Teleport>
</template>
