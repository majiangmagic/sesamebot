import { reactive } from 'vue'

type ConfirmOptions = { title: string; text?: string; confirm?: string; danger?: boolean }

export const confirmState = reactive({
  open: false,
  title: '',
  text: '',
  confirm: '确认',
  danger: false,
  resolve: null as null | ((value: boolean) => void),
})

export function askConfirm(options: ConfirmOptions) {
  confirmState.title = options.title
  confirmState.text = options.text || ''
  confirmState.confirm = options.confirm || '确认'
  confirmState.danger = options.danger ?? false
  confirmState.open = true
  return new Promise<boolean>(resolve => { confirmState.resolve = resolve })
}

export function settleConfirm(value: boolean) {
  confirmState.open = false
  const resolve = confirmState.resolve
  confirmState.resolve = null
  resolve?.(value)
}
