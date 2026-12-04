import type { Segment } from "../api/types";
import { faceLabel } from "../data/faces";

const pad = (value: number) => String(value).padStart(2, "0");

export function formatClock(milliseconds: number): string {
  const date = new Date(milliseconds);
  return `${pad(date.getHours())}:${pad(date.getMinutes())}:${pad(date.getSeconds())}`;
}

export function formatTimeOfDay(seconds: number): string {
  const date = new Date(seconds * 1000);
  return `${pad(date.getHours())}:${pad(date.getMinutes())}`;
}

export function formatDateTime(seconds: number): string {
  const date = new Date(seconds * 1000);
  return `${date.getFullYear()}-${pad(date.getMonth() + 1)}-${pad(date.getDate())} ${pad(date.getHours())}:${pad(
    date.getMinutes(),
  )}`;
}

export function formatRelative(seconds: number, now = Date.now()): string {
  const delta = Math.round(now / 1000 - seconds);
  if (!Number.isFinite(delta)) return "时间不明";
  if (delta < 45) return "刚刚";
  if (delta < 3600) return `${Math.floor(delta / 60)} 分钟前`;
  if (delta < 86400) return `${Math.floor(delta / 3600)} 小时前`;
  if (delta < 86400 * 7) return `${Math.floor(delta / 86400)} 天前`;
  return formatDateTime(seconds);
}

export function dayLabel(seconds: number): string {
  const date = new Date(seconds * 1000);
  const today = new Date();
  const sameDay = (a: Date, b: Date) =>
    a.getFullYear() === b.getFullYear() && a.getMonth() === b.getMonth() && a.getDate() === b.getDate();
  if (sameDay(date, today)) return "今天";
  const yesterday = new Date(today.getTime() - 86400000);
  if (sameDay(date, yesterday)) return "昨天";
  return `${date.getFullYear()}-${pad(date.getMonth() + 1)}-${pad(date.getDate())}`;
}

export function formatBytes(bytes: number): string {
  if (bytes < 1024) return `${bytes} B`;
  if (bytes < 1024 * 1024) return `${(bytes / 1024).toFixed(1)} KB`;
  return `${(bytes / (1024 * 1024)).toFixed(2)} MB`;
}

function dataText(segment: Segment): string {
  const value = segment.data?.text;
  return typeof value === "string" ? value : "";
}

export type QuotePreview = { localId: number | null; name: string; text: string };

export function readQuote(segment: Segment): QuotePreview | null {
  const quote = segment.data?.quote;
  if (!quote || typeof quote !== "object") return null;
  const record = quote as Record<string, unknown>;
  const text = typeof record.text === "string" ? record.text : "";
  const name = typeof record.name === "string" ? record.name : "";
  if (!text && !name) return null;
  return { localId: typeof record.local_id === "number" ? record.local_id : null, name, text };
}

export function atLabel(qq: unknown, name: unknown): string {
  if (qq === "all") return "@全体成员";
  const raw = typeof name === "string" ? name.trim() : "";
  if (raw.startsWith("@")) return raw;
  if (raw) return `@${raw}`;
  if (qq === undefined || qq === null || String(qq) === "") return "@";
  return `@${String(qq)}`;
}

/** Renders an untrusted segment as plain text; nothing is ever injected as HTML. */
export function segmentText(segment: Segment): string {
  switch (segment.type) {
    case "text":
      return dataText(segment);
    case "image":
      return "[图片]";
    case "face":
      return faceLabel(segment.data?.id);
    case "mface": {
      const summary = segment.data?.summary;
      return typeof summary === "string" && summary.trim() ? summary.trim() : "[商城表情]";
    }
    case "reply": {
      const quote = readQuote(segment);
      if (!quote) return "[回复]";
      return `[回复 ${quote.name || "原消息"}：${quote.text || "空消息"}]`;
    }
    case "at":
      return atLabel(segment.data?.qq, segment.data?.name);
    case "record":
      return "[语音]";
    case "video":
      return "[视频]";
    case "file":
      return "[文件]";
    case "dice":
      return "[骰子]";
    case "rps":
      return "[猜拳]";
    case "poke":
      return "[戳一戳]";
    default:
      return "[消息]";
  }
}

export function messageText(segments: Segment[] | undefined): string {
  if (!Array.isArray(segments)) return "";
  return segments.map(segmentText).join("");
}

export function truncate(text: string, max: number): string {
  return text.length > max ? `${text.slice(0, max)}…` : text;
}
