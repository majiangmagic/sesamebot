<script setup lang="ts">
import { dismiss, toasts } from '../lib/toast'
</script>

<template>
  <Teleport to="body">
    <div class="toasts" aria-live="polite">
      <div v-for="toast in toasts" :key="toast.id" class="toast" :class="'toast--' + toast.tone" @click="dismiss(toast.id)">
        <span class="toast__icon">
          <svg v-if="toast.tone === 'ok'" viewBox="0 0 24 24" width="15" height="15" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"><path d="M4.8 12.6l4.7 4.7L19.4 7.4"/></svg>
          <svg v-else-if="toast.tone === 'err'" viewBox="0 0 24 24" width="15" height="15" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"><path d="M12 4.2l8.4 15.2H3.6z"/><path d="M12 9.6v4.2"/><circle cx="12" cy="16.8" r=".9"/></svg>
          <svg v-else viewBox="0 0 24 24" width="15" height="15" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="8.4"/><path d="M12 11.2v5.2"/><circle cx="12" cy="8.2" r=".9"/></svg>
        </span>
        <span>{{ toast.text }}</span>
      </div>
    </div>
  </Teleport>
</template>
