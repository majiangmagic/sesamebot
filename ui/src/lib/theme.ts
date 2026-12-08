import { computed, ref, watchEffect } from 'vue'

export type ThemeMode = 'system' | 'light' | 'dark'

const KEY = 'sesame-theme'
const media = window.matchMedia('(prefers-color-scheme: dark)')
const systemDark = ref(media.matches)
media.addEventListener('change', event => { systemDark.value = event.matches })

function stored(): ThemeMode {
  const value = localStorage.getItem(KEY)
  return value === 'light' || value === 'dark' || value === 'system' ? value : 'system'
}

export const themeMode = ref<ThemeMode>(stored())
export const isDark = computed(() => themeMode.value === 'system' ? systemDark.value : themeMode.value === 'dark')

type WebViewHost = { postMessage: (message: unknown) => void }
const host = (window as unknown as { chrome?: { webview?: WebViewHost } }).chrome?.webview

/** 原生控制台窗口用 WebView2 承载页面，外壳边框颜色要跟着主题一起换。 */
function syncWindowChrome(dark: boolean) {
  try {
    host?.postMessage({ type: 'theme', dark })
  } catch {
    // 普通浏览器里没有 chrome.webview，忽略
  }
}

watchEffect(() => {
  document.documentElement.dataset.theme = isDark.value ? 'dark' : 'light'
  localStorage.setItem(KEY, themeMode.value)
  syncWindowChrome(isDark.value)
})

export const themeOptions: { value: ThemeMode; label: string }[] = [
  { value: 'system', label: '跟随系统' },
  { value: 'light', label: '浅色' },
  { value: 'dark', label: '深色' },
]
