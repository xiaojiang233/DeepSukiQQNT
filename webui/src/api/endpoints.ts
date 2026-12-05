import { request } from "./client";
import type {
  AlbumData,
  ConsoleSettings,
  Contact,
  Conversation,
  ConversationKind,
  Cursor,
  EndpointConfig,
  LogEntry,
  ManagementCapabilities,
  ManagementStatus,
  GroupMember,
  Message,
  QsignCapabilities,
  QsignConfig,
  QsignPayload,
  QsignStatus,
  SessionInfo,
  Status,
  ZoneFeed,
  SendPart,
  ZonePhoto,
} from "./types";

const conversationPath = (kind: ConversationKind, peer: string) =>
  `/api/conversations/${kind}/${encodeURIComponent(peer)}`;

/** The QR image is proxied by the WebUI backend; the browser never sees the raw login link. */
export const QR_IMAGE_PATH = "/api/login/qr";

export const messageImagePath = (id: number, index: number) => `/api/messages/${id}/images/${index}`;

export const zoneThumbnailPath = (handle: string) => `/api/qzone/thumbnails/${encodeURIComponent(handle)}`;

export const api = {
  session: () => request<SessionInfo>("/api/session"),
  login: (password: string) =>
    request<{ authenticated: boolean; csrf: string }>("/api/login", { method: "POST", body: { password } }),
  logout: () => request<{ ok: boolean }>("/api/logout", { method: "POST" }),

  status: (signal?: AbortSignal) => request<Status>("/api/status", { signal }),
  logs: (signal?: AbortSignal) => request<{ items: LogEntry[]; qqnt_available: boolean; qqnt_dropped?: number | null }>("/api/logs", { signal }),
  settings: (signal?: AbortSignal) => request<ConsoleSettings>("/api/settings", { signal }),

  contacts: (signal?: AbortSignal) =>
    request<{ friends: Contact[]; groups: Contact[] }>("/api/contacts", { signal }),
  conversations: (signal?: AbortSignal) => request<{ items: Conversation[] }>("/api/conversations", { signal }),
  messages: (kind: ConversationKind, peer: string, cursor?: Cursor | null, signal?: AbortSignal) => {
    const query = cursor ? `?before_time=${cursor.time}&before_id=${cursor.id}` : "";
    return request<{ items: Message[]; next_cursor: Cursor | null }>(conversationPath(kind, peer) + query, { signal });
  },
  sendMessage: (
    kind: ConversationKind,
    peer: string,
    payload: { text?: string; image?: string; reply_to?: string; parts?: SendPart[] },
  ) => request<{ ok: boolean }>(conversationPath(kind, peer), { method: "POST", body: payload }),
  groupMembers: (peer: string, signal?: AbortSignal) =>
    request<{ members: GroupMember[] }>(`/api/conversations/group/${encodeURIComponent(peer)}/members`, { signal }),
  syncHistory: (kind: ConversationKind, peer: string) =>
    request<{ added: number }>(`${conversationPath(kind, peer)}/history`, { method: "POST", body: {} }),

  managementStatus: (signal?: AbortSignal) => request<ManagementStatus>("/api/management/status", { signal }),
  managementCapabilities: (signal?: AbortSignal) =>
    request<ManagementCapabilities>("/api/management/capabilities", { signal }),
  managementConfig: (signal?: AbortSignal) => request<EndpointConfig>("/api/management/config", { signal }),
  sukiSetting: (signal?: AbortSignal) => request<import("./types").SukiSetting>("/api/management/suki", { signal }),
  saveSukiSetting: (revision: string, enabled: boolean) =>
    request<import("./types").SukiSetting>("/api/management/suki/save", { method: "POST", body: { revision, enabled } }),
  managementValidate: (payload: EndpointConfig) =>
    request<{ valid: boolean; restart_required: boolean }>("/api/management/validate", { method: "POST", body: payload }),
  managementSave: (payload: EndpointConfig) =>
    request<EndpointConfig>("/api/management/save", { method: "POST", body: payload }),
  startLogin: () => request<{ started: boolean }>("/api/management/login/start", { method: "POST", body: {} }),
  qqLogout: (startLogin = true) => request<{ ok: boolean }>("/api/management/logout", { method: "POST", body: { start_login: startLogin } }),

  qsignConfig: (signal?: AbortSignal) => request<QsignConfig>("/api/qsign/config", { signal }),
  qsignStatus: (signal?: AbortSignal) => request<QsignStatus>("/api/qsign/status", { signal }),
  qsignCapabilities: (signal?: AbortSignal) => request<QsignCapabilities>("/api/qsign/capabilities", { signal }),
  qsignInstall: (signal?: AbortSignal) => request<import("./types").QsignInstall>("/api/qsign/install", { signal }),
  qsignInstallStart: () => request<import("./types").QsignInstall>("/api/qsign/install", { method: "POST", body: {} }),
  qsignValidate: (payload: QsignPayload) =>
    request<QsignConfig>("/api/qsign/validate", { method: "POST", body: payload }),
  qsignSave: (payload: QsignPayload) => request<QsignConfig>("/api/qsign/save", { method: "POST", body: payload }),

  feeds: (pos = 0, signal?: AbortSignal) =>
    request<ZoneFeed>(`/api/qzone/feeds?pos=${pos}`, { signal }),
  albums: (signal?: AbortSignal) => request<{ data: AlbumData | null }>("/api/qzone/albums", { signal }),
  photos: (albumId: string, signal?: AbortSignal) =>
    request<{ photos: ZonePhoto[]; total?: number }>(`/api/qzone/albums/${encodeURIComponent(albumId)}/photos`, { signal }),
  publish: (payload: { text: string; images: string[]; visibility: string }) =>
    request<{ ok: boolean; data: unknown }>("/api/qzone/publish", { method: "POST", body: payload }),
  zoneAction: (operation: string, payload: Record<string, unknown>) =>
    request<{ ok: boolean; data: unknown }>(`/api/qzone/actions/${operation}`, { method: "POST", body: payload }),
};
