import { ref } from 'vue'

export type ToastTone = 'info' | 'ok' | 'err'
export type Toast = { id: number; text: string; tone: ToastTone }

export const toasts = ref<Toast[]>([])
let seed = 0

export function dismiss(id: number) {
  toasts.value = toasts.value.filter(item => item.id !== id)
}

export function notify(text: string, tone: ToastTone = 'info', ttl = 3600) {
  const id = ++seed
  toasts.value = [...toasts.value, { id, text, tone }]
  window.setTimeout(() => dismiss(id), ttl)
}
