export type Segment = { type: string; data?: Record<string, unknown> };

export type ConversationKind = "private" | "group";

export type ConversationTarget = { kind: ConversationKind; peer: string; name: string };

export type Conversation = {
  kind: ConversationKind;
  peer: string;
  name: string;
  time: number;
  message: Segment[];
  direction: "in" | "out";
};

export type Message = {
  id: number;
  sender: string;
  name: string;
  time: number;
  message: Segment[];
  direction: "in" | "out";
  delivery: string;
  source_id?: string | null;
};

export type GroupMember = { user_id: string; name: string };

export type SendPart =
  | { type: "text"; text: string }
  | { type: "at"; qq: string; name?: string }
  | { type: "face"; id: number };

export type Cursor = { time: number; id: number };

export type Contact = {
  user_id?: number;
  nickname?: string;
  remark?: string;
  group_id?: number;
  group_name?: string;
  member_count?: number;
};

export type Status = {
  qq: "online" | "offline" | "unknown";
  onebot: "available" | "unavailable";
  qsign: "healthy" | "unhealthy" | "unavailable";
  login_sign?: "healthy" | "unhealthy" | "unavailable" | "unknown";
  event_stream: boolean;
  account?: { user_id?: number | string; nickname?: string } | null;
  version?: { app_name?: string; app_version?: string; protocol_version?: string } | null;
  qsign_management?: { api_version?: string; ok?: boolean; worker_count: number; runtime_ready: boolean } | null;
  qsign_management_error?: string;
};

export type EndpointType = "http" | "ws" | "http_ws" | "reverse_ws" | "reverse_http";

export type Endpoint = {
  name: string;
  type: EndpointType;
  enabled?: boolean;
  host?: string;
  port?: number;
  url?: string;
  access_token?: string;
  access_token_set?: boolean;
  webhook_secret?: string;
  webhook_secret_set?: boolean;
  url_secret_hidden?: boolean;
  post_format?: string;
  heartbeat_ms?: number;
  enable_heartbeats?: boolean;
  reconnect_ms?: number;
  report_self_message?: boolean;
};

export type EndpointConfig = {
  revision: string;
  endpoints: Endpoint[];
  sign_url?: string;
  sign_url_has_query?: boolean;
  sign_api_key_set?: boolean;
  sign_api_key?: string;
};

export type ManagementStatus = { state: string; online: boolean; reconnecting: boolean; sign_url?: string; sign_url_hidden?: boolean; sign_url_from_cli?: boolean };
export type SukiSetting = { revision: string; enabled: boolean; active: boolean; forced_off: boolean };

export type ManagementCapabilities = { api_version: string; app_version: string; capabilities: string[] };

export type QsignSettings = { max_workers: number; worker_idle_seconds: number };

export type QsignConfig = { revision: string; restart_required: boolean; settings: QsignSettings };

export type QsignPayload = { revision: string; settings: QsignSettings };

export type QsignStatus = { api_version?: string; ok?: boolean; worker_count: number; runtime_ready: boolean };

export type QsignCapabilities = { api_version?: string; capabilities?: string[] };
export type QsignInstall = { supported: boolean; reason: string; state: "idle" | "downloading" | "installing" | "starting" | "ready" | "failed"; message: string; version: string; phase?: string; downloaded_bytes?: number; total_bytes?: number | null; source?: string; installed?: boolean };

export type Album = { id: string; name: string; desc?: string; total?: number };

export type AlbumData = { albumListModeSort?: Album[]; albumList?: Album[] };

export type ZonePhoto = { id: string; name: string; thumbnail: string | null };

export type ZoneComment = {
  id: string;
  content: string;
  name: string;
  user_id: string;
  time: number | null;
};

export type ZonePost = {
  tid: string;
  content: string;
  time: number | null;
  name: string;
  user_id: string;
  source: string;
  images: string[];
  comments: ZoneComment[];
};

export type ZoneFeed = { items: ZonePost[]; next_pos: number; has_more: boolean };

export type LogEntry = { time: number; time_ms?: number; sequence?: number; category?: string; level: string; source: string; message: string };

export type ConsoleSettings = {
  onebot_token_set: boolean;
  management_configured: boolean;
  qsign_url_overridden: boolean;
  qsign_management_configured: boolean;
  secure_cookie: boolean;
  qr_file_configured: boolean;
  onebot_ws_override: boolean;
};

export type SessionInfo = { authenticated: boolean; csrf?: string };
