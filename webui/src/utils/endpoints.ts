import type { Endpoint, EndpointConfig, EndpointType } from "../api/types";

export const MAX_ENDPOINTS = 32;
export const MAX_INTERVAL_MS = 3_600_000;

export const ENDPOINT_TYPES: { value: EndpointType; label: string; summary: string }[] = [
  { value: "http", label: "HTTP", summary: "本机监听 HTTP，只接收动作调用，不推送事件。" },
  { value: "ws", label: "正向 WebSocket", summary: "本机监听 WebSocket，可调用动作并接收事件。" },
  { value: "http_ws", label: "HTTP + WebSocket", summary: "同一个端口同时提供 HTTP 动作和 WebSocket 事件。" },
  { value: "reverse_ws", label: "反向 WebSocket", summary: "QQNT 主动连接你的 WebSocket 服务，事件和动作都走这条连接。" },
  { value: "reverse_http", label: "反向 HTTP", summary: "QQNT 把事件用 HTTP POST 推送给你，只推送、不能调用动作。" },
];

export const isReverse = (type: EndpointType) => type === "reverse_ws" || type === "reverse_http";
export const usesListener = (type: EndpointType) => !isReverse(type);
export const supportsHeartbeat = (type: EndpointType) => type !== "http";
export const supportsReconnect = (type: EndpointType) => type === "reverse_ws";
export const supportsWebhookSecret = (type: EndpointType) => type === "reverse_http";

export function defaultPort(type: EndpointType) {
  return type === "ws" ? 6700 : 5700;
}

/** Accepts a plain non-negative integer no larger than `max`; anything else is rejected. */
export function parseBoundedInt(value: string, max: number): number | undefined {
  const text = value.trim();
  if (!/^\d+$/.test(text)) return undefined;
  const parsed = Number(text);
  return parsed <= max ? parsed : undefined;
}

export const urlSchemeHint = (type: EndpointType) =>
  type === "reverse_ws" ? "ws:// 或 wss://" : "http:// 或 https://";

export function typeLabel(type: EndpointType): string {
  return ENDPOINT_TYPES.find((item) => item.value === type)?.label ?? type;
}

export function endpointTarget(endpoint: Endpoint): string {
  if (isReverse(endpoint.type)) return endpoint.url || "未填写目标地址";
  const host = endpoint.host || "127.0.0.1";
  const port = endpoint.port ?? defaultPort(endpoint.type);
  return `${host}:${port}`;
}

/** A secret is present unless the payload carries an explicit empty string. */
export function hasSecret(value: string | undefined, previouslySet: boolean | undefined): boolean {
  if (typeof value === "string") return value.length > 0;
  return previouslySet === true;
}

export function newEndpoint(index: number): Endpoint {
  return { name: `endpoint-${index}`, type: "http", enabled: true, host: "127.0.0.1", port: 5700 };
}

/**
 * Builds the payload accepted by /management/validate and /management/save.
 * Fields that do not apply to the selected type are dropped, because the
 * server rejects them instead of ignoring them.
 */
export function normalizeEndpoint(endpoint: Endpoint): Endpoint {
  const out: Endpoint = { ...endpoint };
  delete out.access_token_set;
  delete out.webhook_secret_set;
  delete out.url_secret_hidden;

  if (isReverse(out.type)) {
    delete out.host;
    delete out.port;
  } else {
    delete out.url;
  }
  if (!supportsReconnect(out.type)) delete out.reconnect_ms;
  else if (out.reconnect_ms === undefined) out.reconnect_ms = 5000;
  if (!supportsWebhookSecret(out.type)) delete out.webhook_secret;

  if (!out.post_format) out.post_format = "array";
  if (out.report_self_message === undefined) out.report_self_message = false;
  if (supportsHeartbeat(out.type)) {
    if (out.enable_heartbeats === undefined) out.enable_heartbeats = true;
    if (out.heartbeat_ms === undefined) out.heartbeat_ms = 30000;
  }

  if (out.access_token === undefined) delete out.access_token;
  if (out.webhook_secret === undefined) delete out.webhook_secret;
  return out;
}

export function normalizeConfig(config: EndpointConfig): EndpointConfig {
  const payload: EndpointConfig = { revision: config.revision, endpoints: config.endpoints.map(normalizeEndpoint) };
  return payload;
}

const IPV4 = /^(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})$/;
const IPV6 = /^[0-9a-fA-F:]+$/;

function isNumericHost(host: string): boolean {
  const ipv4 = IPV4.exec(host);
  if (ipv4) return ipv4.slice(1).every((part) => Number(part) <= 255);
  return host.includes(":") && IPV6.test(host);
}

function isLoopback(host: string): boolean {
  return host === "127.0.0.1" || host === "::1" || host.startsWith("127.");
}

/** Local pre-flight mirroring the documented server rules; the server stays authoritative. */
export function validateEndpoints(endpoints: Endpoint[]): string[] {
  const problems: string[] = [];
  if (endpoints.length > MAX_ENDPOINTS) problems.push(`端点数量不能超过 ${MAX_ENDPOINTS} 个。`);

  const names = new Set<string>();
  const listeners: { host: string; port: number; name: string }[] = [];

  endpoints.forEach((endpoint, index) => {
    const label = endpoint.name?.trim() || `端点 ${index + 1}`;
    const prefix = `「${label}」`;

    if (!endpoint.name?.trim()) problems.push(`${prefix}名称不能为空。`);
    // The server skips a disabled endpoint before any other check, so it must not block a save.
    if (endpoint.enabled === false) return;

    if (names.has(endpoint.name.trim())) problems.push(`${prefix}名称重复。`);
    else names.add(endpoint.name.trim());

    const type = endpoint.type;
    if (!ENDPOINT_TYPES.some((item) => item.value === type)) {
      problems.push(`${prefix}类型无效。`);
      return;
    }

    if (usesListener(type)) {
      const host = endpoint.host?.trim() ?? "";
      if (!host) problems.push(`${prefix}需要填写监听地址。`);
      else if (!isNumericHost(host)) problems.push(`${prefix}监听地址必须是数字 IP，不能写域名。`);
      const port = endpoint.port;
      if (port !== undefined && (!Number.isInteger(port) || port < 1 || port > 65535)) {
        problems.push(`${prefix}端口必须在 1 到 65535 之间。`);
      }
      if (host && !isLoopback(host) && !hasSecret(endpoint.access_token, endpoint.access_token_set)) {
        problems.push(`${prefix}监听地址不是回环地址，必须设置访问令牌。`);
      }
      if (host && Number.isInteger(port)) {
        listeners.push({ host, port: port as number, name: label });
      }
    } else {
      const url = endpoint.url?.trim() ?? "";
      if (!url) problems.push(`${prefix}需要填写目标地址。`);
      else {
        if (/[\s]/.test(url)) problems.push(`${prefix}目标地址不能包含空格或换行。`);
        const expected = type === "reverse_ws" ? ["ws:", "wss:"] : ["http:", "https:"];
        let scheme = "";
        try {
          scheme = new URL(url).protocol;
        } catch {
          problems.push(`${prefix}目标地址不是合法 URL。`);
        }
        if (scheme && !expected.includes(scheme)) {
          problems.push(`${prefix}目标地址必须使用 ${urlSchemeHint(type)}。`);
        }
      }
    }

    if (endpoint.heartbeat_ms !== undefined && (!Number.isInteger(endpoint.heartbeat_ms) || endpoint.heartbeat_ms < 0 || endpoint.heartbeat_ms > MAX_INTERVAL_MS)) {
      problems.push(`${prefix}心跳间隔必须在 0 到 ${MAX_INTERVAL_MS} 毫秒之间。`);
    }
    if (endpoint.reconnect_ms !== undefined && (!Number.isInteger(endpoint.reconnect_ms) || endpoint.reconnect_ms < 0 || endpoint.reconnect_ms > MAX_INTERVAL_MS)) {
      problems.push(`${prefix}重连等待必须在 0 到 ${MAX_INTERVAL_MS} 毫秒之间。`);
    }
  });

  for (let i = 0; i < listeners.length; i += 1) {
    for (let j = i + 1; j < listeners.length; j += 1) {
      const a = listeners[i];
      const b = listeners[j];
      const overlaps = a.host === b.host || a.host === "0.0.0.0" || b.host === "0.0.0.0" || a.host === "::" || b.host === "::";
      if (overlaps && a.port === b.port) {
        problems.push(`「${a.name}」与「${b.name}」监听端口冲突（${a.port}）。`);
      }
    }
  }

  return problems;
}

function describeEndpoint(endpoint: Endpoint): string {
  const state = endpoint.enabled === false ? "已停用" : "已启用";
  return `${endpoint.name || "未命名"} · ${typeLabel(endpoint.type)} · ${endpointTarget(endpoint)} · ${state}`;
}

/** Human readable diff shown before an explicit save confirmation. */
export function describeChanges(before: EndpointConfig, after: EndpointConfig): string[] {
  const changes: string[] = [];
  const beforeByName = new Map(before.endpoints.map((endpoint) => [endpoint.name, endpoint]));
  const afterByName = new Map(after.endpoints.map((endpoint) => [endpoint.name, endpoint]));

  after.endpoints.forEach((endpoint) => {
    const previous = beforeByName.get(endpoint.name);
    if (!previous) {
      changes.push(`新增端点：${describeEndpoint(endpoint)}`);
      return;
    }
    const fields: string[] = [];
    if (previous.type !== endpoint.type) fields.push(`类型 ${typeLabel(previous.type)} → ${typeLabel(endpoint.type)}`);
    if (endpointTarget(previous) !== endpointTarget(endpoint)) fields.push(`地址 ${endpointTarget(previous)} → ${endpointTarget(endpoint)}`);
    if ((previous.enabled !== false) !== (endpoint.enabled !== false)) fields.push(endpoint.enabled === false ? "停用" : "启用");
    if ((previous.post_format ?? "array") !== (endpoint.post_format ?? "array")) fields.push(`消息格式 ${previous.post_format ?? "array"} → ${endpoint.post_format ?? "array"}`);
    if ((previous.heartbeat_ms ?? 30000) !== (endpoint.heartbeat_ms ?? 30000)) fields.push(`心跳 ${previous.heartbeat_ms ?? 30000} → ${endpoint.heartbeat_ms ?? 30000} 毫秒`);
    if ((previous.enable_heartbeats !== false) !== (endpoint.enable_heartbeats !== false)) fields.push(endpoint.enable_heartbeats === false ? "关闭心跳" : "开启心跳");
    if ((previous.reconnect_ms ?? 5000) !== (endpoint.reconnect_ms ?? 5000)) fields.push(`重连等待 ${previous.reconnect_ms ?? 5000} → ${endpoint.reconnect_ms ?? 5000} 毫秒`);
    if (!!previous.report_self_message !== !!endpoint.report_self_message) fields.push(endpoint.report_self_message ? "上报自己发出的消息" : "不上报自己发出的消息");
    if (endpoint.access_token !== undefined) fields.push(endpoint.access_token === "" ? "清除访问令牌" : "替换访问令牌");
    if (endpoint.webhook_secret !== undefined) fields.push(endpoint.webhook_secret === "" ? "清除签名密钥" : "替换签名密钥");
    if (fields.length) changes.push(`修改「${endpoint.name}」：${fields.join("；")}`);
  });

  before.endpoints.forEach((endpoint) => {
    if (!afterByName.has(endpoint.name)) changes.push(`移除端点：${describeEndpoint(endpoint)}`);
  });

  if ((before.sign_url ?? "") !== (after.sign_url ?? "")) {
    changes.push(`签名服务地址：${before.sign_url || "未设置"} → ${after.sign_url || "未设置"}`);
  }
  if (after.sign_api_key !== undefined) {
    changes.push(after.sign_api_key === "" ? "清除签名服务 Key" : "替换签名服务 Key");
  }
  return changes;
}
