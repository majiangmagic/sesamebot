export class ApiError extends Error {
  constructor(public status: number, message: string) {
    super(message)
  }
}

const query = new URLSearchParams(location.search)
if (query.has('token')) {
  sessionStorage.setItem('sesame-console-token', query.get('token') || '')
  query.delete('token')
  history.replaceState(null, '', location.pathname + (query.size ? '?' + query : '') + location.hash)
}

export function apiUrl(path: string, params: Record<string, string | number> = {}) {
  const url = new URL('/api/' + path, location.origin)
  for (const [key, value] of Object.entries(params)) url.searchParams.set(key, String(value))
  return url.pathname + url.search
}

export async function api<T>(url: string, body?: object): Promise<T> {
  const token = sessionStorage.getItem('sesame-console-token')
  const headers: Record<string, string> = {}
  if (token) headers.Authorization = 'Bearer ' + token
  if (body) headers['Content-Type'] = 'application/json'
  const response = await fetch(url, {
    headers,
    method: body ? 'POST' : 'GET',
    body: body ? JSON.stringify(body) : undefined,
  })
  const content = await response.text()
  let result
  try {
    result = JSON.parse(content)
  } catch {
    throw new ApiError(response.status, response.ok ? '接口返回了无效数据' : '请求失败 (' + response.status + ')')
  }
  if (!response.ok) throw new ApiError(response.status, result.error || '请求失败 (' + response.status + ')')
  return result as T
}

export const errorText = (error: unknown) => error instanceof Error ? error.message : String(error)
export const date = (time: number) => time ? new Date(time * 1000).toLocaleString('zh-CN', { hour12: false }) : '—'
export type Items<T> = { items: T[] }
