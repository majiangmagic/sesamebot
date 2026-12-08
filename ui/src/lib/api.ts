export class ApiError extends Error {
  constructor(public status: number, message: string) {
    super(message)
  }
}

const TOKEN_KEY = 'sesame-console-token'
const query = new URLSearchParams(location.search)
if (query.has('token')) {
  sessionStorage.setItem(TOKEN_KEY, query.get('token') || '')
  query.delete('token')
  history.replaceState(null, '', location.pathname + (query.size ? '?' + query : '') + location.hash)
}

export function token() {
  return sessionStorage.getItem(TOKEN_KEY) || ''
}

export function apiUrl(path: string, params: Record<string, string | number> = {}) {
  const url = new URL('/api/' + path, location.origin)
  for (const [key, value] of Object.entries(params)) url.searchParams.set(key, String(value))
  return url.pathname + url.search
}

export async function api<T>(url: string, body?: object): Promise<T> {
  const headers: Record<string, string> = {}
  const value = token()
  if (value) headers.Authorization = 'Bearer ' + value
  if (body) headers['Content-Type'] = 'application/json'
  const response = await fetch(url, {
    headers,
    method: body ? 'POST' : 'GET',
    body: body ? JSON.stringify(body) : undefined,
  })
  const content = await response.text()
  let result: unknown
  try {
    result = JSON.parse(content)
  } catch {
    throw new ApiError(response.status, response.ok ? '接口返回了无效数据' : '请求失败 (' + response.status + ')')
  }
  if (!response.ok) {
    const message = (result as { error?: string })?.error
    throw new ApiError(response.status, message || '请求失败 (' + response.status + ')')
  }
  return result as T
}

export const post = <T>(url: string, body: object = {}) => api<T>(url, body)

export const errorText = (error: unknown) => {
  if (error instanceof Error) return error.message
  return String(error)
}

export type Items<T> = { items: T[] }

/** 插件接口的图片地址：query 里带 token 时浏览器无法附带 Authorization 头。 */
export function pluginImage(plugin: string, route: string, id: string) {
  const value = token()
  return apiUrl('plugins/' + plugin + '/' + route, value ? { id, token: value } : { id })
}
