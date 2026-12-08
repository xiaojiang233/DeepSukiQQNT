import { useCallback, useEffect, useMemo, useRef, useState } from "react";
import { ArrowLeft, AtSign, ImagePlus, Info, RefreshCw, Send, Users, MessageCircle, Sticker, X } from "lucide-react";
import { api } from "../api/endpoints";
import { ApiError, describeError, isAbort, toApiError } from "../api/client";
import type { Conversation, ConversationTarget, Cursor, GroupMember, Message, Segment } from "../api/types";
import { SukiTextarea, SukiFileButton, SukiInput, SukiTabs } from "../components/SukiControls";
import { useSukiGlass, SukiButton, SukiSurface, SukiCapsule } from "../components/SukiGlass";
import { GlassSearch, type GlassSearchLayer } from "../components/liquid-glass/glass-search";
import { GlassButtonGroup, GlassButtonGroupItem } from "../components/liquid-glass/glass-button-group";
import { MessageBody } from "../components/MessageBody";
import { searchFaces } from "../data/faces";
import { Avatar } from "../components/Avatar";
import { EmptyState, ErrorState, SkeletonRows } from "../components/States";
import { Banner, Tag } from "../components/Ui";
import { useToast } from "../components/Toast";
import { useMediaQuery } from "../hooks/useMediaQuery";
import { useResource } from "../hooks/useResource";
import { useVisibleInterval } from "../hooks/useVisibleInterval";
import { useStatus } from "../app/StatusContext";
import { buildParts, faceToken, hasDraftContent, insertFaceToken, type DraftPart, type MentionDraft } from "../utils/draft";
import { atLabel, dayLabel, formatTimeOfDay, messageText } from "../utils/format";
import { MAX_IMAGE_BYTES, readImage, validateImageFile, type LocalImage } from "../utils/images";
import { classifySendError } from "../utils/send";

export type { ConversationTarget };

type ReplyDraft = { sourceId: string; name: string; text: string };

type PendingSend = {
  id: number;
  key: string;
  target: ConversationTarget;
  parts: DraftPart[];
  reply: ReplyDraft | null;
  image: LocalImage | null;
  state: "sending" | "failed" | "unknown";
  error?: string;
};

type MemberState = { peer: string; items: GroupMember[]; error: string | null; loading: boolean };

function pendingSegments(parts: DraftPart[], reply: ReplyDraft | null): Segment[] {
  const segments: Segment[] = [];
  if (reply) segments.push({ type: "reply", data: { quote: { name: reply.name, text: reply.text } } });
  for (const part of parts) {
    if (part.type === "text") segments.push({ type: "text", data: { text: part.text } });
    else if (part.type === "at") segments.push({ type: "at", data: { qq: part.qq, name: part.name } });
    else segments.push({ type: "face", data: { id: String(part.id) } });
  }
  return segments;
}

type PageState = { key: string; items: Message[]; next: Cursor | null };
type OlderState = { key: string; items: Message[]; more: boolean };

const POLL_MS = 10_000;

const keyOf = (target: ConversationTarget) => `${target.kind}:${target.peer}`;

function mergeMessages(...groups: Message[][]): Message[] {
  const map = new Map<number, Message>();
  for (const group of groups) for (const item of group) map.set(item.id, item);
  return [...map.values()].sort((a, b) => a.time - b.time || a.id - b.id);
}

export function MessagesPage({
  pending,
  onPendingConsumed,
}: {
  pending: ConversationTarget | null;
  onPendingConsumed: () => void;
}) {
  const { status } = useStatus();
  const toast = useToast();
  const conversations = useResource((signal) => api.conversations(signal), []);

  const [current, setCurrent] = useState<ConversationTarget | null>(null);
  const [view, setView] = useState<"list" | "chat">("list");
  const compact = useMediaQuery("(max-width: 760px)");
  const chatHeading = useRef<HTMLElement>(null);
  const listHeading = useRef<HTMLHeadingElement>(null);
  const selectedRow = useRef<HTMLButtonElement>(null);
  const previousView = useRef(view);
  useEffect(() => {
    if (view === previousView.current) return;
    previousView.current = view;
    if (!compact) return;
    const focusTarget = view === "chat" ? chatHeading.current : selectedRow.current || listHeading.current;
    focusTarget?.focus({ preventScroll: true });
  }, [compact, view]);
  const [infoOpen, setInfoOpen] = useState(false);
  const [query, setQuery] = useState("");
  const [chatKind, setChatKind] = useState<"all" | "group" | "private">("all");
  const glass = useSukiGlass();

  const [page, setPage] = useState<PageState | null>(null);
  const [pageError, setPageError] = useState<{ key: string; error: ApiError } | null>(null);
  const [pageLoading, setPageLoading] = useState(false);
  const [pageToken, setPageToken] = useState(0);
  const [older, setOlder] = useState<OlderState | null>(null);
  const [loadingOlder, setLoadingOlder] = useState(false);

  const [pendingSends, setPendingSends] = useState<PendingSend[]>([]);
  const [text, setText] = useState("");
  const [image, setImage] = useState<LocalImage | null>(null);
  const [mentions, setMentions] = useState<MentionDraft[]>([]);
  const [reply, setReply] = useState<ReplyDraft | null>(null);
  const [picker, setPicker] = useState<"face" | "at" | null>(null);
  const [faceQuery, setFaceQuery] = useState("");
  const [memberQuery, setMemberQuery] = useState("");
  const [memberState, setMemberState] = useState<MemberState | null>(null);
  const [cursor, setCursor] = useState(0);
  const [closedSlash, setClosedSlash] = useState("");
  const [suggestionIndex, setSuggestionIndex] = useState(0);
  const [flashId, setFlashId] = useState<number | null>(null);
  const [syncing, setSyncing] = useState(false);

  const listRef = useRef<HTMLDivElement>(null);
  const composerRef = useRef<HTMLTextAreaElement>(null);
  const flashTimer = useRef<number | null>(null);
  const stickToBottom = useRef(true);
  const restoreScroll = useRef<number | null>(null);

  const key = current ? keyOf(current) : "";
  const keyRef = useRef(key);
  keyRef.current = key;

  const reloadPage = useCallback(() => setPageToken((value) => value + 1), []);

  useEffect(() => {
    setText("");
    setImage(null);
    setMentions([]);
    setReply(null);
    setPicker(null);
    setFaceQuery("");
    setMemberQuery("");
    setCursor(0);
  }, [key]);

  useEffect(() => () => {
    if (flashTimer.current) window.clearTimeout(flashTimer.current);
  }, []);

  useEffect(() => {
    if (!pending) return;
    setCurrent(pending);
    setView("chat");
    onPendingConsumed();
  }, [pending, onPendingConsumed]);

  useEffect(() => {
    if (!current) return;
    const controller = new AbortController();
    let active = true;
    setPageLoading(true);
    api
      .messages(current.kind, current.peer, null, controller.signal)
      .then((result) => {
        if (!active) return;
        setPage({ key, items: result.items, next: result.next_cursor });
        setPageError(null);
        setPageLoading(false);
      })
      .catch((error: unknown) => {
        if (!active || isAbort(error)) return;
        setPageError({ key, error: toApiError(error) });
        setPageLoading(false);
      });
    return () => {
      active = false;
      controller.abort();
    };
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [key, pageToken]);

  useVisibleInterval(() => {
    conversations.reload();
    if (keyRef.current) reloadPage();
  }, POLL_MS);

  const activePage = page && page.key === key ? page : null;
  const activeError = pageError && pageError.key === key ? pageError.error : null;
  const activeOlder = older && older.key === key ? older : null;

  const messages = useMemo(
    () => mergeMessages(activeOlder?.items ?? [], activePage?.items ?? []),
    [activeOlder, activePage],
  );
  const hasMoreOlder = activeOlder ? activeOlder.more : activePage !== null && activePage.next !== null;
  const visiblePending = useMemo(
    () => pendingSends.filter((item) => item.key === key),
    [pendingSends, key],
  );

  useEffect(() => {
    const element = listRef.current;
    if (!element) return;
    if (restoreScroll.current !== null) {
      element.scrollTop += element.scrollHeight - restoreScroll.current;
      restoreScroll.current = null;
      return;
    }
    if (stickToBottom.current) element.scrollTop = element.scrollHeight;
  }, [messages, visiblePending.length, key]);

  const openConversation = useCallback((target: ConversationTarget) => {
    setCurrent(target);
    setView("chat");
    setInfoOpen(false);
    stickToBottom.current = true;
  }, []);

  const loadOlder = async () => {
    if (!current || loadingOlder || messages.length === 0) return;
    const oldest = messages[0];
    const element = listRef.current;
    const previousHeight = element?.scrollHeight ?? 0;
    setLoadingOlder(true);
    try {
      const result = await api.messages(current.kind, current.peer, { time: oldest.time, id: oldest.id });
      restoreScroll.current = previousHeight;
      setOlder({ key, items: mergeMessages(activeOlder?.items ?? [], result.items), more: result.next_cursor !== null });
    } catch (caught) {
      toast({ tone: "danger", title: "加载更早消息失败", detail: describeError(caught) });
    } finally {
      setLoadingOlder(false);
    }
  };

  const syncHistory = async () => {
    if (!current || syncing) return;
    setSyncing(true);
    try {
      const result = await api.syncHistory(current.kind, current.peer);
      toast({
        tone: "ok",
        title: `已同步 ${result.added} 条近期消息`,
        detail: "可获取的历史范围取决于 QQNT 接口，断线期间的消息不会自动补齐。",
      });
      reloadPage();
      conversations.reload();
    } catch (caught) {
      toast({ tone: "danger", title: "同步历史失败", detail: describeError(caught) });
    } finally {
      setSyncing(false);
    }
  };

  const send = useCallback(
    async (
      target: ConversationTarget,
      payload: { parts: DraftPart[]; reply: ReplyDraft | null; image: LocalImage | null },
      existingId?: number,
    ) => {
      const targetKey = keyOf(target);
      const id = existingId ?? Date.now();
      setPendingSends((items) => [
        ...items.filter((item) => item.id !== id),
        { id, key: targetKey, target, parts: payload.parts, reply: payload.reply, image: payload.image, state: "sending" },
      ]);
      try {
        await api.sendMessage(target.kind, target.peer, {
          reply_to: payload.reply?.sourceId,
          parts: payload.parts,
          image: payload.image?.base64,
        });
        setPendingSends((items) => items.filter((item) => item.id !== id));
        if (targetKey === keyRef.current) reloadPage();
        conversations.reload();
        toast({ tone: "ok", title: "消息已发送" });
      } catch (caught) {
        const outcome = classifySendError(caught);
        const message = describeError(caught);
        setPendingSends((items) =>
          items.map((item) => (item.id === id ? { ...item, state: outcome, error: message } : item)),
        );
        toast({
          tone: outcome === "failed" ? "danger" : "warn",
          title: outcome === "failed" ? "发送失败" : "发送结果未知",
          detail:
            outcome === "failed"
              ? message
              : `${message}。消息可能已经送达，页面不会自动重发；确认后可手动再次发送。`,
        });
      }
    },
    [conversations, reloadPage, toast],
  );

  const submit = () => {
    const parts = buildParts(text, mentions);
    if (!current || (!image && !hasDraftContent(parts))) return;
    const payload = { parts, reply, image };
    setText("");
    setImage(null);
    setMentions([]);
    setReply(null);
    setPicker(null);
    void send(current, payload);
  };

  const slash = faceToken(text, cursor);
  const slashKey = slash ? `${slash.start}:${slash.query}` : "";
  const suggestions = slash && closedSlash !== slashKey ? searchFaces(slash.query).slice(0, 8) : [];
  const activeSuggestion = Math.min(suggestionIndex, Math.max(suggestions.length - 1, 0));

  useEffect(() => {
    setSuggestionIndex(0);
  }, [slashKey]);

  useEffect(() => {
    if (picker !== "at" || current?.kind !== "group") return;
    const peer = current.peer;
    const controller = new AbortController();
    setMemberState({ peer, items: [], error: null, loading: true });
    api
      .groupMembers(peer, controller.signal)
      .then((result) =>
        setMemberState((state) => (state?.peer === peer ? { peer, items: result.members, error: null, loading: false } : state)),
      )
      .catch((error: unknown) => {
        if (isAbort(error)) return;
        setMemberState({ peer, items: [], error: describeError(error), loading: false });
      });
    return () => controller.abort();
  }, [picker, current]);

  const applyFace = (name: string) => {
    const field = composerRef.current;
    const end = field?.selectionStart ?? cursor;
    const replacing = slash && closedSlash !== slashKey;
    const start = replacing && slash ? slash.start : end;
    const replaceEnd = replacing ? end : (field?.selectionEnd ?? end);
    const next = insertFaceToken(text, start, replaceEnd, name);
    setText(next.text);
    setClosedSlash("");
    requestAnimationFrame(() => {
      field?.focus();
      field?.setSelectionRange(next.cursor, next.cursor);
      setCursor(next.cursor);
    });
  };

  const addMention = (qq: string, name: string) => {
    if (mentions.some((item) => item.qq === qq)) return;
    if (mentions.length >= 20) {
      toast({ tone: "warn", title: "一次最多 @ 20 人" });
      return;
    }
    setMentions((items) => [...items, { qq, name }]);
    setPicker(null);
  };

  const startReply = (message: Message) => {
    if (!message.source_id) return;
    const preview = messageText(message.message.filter((segment) => segment.type !== "reply")) || "空消息";
    setReply({ sourceId: message.source_id, name: message.name || message.sender, text: preview.slice(0, 80) });
    composerRef.current?.focus();
  };

  const showQuote = (localId: number) => {
    const node = listRef.current?.querySelector(`[data-message-id="${CSS.escape(String(localId))}"]`);
    if (!(node instanceof HTMLElement)) {
      toast({ tone: "info", title: "这条消息不在当前已加载的记录里" });
      return;
    }
    node.scrollIntoView({ block: "center" });
    setFlashId(localId);
    if (flashTimer.current) window.clearTimeout(flashTimer.current);
    flashTimer.current = window.setTimeout(() => {
      setFlashId((currentId) => (currentId === localId ? null : currentId));
    }, 1600);
  };

  const pickImage = async (file: File | undefined) => {
    if (!file) return;
    const problem = validateImageFile(file);
    if (problem) {
      toast({ tone: "danger", title: "无法添加图片", detail: problem });
      return;
    }
    try {
      setImage(await readImage(file));
    } catch (caught) {
      toast({ tone: "danger", title: "读取图片失败", detail: describeError(caught) });
    }
  };

  const filtered = useMemo(() => {
    const items = (conversations.data?.items ?? []).filter(item => chatKind === "all" || item.kind === chatKind);
    const keyword = query.trim().toLowerCase();
    if (!keyword) return items;
    return items.filter(
      (item: Conversation) => item.name.toLowerCase().includes(keyword) || item.peer.includes(keyword),
    );
  }, [conversations.data, query, chatKind]);

  const searchLayers = useMemo<GlassSearchLayer[]>(() => {
    const kinds = [
      { value: "group", label: "群聊", icon: <Users aria-hidden="true" /> },
      { value: "private", label: "私聊", icon: <MessageCircle aria-hidden="true" /> },
    ] as const;
    return kinds.filter(layer => chatKind === "all" || chatKind === layer.value).map(layer => ({
      ...layer,
      items: (conversations.data?.items ?? []).filter(item => item.kind === layer.value).map(item => ({
        value: item.peer, label: item.name || item.peer, keywords: [item.peer],
      })),
    }));
  }, [conversations.data, chatKind]);

  const grouped = useMemo(() => {
    const rows: { key: string; label: string; items: Message[] }[] = [];
    for (const message of messages) {
      const label = dayLabel(message.time);
      const last = rows[rows.length - 1];
      if (last && last.label === label) last.items.push(message);
      else rows.push({ key: `${label}-${message.id}`, label, items: [message] });
    }
    return rows;
  }, [messages]);

  const draftReady = Boolean(image) || hasDraftContent(buildParts(text, mentions));
  const panelFaces = searchFaces(faceQuery).slice(0, 80);
  const memberKeyword = memberQuery.trim().toLowerCase();
  const knownMembers = memberState && current && memberState.peer === current.peer ? memberState.items : [];
  const visibleMembers = knownMembers.filter(
    (member) => !memberKeyword || member.name.toLowerCase().includes(memberKeyword) || member.user_id.includes(memberKeyword),
  );
  const showEveryone = current?.kind === "group" && (!memberKeyword || "全体成员".includes(memberKeyword));
  const offline = status !== null && status.qq === "offline";
  const unknownStatus = status === null || status.qq === "unknown";
  const accountId = status?.account?.user_id ? String(status.account.user_id) : "";

  return (
    <>
      {offline && (
        <Banner tone="warn" title="QQ 会话未在线">
          现在无法发送消息。登录 QQ 后再试。
        </Banner>
      )}
      {unknownStatus && !offline && (
        <Banner tone="info" title="无法确认 QQ 在线状态">
          仍可尝试发送；若 QQ 未在线，服务会拒绝并提示。
        </Banner>
      )}

      <div className="chat" data-view={view}>
        <SukiSurface as="aside" className="chat-list" aria-label="会话列表">
          <div className="chat-list-head">
            <div className="row-between">
              <h2 ref={listHeading} tabIndex={-1}><SukiCapsule>会话</SukiCapsule></h2>
              <SukiButton
                type="button"
                className="btn btn-ghost btn-icon"
                onClick={conversations.reload}
                aria-label="刷新会话列表"
              >
                <RefreshCw size={15} aria-hidden="true" />
              </SukiButton>
            </div>
            <SukiTabs<"all" | "private" | "group"> aria-label="会话类型" value={chatKind}
              onValueChange={setChatKind} className="suki-chat-tabs" options={[
                { value: "all", label: "全部" }, { value: "group", label: "群聊" }, { value: "private", label: "私聊" },
              ]} />
            {glass ? (
              <div className="suki-search-wrap"
                onPointerDownCapture={event => { event.currentTarget.dataset.searchPointer = ""; }}
                onBlurCapture={event => {
                  if (!event.currentTarget.contains(event.relatedTarget)) delete event.currentTarget.dataset.searchPointer;
                }}>
                <GlassSearch className="suki-chat-search" material="tinted" tempo="quick"
                  optics={{ outlineWidth: 0.7, outlineAlpha: 0.07, rim: 0.42, shadow: 0.65, shadowSoftness: 2.5, shadowOffset: 1 }}
                  label="搜索已加载的会话"
                  placeholder="搜索会话" query={query} onQueryChange={setQuery} layers={searchLayers} limit={12}
                  resultsOnBlur={false} inlineCompletion={false} layerDroplets={false} clearLabel="清空搜索"
                  empty="没有匹配的会话" onAction={(item, layer) => {
                    if (layer.value === "private" || layer.value === "group") {
                      openConversation({ kind: layer.value, peer: item.value, name: item.label });
                    }
                  }} />
              </div>
            ) : (
              <input className="suki-chat-search-native" type="search" value={query} onChange={e => setQuery(e.target.value)}
                placeholder="搜索会话" aria-label="搜索已加载的会话" />
            )}
          </div>
          <div className="chat-list-scroll">
            {conversations.loading && !conversations.data ? (
              <SkeletonRows rows={5} />
            ) : conversations.error ? (
              <ErrorState message={describeError(conversations.error)} onRetry={conversations.reload} />
            ) : filtered.length === 0 ? (
              <EmptyState
                title={query ? "没有匹配的会话" : "还没有会话"}
                description={query ? "换一个关键词试试。" : "收到消息或同步历史后，会话会出现在这里。"}
              />
            ) : (
              filtered.map((item) => (
                <button
                  key={`${item.kind}:${item.peer}`}
                  type="button"
                  className="list-row"
                  aria-current={current?.kind === item.kind && current.peer === item.peer}
                  ref={current?.kind === item.kind && current.peer === item.peer ? selectedRow : undefined}
                  onClick={() =>
                    openConversation({ kind: item.kind, peer: item.peer, name: item.name || item.peer })
                  }
                >
                  <Avatar
                    kind={item.kind === "group" ? "group" : "user"}
                    id={item.peer}
                    label={item.name || item.peer}
                  />
                  <span className="list-row-main">
                    <span className="chat-conversation-line">
                      <span className="list-row-title">{item.name || item.peer}</span>
                      <span className="list-row-meta">{formatTimeOfDay(item.time)}</span>
                    </span>
                    <span className="list-row-sub">
                      {item.direction === "out" ? "我：" : ""}
                      {messageText(item.message) || "[空消息]"}
                    </span>
                  </span>
                </button>
              ))
            )}
          </div>
        </SukiSurface>

        <section className="chat-stream" aria-label="消息">
          {current ? (
            <>
              <header className="chat-head">
                <SukiButton
                  type="button"
                  className="btn btn-ghost btn-icon chat-back"
                  onClick={() => setView("list")}
                  aria-label="返回会话列表"
                >
                  <ArrowLeft size={18} aria-hidden="true" />
                </SukiButton>
                <Avatar kind={current.kind === "group" ? "group" : "user"} id={current.peer} label={current.name} />
                <div className="chat-head-text">
                  <strong ref={chatHeading} tabIndex={-1}>{current.name || current.peer}</strong>
                  <span>
                    {current.kind === "group" ? "群聊" : "私聊"} · {current.peer}
                  </span>
                </div>
                {glass ? (
                  <GlassButtonGroup className="suki-chat-actions" size={compact ? "lg" : "md"} aria-label="当前会话操作">
                    <GlassButtonGroupItem aria-label="同步近期消息" title="同步近期消息" disabled={syncing} onClick={() => void syncHistory()}>
                      <RefreshCw aria-hidden="true" />
                    </GlassButtonGroupItem>
                    <GlassButtonGroupItem aria-label="会话信息" title="会话信息" aria-expanded={infoOpen} aria-controls="chat-side-panel"
                      onClick={() => setInfoOpen(open => !open)}>
                      <Info aria-hidden="true" />
                    </GlassButtonGroupItem>
                  </GlassButtonGroup>
                ) : (
                  <div className="suki-chat-actions chat-actions-native" role="group" aria-label="当前会话操作">
                    <button type="button" disabled={syncing} onClick={() => void syncHistory()}
                      aria-label="同步近期消息" title="同步近期消息">
                      {syncing ? <span className="spinner" aria-hidden="true" /> : <RefreshCw size={16} aria-hidden="true" />}
                    </button>
                    <button type="button" onClick={() => setInfoOpen(open => !open)}
                      aria-label="会话信息" title="会话信息" aria-expanded={infoOpen} aria-controls="chat-side-panel">
                      <Info size={16} aria-hidden="true" />
                    </button>
                  </div>
                )}
              </header>

              <div className="chat-stage">
              <div
                className="chat-messages" data-glass-skip=""
                ref={listRef}
                onScroll={(event) => {
                  const element = event.currentTarget;
                  stickToBottom.current = element.scrollHeight - element.scrollTop - element.clientHeight < 96;
                }}
              >
                {hasMoreOlder && (
                  <SukiButton
                    type="button"
                    className="btn btn-secondary btn-sm"
                    style={{ alignSelf: "center" }}
                    onClick={() => void loadOlder()}
                    disabled={loadingOlder}
                  >
                    {loadingOlder ? "加载中…" : "加载更早的消息"}
                  </SukiButton>
                )}

                {pageLoading && !activePage && messages.length === 0 ? (
                  <SkeletonRows rows={4} height="3rem" />
                ) : activeError && messages.length === 0 ? (
                  <ErrorState message={describeError(activeError)} onRetry={reloadPage} />
                ) : grouped.length === 0 && visiblePending.length === 0 ? (
                  <EmptyState
                    title="还没有保存的消息"
                    description="这个会话在本地没有记录。可以同步近期历史，或等待新消息。"
                  />
                ) : (
                  grouped.map((group) => (
                    <div className="stack" key={group.key}>
                      <span className="chat-day">{group.label}</span>
                      {group.items.map((message) => (
                        <article
                          className={
                            message.direction === "out"
                              ? flashId === message.id
                                ? "msg msg-out is-flash"
                                : "msg msg-out"
                              : flashId === message.id
                                ? "msg is-flash"
                                : "msg"
                          }
                          data-message-id={message.id}
                          key={message.id}
                        >
                          <Avatar
                            kind="user"
                            id={message.direction === "out" ? accountId : message.sender || current.peer}
                            label={message.name || message.sender}
                            size="sm"
                          />
                          <div className="msg-body">
                            <span className="msg-meta">
                              {message.name || message.sender} · {formatTimeOfDay(message.time)}
                              {message.direction === "out" && message.delivery === "sent" && (
                                <span className="msg-state" data-state="sent">
                                  已发送
                                </span>
                              )}
                              {message.source_id && (
                                <SukiButton type="button" className="btn-link btn-sm" onClick={() => startReply(message)}>
                                  回复
                                </SukiButton>
                              )}
                            </span>
                            <MessageBody
                              segments={Array.isArray(message.message) ? message.message : []}
                              messageId={message.id}
                              onQuote={showQuote}
                            />
                          </div>
                        </article>
                      ))}
                    </div>
                  ))
                )}

                {visiblePending.map((item) => (
                  <article className="msg msg-out" key={item.id}>
                    <Avatar kind="user" id={accountId} label="我" size="sm" />
                    <div className="msg-body">
                      <span className="msg-meta">
                        我 · 刚刚
                        <span className="msg-state" data-state={item.state}>
                          {item.state === "sending"
                            ? "发送中…"
                            : item.state === "failed"
                              ? "发送失败"
                              : "结果未知，可能已送达"}
                        </span>
                      </span>
                      <MessageBody segments={pendingSegments(item.parts, item.reply)} localImage={item.image?.preview} />
                      {item.state !== "sending" && (
                        <div className="inline-actions">
                          <span className="faint">{item.error}</span>
                          <SukiButton
                            type="button"
                            className="btn btn-link"
                            onClick={() =>
                              void send(item.target, { parts: item.parts, reply: item.reply, image: item.image }, item.id)
                            }
                          >
                            {item.state === "failed" ? "重试" : "再次发送（可能重复）"}
                          </SukiButton>
                          <SukiButton
                            type="button"
                            className="btn btn-link"
                            onClick={() => setPendingSends((items) => items.filter((entry) => entry.id !== item.id))}
                          >
                            移除
                          </SukiButton>
                        </div>
                      )}
                    </div>
                  </article>
                ))}
              </div>

              <form
                className="chat-composer"
                onSubmit={(event) => {
                  event.preventDefault();
                  submit();
                }}
              >
                {(reply || mentions.length > 0 || image) && (
                  <div className="composer-chips">
                    {reply && (
                      <span className="composer-chip">
                        <span className="truncate">回复 {reply.name}：{reply.text}</span>
                        <SukiButton type="button" className="btn btn-ghost btn-icon" onClick={() => setReply(null)} aria-label="取消回复">
                          <X size={14} aria-hidden="true" />
                        </SukiButton>
                      </span>
                    )}
                    {mentions.map((mention) => (
                      <span className="composer-chip" key={mention.qq}>
                        <span className="truncate">{atLabel(mention.qq, mention.name)}</span>
                        <SukiButton
                          type="button"
                          className="btn btn-ghost btn-icon"
                          onClick={() => setMentions((items) => items.filter((item) => item.qq !== mention.qq))}
                          aria-label={`移除${atLabel(mention.qq, mention.name)}`}
                        >
                          <X size={14} aria-hidden="true" />
                        </SukiButton>
                      </span>
                    ))}
                    {image && (
                      <span className="chat-attachment">
                        <img src={image.preview} alt="待发送图片预览" />
                        <span className="truncate">{image.name}</span>
                        <SukiButton type="button" className="btn btn-ghost btn-icon" onClick={() => setImage(null)} aria-label="移除图片">
                          <X size={14} aria-hidden="true" />
                        </SukiButton>
                      </span>
                    )}
                  </div>
                )}
                {picker === "face" && (
                  <div className="picker-panel" id="face-picker">
                    <SukiInput
                      type="search"
                      value={faceQuery}
                      onChange={(event) => setFaceQuery(event.target.value)}
                      onKeyDown={(event) => {
                        if (event.key === "Enter") event.preventDefault();
                      }}
                      placeholder="搜索表情"
                      aria-label="搜索表情"
                    />
                    {panelFaces.length === 0 ? (
                      <span className="faint">没有这个表情</span>
                    ) : (
                      <div className="face-grid">
                        {panelFaces.map((face) => (
                          <button
                            type="button"
                            className="face-option"
                            key={face.id}
                            aria-label={face.name}
                            onClick={() => applyFace(face.name)}
                          >
                            {face.mark && <span className="face-mark" aria-hidden="true">{face.mark}</span>}
                            <span>{face.name}</span>
                          </button>
                        ))}
                      </div>
                    )}
                  </div>
                )}
                {picker === "at" && current.kind === "group" && (
                  <div className="picker-panel" id="mention-picker">
                    <SukiInput
                      type="search"
                      value={memberQuery}
                      onChange={(event) => setMemberQuery(event.target.value)}
                      onKeyDown={(event) => {
                        if (event.key === "Enter") event.preventDefault();
                      }}
                      placeholder="搜索成员"
                      aria-label="搜索成员"
                    />
                    <div className="mention-scroll">
                      {showEveryone && (
                        <button type="button" className="mention-option" onClick={() => addMention("all", "全体成员")}>
                          @全体成员
                        </button>
                      )}
                      {memberState?.loading && memberState.peer === current.peer && <span className="faint">正在加载成员</span>}
                      {memberState?.error && memberState.peer === current.peer && <span className="faint">{memberState.error}</span>}
                      {visibleMembers.map((member) => (
                        <button
                          type="button"
                          className="mention-option"
                          key={member.user_id}
                          onClick={() => addMention(member.user_id, member.name)}
                        >
                          <span>{atLabel(member.user_id, member.name)}</span>
                          <span className="faint">{member.user_id}</span>
                        </button>
                      ))}
                      {!memberState?.loading && visibleMembers.length === 0 && !showEveryone && (
                        <span className="faint">没有匹配的成员</span>
                      )}
                    </div>
                  </div>
                )}
                {suggestions.length > 0 && (
                  <div className="slash-suggest" id="slash-suggest" role="listbox" aria-label="表情候选">
                    {suggestions.map((face, index) => (
                      <button
                        type="button"
                        role="option"
                        aria-selected={index === activeSuggestion}
                        className={index === activeSuggestion ? "mention-option is-active" : "mention-option"}
                        key={face.id}
                        onMouseDown={(event) => event.preventDefault()}
                        onClick={() => applyFace(face.name)}
                      >
                        {face.mark && <span aria-hidden="true">{face.mark}</span>}
                        <span>/{face.name}</span>
                      </button>
                    ))}
                  </div>
                )}
                <label className="sr-only" htmlFor="composer">
                  消息内容
                </label>
                <SukiTextarea
                  id="composer"
                  ref={composerRef}
                  value={text}
                  maxLength={4000}
                  rows={2}
                  placeholder={offline ? "QQ 未在线，暂时无法发送" : "输入消息，/ 后接表情名，Ctrl + Enter 发送"}
                  aria-expanded={suggestions.length > 0}
                  aria-controls={suggestions.length > 0 ? "slash-suggest" : undefined}
                  onChange={(event) => {
                    setText(event.target.value);
                    setCursor(event.target.selectionStart);
                  }}
                  onSelect={(event) => setCursor(event.currentTarget.selectionStart)}
                  onKeyDown={(event) => {
                    if (suggestions.length > 0 && slash) {
                      if (event.key === "ArrowDown" || event.key === "ArrowUp") {
                        event.preventDefault();
                        setSuggestionIndex((index) => {
                          const next = event.key === "ArrowDown" ? index + 1 : index - 1;
                          return (next + suggestions.length) % suggestions.length;
                        });
                        return;
                      }
                      if (event.key === "Escape") {
                        event.preventDefault();
                        setClosedSlash(slashKey);
                        return;
                      }
                      if ((event.key === "Enter" && !event.ctrlKey && !event.metaKey) || event.key === "Tab") {
                        event.preventDefault();
                        const face = suggestions[activeSuggestion];
                        if (face) applyFace(face.name);
                        return;
                      }
                    }
                    if (event.key === "Enter" && (event.ctrlKey || event.metaKey)) {
                      event.preventDefault();
                      submit();
                    }
                  }}
                />
                <div className="chat-composer-bar">
                  <div className="chat-composer-tools">
                    <SukiFileButton className="btn btn-secondary btn-sm">
                      <ImagePlus size={14} aria-hidden="true" />
                      添加图片
                      <input
                        className="sr-only"
                        type="file"
                        accept="image/png,image/jpeg,image/gif,image/webp"
                        onChange={(event) => {
                          const file = event.target.files?.[0];
                          event.target.value = "";
                          void pickImage(file);
                        }}
                      />
                    </SukiFileButton>
                    <SukiButton
                      type="button"
                      className={picker === "face" ? "btn btn-secondary btn-sm is-active" : "btn btn-secondary btn-sm"}
                      aria-expanded={picker === "face"}
                      aria-controls="face-picker"
                      onClick={() => setPicker((value) => (value === "face" ? null : "face"))}
                    >
                      <Sticker size={14} aria-hidden="true" />
                      表情
                    </SukiButton>
                    {current.kind === "group" && (
                      <SukiButton
                        type="button"
                        className={picker === "at" ? "btn btn-secondary btn-sm is-active" : "btn btn-secondary btn-sm"}
                        aria-expanded={picker === "at"}
                        aria-controls="mention-picker"
                        onClick={() => setPicker((value) => (value === "at" ? null : "at"))}
                      >
                        <AtSign size={14} aria-hidden="true" />
                        @
                      </SukiButton>
                    )}
                  </div>
                  <div className="inline-actions">
                    <span className="faint">
                      {text.length}/4000 · 单张图片不超过 {Math.round(MAX_IMAGE_BYTES / 1024 / 1024)} MB
                    </span>
                    <SukiButton type="submit" className="btn btn-primary" disabled={offline || !draftReady}>
                      <Send size={14} aria-hidden="true" />
                      发送
                    </SukiButton>
                  </div>
                </div>
              </form>
              <aside
                id="chat-side-panel"
                className={infoOpen ? "chat-side is-open" : "chat-side"}
                aria-label="会话信息"
              >
                <div>
                  <h3><SukiCapsule>会话信息</SukiCapsule></h3>
                  <dl className="kv-list">
                    <div className="kv">
                      <dt>类型</dt>
                      <dd>{current.kind === "group" ? "群聊" : "私聊"}</dd>
                    </div>
                    <div className="kv">
                      <dt>号码</dt>
                      <dd>{current.peer}</dd>
                    </div>
                    <div className="kv">
                      <dt>名称</dt>
                      <dd>{current.name || "未获取"}</dd>
                    </div>
                    <div className="kv">
                      <dt>已加载</dt>
                      <dd>{messages.length} 条</dd>
                    </div>
                  </dl>
                </div>
                <div>
                  <h3><SukiCapsule>数据范围</SukiCapsule></h3>
                  <p className="chat-side-note">
                    消息来自本服务收到的在线事件和手动同步的历史。断线期间的消息不会自动补齐，页面不会伪造连续的历史记录。
                  </p>
                </div>
                <div>
                  <h3><SukiCapsule>历史限制</SukiCapsule></h3>
                  <p className="chat-side-note">
                    好友历史按当前时间获取，群历史按序号范围读取，范围由 QQNT 接口决定；不能保证完整，也不能保证双向分页。
                  </p>
                </div>
                <div className="stack">
                  <SukiButton
                    type="button"
                    className="btn btn-secondary btn-sm"
                    onClick={() => void syncHistory()}
                    disabled={syncing}
                  >
                    同步近期消息
                  </SukiButton>
                  <SukiButton
                    type="button"
                    className="btn btn-secondary btn-sm"
                    onClick={reloadPage}
                    disabled={pageLoading}
                  >
                    <RefreshCw size={14} aria-hidden="true" />
                    刷新当前会话
                  </SukiButton>
                </div>
                <div className="inline-actions">
                  <Tag>{current.kind === "group" ? "群聊" : "私聊"}</Tag>
                  {status?.event_stream === false && <Tag>事件流未连接</Tag>}
                </div>
              </aside>
              </div>
            </>
          ) : (
            <EmptyState title="选择一个会话" description="从左侧选择好友或群聊，查看消息并回复。" />
          )}
        </section>
      </div>
    </>
  );
}
