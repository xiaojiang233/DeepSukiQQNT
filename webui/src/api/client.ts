export class ApiError extends Error {
  readonly status: number;

  constructor(status: number, message: string) {
    super(message);
    this.name = "ApiError";
    this.status = status;
  }
}

let csrfToken = "";
let unauthorizedHandler: (() => void) | null = null;

export function setCsrfToken(token: string): void {
  csrfToken = token;
}

export function onUnauthorized(handler: (() => void) | null): void {
  unauthorizedHandler = handler;
}

export function toApiError(error: unknown): ApiError {
  if (error instanceof ApiError) return error;
  if (error instanceof DOMException && error.name === "AbortError") return new ApiError(-1, "请求已取消");
  return new ApiError(0, "无法连接 WebUI 服务");
}

export function isAbort(error: unknown): boolean {
  return error instanceof ApiError && error.status === -1;
}

type RequestOptions = { method?: string; body?: unknown; signal?: AbortSignal };

export async function request<T>(path: string, options: RequestOptions = {}): Promise<T> {
  const method = options.method ?? "GET";
  const headers: Record<string, string> = {};
  if (options.body !== undefined) headers["Content-Type"] = "application/json";
  if (method !== "GET" && method !== "HEAD") headers["X-CSRF-Token"] = csrfToken;

  let response: Response;
  try {
    response = await fetch(path, {
      method,
      headers,
      credentials: "same-origin",
      signal: options.signal,
      body: options.body === undefined ? undefined : JSON.stringify(options.body),
    });
  } catch (error) {
    if (error instanceof DOMException && error.name === "AbortError") throw new ApiError(-1, "请求已取消");
    throw new ApiError(0, "无法连接 WebUI 服务");
  }

  if (!response.ok) {
    const text = await response.text().catch(() => "");
    if (response.status === 401 && unauthorizedHandler) unauthorizedHandler();
    throw new ApiError(response.status, text.trim() || `请求失败（HTTP ${response.status}）`);
  }
  if (response.status === 204) return undefined as T;
  return (await response.json()) as T;
}

/**
 * Server error bodies are plain text produced by the WebUI backend. A few of them
 * are stable enough to translate; everything else is shown verbatim.
 */
const SERVER_MESSAGES: Record<string, string> = {
  "OneBot 无法连接或响应无效": "OneBot 端点无法连接或响应无效",
  "QQNT 管理接口不可达": "QQNT 管理接口不可达",
  "QQNT 管理接口鉴权或连接失败": "QQNT 管理接口鉴权或连接失败",
  "未配置 QQNT 管理接口": "未配置 QQNT 管理接口",
  "未配置签名服务管理令牌": "未配置签名服务管理令牌",
  "签名服务管理接口不可达": "签名服务管理接口不可达",
  "签名服务配置已被修改，请重新加载": "签名服务配置已被修改，请重新加载",
  "configuration revision conflict": "配置文件已被其他操作修改，请重新加载后再保存",
  "non-loopback endpoints require an access token": "非回环监听端点必须设置访问令牌",
  "conflicting OneBot listener ports": "已启用的监听端点端口冲突",
  "endpoint names must be nonempty and unique": "端点名称不能为空且不能重复",
  "listener host must be a numeric IP address": "监听地址必须是数字 IP 地址",
  "invalid reverse endpoint url": "反向端点的目标地址无效",
  "reverse endpoint requires url": "反向端点必须填写目标地址",
  "forward endpoint has reverse-only options": "正向端点不能使用反向端点专用字段",
  "reverse endpoint has incompatible options": "反向端点不能使用正向端点字段",
  "sign_url must be an HTTP(S) URL without query credentials": "签名服务地址必须是 HTTP(S) 地址且不能包含查询参数",
  "sign_api_key must contain printable ASCII without spaces": "签名 Key 只能包含不含空格的可打印 ASCII 字符",
  "login is already active or account is online": "登录流程已在进行或账号已在线",
  "QR code is not available": "当前没有可用的二维码",
  "QQ 未在线": "QQ 未在线，无法执行该操作",
};

export function describeError(error: unknown): string {
  const api = toApiError(error);
  const raw = api.message;
  const known = SERVER_MESSAGES[raw];
  if (known) return known;
  if (api.status === 0) return "无法连接 WebUI 服务，请确认服务正在运行";
  if (api.status === 401) return "登录状态已失效，请重新登录";
  if (api.status === 403) return "请求验证失败，请刷新页面后重试";
  if (api.status === 503) return raw;
  return raw;
}
