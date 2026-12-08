import { useMemo } from "react";
import type { LucideIcon } from "lucide-react";
import {
  Activity,
  ChevronRight,
  KeyRound,
  Network,
  QrCode,
  Radio,
  RefreshCw,
  Server,
} from "lucide-react";
import { api } from "../api/endpoints";
import { describeError } from "../api/client";
import type { ConversationTarget } from "../api/types";
import { SukiGlassCard, SukiButton, SukiSurface, SukiCapsule } from "../components/SukiGlass";
import { Avatar } from "../components/Avatar";
import { EmptyState, ErrorState, SkeletonRows } from "../components/States";
import { Banner, Panel, Pill, Tag, type Tone } from "../components/Ui";
import { useResource } from "../hooks/useResource";
import { useStatus } from "../app/StatusContext";
import type { PageId } from "../app/nav";
import { formatClock, formatRelative, messageText, truncate } from "../utils/format";

type Tile = {
  id: string;
  label: string;
  icon: LucideIcon;
  tone: Tone;
  value: string;
  detail: string;
};

export function OverviewPage({
  onNavigate,
  onOpenConversation,
}: {
  onNavigate: (page: PageId) => void;
  onOpenConversation: (target: ConversationTarget) => void;
}) {
  const { status: lastStatus, error, loading, updatedAt, reload } = useStatus();
  // A failed poll must not claim the last successful result is current.
  const status = error ? null : lastStatus;
  const conversations = useResource((signal) => api.conversations(signal), []);
  const logs = useResource((signal) => api.logs(signal), []);

  const botAccount = status?.qq === "online" ? status.account : null;
  const botId = botAccount?.user_id ? String(botAccount.user_id) : undefined;
  const botName = botAccount?.nickname?.trim() || (status?.qq === "online" ? "昵称未获取" :
    status?.qq === "offline" ? "机器人未登录" : loading && !error ? "正在读取…" : "账号状态未知");

  const observed = updatedAt ? formatClock(updatedAt) : "尚未获取";

  const tiles = useMemo<Tile[]>(() => {
    const account = status?.account;
    const accountText = account?.nickname
      ? `${account.nickname}${account.user_id ? ` · QQ ${account.user_id}` : ""}`
      : account?.user_id
        ? `QQ ${account.user_id}`
        : "";

    const qq: Tile =
      status === null
        ? {
            id: "qq",
            label: "QQ 会话",
            icon: Activity,
            tone: "unknown",
            value: loading ? "读取中" : "未知",
            detail: error ? describeError(error) : "正在读取会话状态",
          }
        : status.qq === "online"
          ? {
              id: "qq",
              label: "QQ 会话",
              icon: Activity,
              tone: "ok",
              value: "在线",
              detail: accountText || "账号已登录",
            }
          : status.qq === "offline"
            ? {
                id: "qq",
                label: "QQ 会话",
                icon: Activity,
                tone: "warn",
                value: "未在线",
                detail: "OneBot 可达，但 QQ 会话未登录或已掉线",
              }
            : {
                id: "qq",
                label: "QQ 会话",
                icon: Activity,
                tone: "unknown",
                value: "未知",
                detail: "OneBot 不可达，无法判断 QQ 会话",
              };

    const onebot: Tile =
      status === null
        ? {
            id: "onebot",
            label: "OneBot 端点",
            icon: Server,
            tone: "unknown",
            value: loading ? "读取中" : "未知",
            detail: error ? describeError(error) : "正在探测 OneBot 端点",
          }
        : status.onebot === "available"
          ? {
              id: "onebot",
              label: "OneBot 端点",
              icon: Server,
              tone: "ok",
              value: "可连接",
              detail: "WebUI 能调用 OneBot 动作",
            }
          : {
              id: "onebot",
              label: "OneBot 端点",
              icon: Server,
              tone: "danger",
              value: "不可达",
              detail: "端点未监听、地址错误或令牌不匹配",
            };

    const stream: Tile =
      status === null
        ? {
            id: "stream",
            label: "事件流",
            icon: Radio,
            tone: "unknown",
            value: loading ? "读取中" : "未知",
            detail: error ? describeError(error) : "正在读取事件订阅状态",
          }
        : status.event_stream
          ? {
              id: "stream",
              label: "事件流",
              icon: Radio,
              tone: "ok",
              value: "已连接",
              detail: "正在接收 OneBot 事件",
            }
          : {
              id: "stream",
              label: "事件流",
              icon: Radio,
              tone: "warn",
              value: "未连接",
              detail: "断线期间的消息不会自动补齐",
            };

    const management = status?.qsign_management;
    const qsign: Tile =
      status === null
        ? {
            id: "qsign",
            label: "签名服务",
            icon: KeyRound,
            tone: "unknown",
            value: loading ? "读取中" : "未知",
            detail: error ? describeError(error) : "正在读取签名服务健康检查",
          }
        : status.qsign === "healthy"
          ? {
              id: "qsign",
              label: "签名服务",
              icon: KeyRound,
              tone: management && !management.runtime_ready ? "warn" : "ok",
              value: "健康",
              detail: management
                ? `worker ${management.worker_count} 个 · 运行时${management.runtime_ready ? "已就绪" : "未就绪"}`
                : "健康检查通过；未配置管理令牌，无法读取 worker",
            }
          : status.qsign === "unhealthy"
            ? {
                id: "qsign",
                label: "签名服务",
                icon: KeyRound,
                tone: "warn",
                value: "响应异常",
                detail: "健康检查返回了非 200 状态",
              }
            : {
                id: "qsign",
                label: "签名服务",
                icon: KeyRound,
                tone: "unknown",
                value: "不可达",
                detail: "无法连接签名服务；登录与签名可能失败",
              };

    return [qq, onebot, stream, qsign];
  }, [status, loading, error]);

  const attention = tiles.filter((tile) => tile.tone === "warn" || tile.tone === "danger" || tile.tone === "unknown").length;
  const healthLabel = !status ? (loading ? "正在检查…" : "状态未知") : attention === 0 ? "全部正常" : `${attention} 项需查看`;

  const recentConversations = conversations.data?.items.slice(0, 6) ?? [];
  const recentEvents = logs.data?.items.slice(0, 8) ?? [];

  return (
    <>
      {error && (
        <Banner tone="danger" title="无法读取运行状态" action={
          <SukiButton type="button" className="btn btn-secondary btn-sm" onClick={reload}>
            <RefreshCw size={14} aria-hidden="true" /> 重试
          </SukiButton>
        }>
          {describeError(error)}。下方各项显示为“未知”，不代表服务正常。
        </Banner>
      )}

      {status && status.qq !== "online" && (
        <Banner tone="warn" title={status.qq === "offline" ? "QQ 会话未在线" : "无法确认 QQ 会话状态"} action={
          <SukiButton type="button" className="btn btn-secondary btn-sm" onClick={() => onNavigate("login")}>
            打开 QQ 登录
          </SukiButton>
        }>
          {status.qq === "offline"
            ? "消息收发和空间操作在登录前不可用。"
            : "OneBot 不可达，页面不会把未知状态当作正常。"}
        </Banner>
      )}

      <SukiSurface className="suki-health panel" aria-labelledby="suki-health-title">
        <div className="panel-head">
          <div className="suki-health-heading">
            <h2 id="suki-health-title"><SukiCapsule>服务状态</SukiCapsule></h2>
            <Pill tone={status ? (attention ? "warn" : "ok") : "unknown"}>{healthLabel}</Pill>
          </div>
          <span className="suki-section-meta">最近检查 · {observed}</span>
        </div>
        <div className="status-grid">
          {tiles.map((tile) => {
            const Icon = tile.icon;
            return (
              <article className="status-tile" key={tile.id}>
                <div className="status-tile-head">
                  <Icon size={16} aria-hidden="true" />
                  {tile.label}
                </div>
                <div className="status-tile-value">
                  <Pill tone={tile.tone}>{tile.value}</Pill>
                </div>
                <p className="status-tile-detail">{tile.detail}</p>
              </article>
            );
          })}
        </div>
      </SukiSurface>

      <section className="suki-hero" aria-labelledby="bot-account-heading">
        <div className="suki-hero-art" aria-hidden="true" />
        <SukiGlassCard className="bot-account">
          <Avatar key={botId ?? "offline"} kind="user" id={botId} label={botAccount?.nickname || "Q"} size="lg" />
          <div className="bot-account-copy">
            <h2 id="bot-account-heading"><SukiCapsule>机器人账号</SukiCapsule></h2>
            <strong className="bot-account-name" title={botName}>{botName}</strong>
            <div className="bot-account-meta">
              {botId && <span className="bot-account-id">QQ {botId}</span>}
              <Pill tone={status?.qq === "online" ? "ok" : status?.qq === "offline" ? "warn" : "unknown"}>
                {status?.qq === "online" ? "在线" : status?.qq === "offline" ? "未登录" : "未知"}
              </Pill>
            </div>
          </div>
        </SukiGlassCard>
      </section>

      <nav className="suki-shortcuts" aria-label="快捷入口">
        <span><SukiCapsule>快捷入口</SukiCapsule></span>
        <div>
          {([
            { id: "login", label: "QQ 登录", icon: QrCode },
            { id: "network", label: "网络配置", icon: Network },
            { id: "qsign", label: "签名服务", icon: KeyRound },
          ] as const).map(({ id, label, icon: Icon }) => (
            <SukiButton className="suki-quick-action" key={id} type="button" onClick={() => onNavigate(id)}>
              <Icon size={15} aria-hidden="true" />{label}<ChevronRight size={13} aria-hidden="true" />
            </SukiButton>
          ))}
        </div>
      </nav>

      <div className="overview-columns">
        <Panel
          title="最近会话"
          actions={
            <SukiButton type="button" className="btn btn-link" onClick={() => onNavigate("messages")}>
              查看全部
            </SukiButton>
          }
          bodyClassName="tight"
        >
          {conversations.loading && !conversations.data ? (
            <SkeletonRows rows={4} />
          ) : conversations.error ? (
            <ErrorState message={describeError(conversations.error)} onRetry={conversations.reload} />
          ) : recentConversations.length === 0 ? (
            <EmptyState
              title="还没有会话"
              description="收到消息或同步历史后，会话会出现在这里。"
              action={
                <SukiButton type="button" className="btn btn-secondary btn-sm" onClick={() => onNavigate("contacts")}>
                  从联系人发起会话
                </SukiButton>
              }
            />
          ) : (
            <ul>
              {recentConversations.map((item) => (
                <li key={`${item.kind}:${item.peer}`}>
                  <button
                    type="button"
                    className="list-row"
                    onClick={() =>
                      onOpenConversation({ kind: item.kind, peer: item.peer, name: item.name || item.peer })
                    }
                  >
                    <Avatar kind={item.kind === "group" ? "group" : "user"} id={item.peer} label={item.name || item.peer} />
                    <span className="list-row-main">
                      <span className="list-row-title">{item.name || item.peer}</span>
                      <span className="list-row-sub">
                        {item.direction === "out" ? "我：" : ""}
                        {truncate(messageText(item.message) || "[空消息]", 40)}
                      </span>
                    </span>
                    <span className="list-row-meta">
                      <Tag>{item.kind === "group" ? "群" : "私聊"}</Tag>
                      <br />
                      {formatRelative(item.time)}
                    </span>
                  </button>
                </li>
              ))}
            </ul>
          )}
        </Panel>

        <div className="page-grid">
          <Panel title="运行信息">
            <dl className="kv-list">
              <div className="kv">
                <dt>账号</dt>
                <dd>
                  {status?.account?.nickname || status?.account?.user_id
                    ? `${status.account.nickname ?? "未获取昵称"}${
                        status.account.user_id ? ` · QQ ${status.account.user_id}` : ""
                      }`
                    : "未获取"}
                </dd>
              </div>
              <div className="kv">
                <dt>QQNT 版本</dt>
                <dd>{status?.version?.app_version ?? "未获取"}</dd>
              </div>
              <div className="kv">
                <dt>协议版本</dt>
                <dd>{status?.version?.protocol_version ?? "未获取"}</dd>
              </div>
              <div className="kv">
                <dt>签名管理接口</dt>
                <dd>
                  {status?.qsign_management
                    ? "可用"
                    : status?.qsign_management_error
                      ? "不可用或鉴权失败"
                      : "未配置"}
                </dd>
              </div>
              <div className="kv">
                <dt>事件来源</dt>
                <dd>{logs.data?.qqnt_available ? "WebUI 与 QQNT 管理日志" : "仅 WebUI 事件"}</dd>
              </div>
            </dl>
          </Panel>

          <Panel
            title="最近事件"
            actions={
              <SukiButton type="button" className="btn btn-link" onClick={() => onNavigate("logs")}>
                全部日志
              </SukiButton>
            }
            bodyClassName="tight"
          >
            {logs.loading && !logs.data ? (
              <SkeletonRows rows={4} height="2rem" />
            ) : logs.error ? (
              <ErrorState message={describeError(logs.error)} onRetry={logs.reload} />
            ) : recentEvents.length === 0 ? (
              <EmptyState title="暂无事件" description="只有真实产生并带有来源的事件才会显示在这里。" />
            ) : (
              <ul>
                {recentEvents.map((item, index) => (
                  <li className="event-item" key={`${item.time}-${index}`}>
                    <span className="event-item-time">{formatClock(item.time * 1000)}</span>
                    <span className="event-item-body">
                      <strong>{item.message}</strong>
                      <span className="event-item-source">
                        {item.source} · {item.level}
                      </span>
                    </span>
                  </li>
                ))}
              </ul>
            )}
          </Panel>
        </div>
      </div>
    </>
  );
}
