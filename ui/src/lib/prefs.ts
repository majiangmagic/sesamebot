import { ref, watch } from 'vue'

const KEY = 'sesame-console-prefs'

type Prefs = { rail: boolean; pollMs: number }

function load(): Prefs {
  try {
    const raw = JSON.parse(localStorage.getItem(KEY) || '{}') as Partial<Prefs>
    return {
      rail: Boolean(raw.rail),
      pollMs: [1000, 1500, 3000, 5000].includes(Number(raw.pollMs)) ? Number(raw.pollMs) : 1500,
    }
  } catch {
    return { rail: false, pollMs: 1500 }
  }
}

const initial = load()

export const rail = ref(initial.rail)
export const pollMs = ref(initial.pollMs)

export function savePrefs() {
  localStorage.setItem(KEY, JSON.stringify({ rail: rail.value, pollMs: pollMs.value }))
}

watch([rail, pollMs], savePrefs)
