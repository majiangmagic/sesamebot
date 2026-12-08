<script setup lang="ts">
import { onMounted, onUnmounted, ref, watch } from 'vue'
import { settleConfirm, confirmState } from '../lib/dialog'

const primary = ref<HTMLButtonElement | null>(null)

function onKey(event: KeyboardEvent) {
  if (!confirmState.open) return
  if (event.key === 'Escape') settleConfirm(false)
  if (event.key === 'Enter') settleConfirm(true)
}

watch(() => confirmState.open, open => { if (open) requestAnimationFrame(() => primary.value?.focus()) })
onMounted(() => addEventListener('keydown', onKey))
onUnmounted(() => removeEventListener('keydown', onKey))
</script>

<template>
  <Teleport to="body">
    <div v-if="confirmState.open" class="scrim" @click.self="settleConfirm(false)">
      <div class="dialog" role="dialog" aria-modal="true">
        <div class="dialog__head">
          <span class="stat__icon" :class="confirmState.danger ? 'tone-error' : 'tone-warning'">
            <svg viewBox="0 0 24 24" width="18" height="18" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M12 4.2l8.4 15.2H3.6z"/><path d="M12 9.6v4.2"/><circle cx="12" cy="16.8" r=".9"/></svg>
          </span>
          <div>
            <h3>{{ confirmState.title }}</h3>
            <p v-if="confirmState.text">{{ confirmState.text }}</p>
          </div>
        </div>
        <div class="dialog__foot">
          <button class="btn btn--ghost" @click="settleConfirm(false)">取消</button>
          <button ref="primary" class="btn" :class="confirmState.danger ? 'btn--danger-solid' : 'btn--primary'" @click="settleConfirm(true)">
            {{ confirmState.confirm }}
          </button>
        </div>
      </div>
    </div>
  </Teleport>
</template>
