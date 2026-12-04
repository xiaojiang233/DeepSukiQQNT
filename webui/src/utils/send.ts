import { toApiError } from "../api/client";

export type SendOutcome = "failed" | "unknown";

/**
 * A 4xx answer means the request was rejected before QQNT was asked to send, so
 * nothing left this client. The WebUI only answers 502 "OneBot 请求失败" when
 * OneBot replied with a non-ok response, which also means nothing was queued.
 * Anything else (gateway error, timeout, dropped connection) may or may not
 * have been delivered and must never be retried automatically.
 */
export function classifySendError(error: unknown): SendOutcome {
  const api = toApiError(error);
  if (api.status >= 400 && api.status < 500) return "failed";
  if (api.status === 502 && api.message === "OneBot 请求失败") return "failed";
  return "unknown";
}
