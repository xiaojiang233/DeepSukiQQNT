import { useCallback, useEffect, useMemo, useState } from "react";
import { ArrowLeft, Plus, RefreshCw, Save, ShieldAlert, Trash2 } from "lucide-react";
import { api } from "../api/endpoints";
import { ApiError, describeError } from "../api/client";
import type { Endpoint, EndpointConfig, EndpointType } from "../api/types";
import { ConfirmDialog } from "../components/Modal";
import { SecretField } from "../components/SecretField";
import { EmptyState, ErrorState, SkeletonRows } from "../components/States";
import { Banner, Panel, Tag } from "../components/Ui";
import { useToast } from "../components/Toast";
import { useResource } from "../hooks/useResource";
import {
  ENDPOINT_TYPES,
  MAX_ENDPOINTS,
  MAX_INTERVAL_MS,
  defaultPort,
  describeChanges,
  endpointTarget,
  isReverse,
  normalizeConfig,
  parseBoundedInt,
  supportsHeartbeat,
  supportsReconnect,
  supportsWebhookSecret,
  typeLabel,
  urlSchemeHint,
  usesListener,
  validateEndpoints,
} from "../utils/endpoints";

type View = "list" | "editor";

const isConflict = (error: unknown) =>
  error instanceof ApiError && error.status === 400 && /revision/i.test(error.message);

export function NetworkPage() {
  const toast = useToast();
  const config = useResource((signal) => api.managementConfig(signal), []);
  const [draft, setDraft] = useState<EndpointConfig | null>(null);
  const [selected, setSelected] = useState(0);
  const [view, setView] = useState<View>("list");
  const [problems, setProblems] = useState<string[]>([]);
  const [validated, setValidated] = useState(false);
  const [busy, setBusy] = useState(false);
  const [conflict, setConflict] = useState(false);
  const [saved, setSaved] = useState(false);
  const [confirmSave, setConfirmSave] = useState(false);
  const [removeIndex, setRemoveIndex] = useState<number | null>(null);
  const [discardOpen, setDiscardOpen] = useState(false);

  useEffect(() => {
    if (!config.data) return;
    setDraft(structuredClone(config.data));
    setSelected(0);
    setProblems([]);
    setValidated(false);
    setConflict(false);
  }, [config.data]);

  const dirty = useMemo(() => {
    if (!draft || !config.data) return false;
    return JSON.stringify(normalizeConfig(draft)) !== JSON.stringify(normalizeConfig(config.data));
  }, [draft, config.data]);

  const endpoint = draft?.endpoints[selected] ?? null;

  const update = useCallback(
    (patch: Partial<Endpoint>) => {
      setDraft((current) => {
        if (!current) return current;
        const endpoints = current.endpoints.map((item, index) =>
          index === selected ? { ...item, ...patch } : item,
        );
        return { ...current, endpoints };
      });
      setValidated(false);
      setSaved(false);
    },
    [selected],
  );

  const changeType = useCallback(
    (type: EndpointType) => {
      setDraft((current) => {
        if (!current) return current;
        const endpoints = current.endpoints.map((item, index) => {
          if (index !== selected) return item;
          const next: Endpoint = { ...item, type };
          if (isReverse(type)) {
            delete next.host;
            delete next.port;
            if (!next.url) next.url = "";
          } else {
            delete next.url;
            next.host = next.host || "127.0.0.1";
            next.port = next.port ?? defaultPort(type);
          }
          if (!supportsReconnect(type)) delete next.reconnect_ms;
          if (!supportsWebhookSecret(type)) delete next.webhook_secret;
          return next;
        });
        return { ...current, endpoints };
      });
      setValidated(false);
      setSaved(false);
    },
    [selected],
  );

  const addEndpoint = () => {
    setDraft((current) => {
      if (!current) return current;
      const used = new Set(current.endpoints.map((item) => item.name));
      let index = current.endpoints.length + 1;
      while (used.has(`endpoint-${index}`)) index += 1;
      const next: Endpoint = {
        name: `endpoint-${index}`,
        type: "http",
        enabled: true,
        host: "127.0.0.1",
        port: 5700,
      };
      return { ...current, endpoints: [...current.endpoints, next] };
    });
    setSelected(draft ? draft.endpoints.length : 0);
    setView("editor");
    setValidated(false);
    setSaved(false);
  };

  const removeEndpoint = (index: number) => {
    setDraft((current) => {
      if (!current) return current;
      const endpoints = current.endpoints.filter((_, position) => position !== index);
      return { ...current, endpoints };
    });
    setSelected((current) => Math.max(0, Math.min(current, (draft?.endpoints.length ?? 1) - 2)));
    setRemoveIndex(null);
    setValidated(false);
    setSaved(false);
  };

  const runValidation = useCallback(async (): Promise<EndpointConfig | null> => {
    if (!draft) return null;
    const local = validateEndpoints(draft.endpoints);
    if (local.length > 0) {
      setProblems(local);
      setValidated(false);
      return null;
    }
    setProblems([]);
    const payload = normalizeConfig(draft);
    try {
      await api.managementValidate(payload);
      setValidated(true);
      return payload;
    } catch (caught) {
      setValidated(false);
      if (isConflict(caught)) setConflict(true);
      setProblems([describeError(caught)]);
      return null;
    }
  }, [draft]);

  const validateOnly = async () => {
    setBusy(true);
    try {
      const payload = await runValidation();
      if (payload) toast({ tone: "ok", title: "校验通过", detail: "保存后需要重启 QQNT 才会生效。" });
    } finally {
      setBusy(false);
    }
  };

  const requestSave = async () => {
    setBusy(true);
    try {
      const payload = await runValidation();
      if (payload) setConfirmSave(true);
    } finally {
      setBusy(false);
    }
  };

  const confirmAndSave = async () => {
    if (!draft) return;
    setBusy(true);
    try {
      const payload = normalizeConfig(draft);
      const updated = await api.managementSave(payload);
      setConfirmSave(false);
      setDraft(structuredClone(updated));
      config.reload();
      setValidated(false);
      setProblems([]);
      setConflict(false);
      setSaved(true);
      toast({ tone: "ok", title: "配置已保存", detail: "重启 QQNT 后生效。" });
    } catch (caught) {
      setConfirmSave(false);
      if (isConflict(caught)) setConflict(true);
      setProblems([describeError(caught)]);
      toast({ tone: "danger", title: "配置未保存", detail: describeError(caught) });
    } finally {
      setBusy(false);
    }
  };

  const reload = () => {
    setDiscardOpen(false);
    config.reload();
  };

  const changes = useMemo(() => {
    if (!draft || !config.data) return [];
    return describeChanges(normalizeConfig(config.data), normalizeConfig(draft));
  }, [draft, config.data]);

  if (config.loading && !config.data && !draft) {
    return (
      <Panel title="OneBot 端点" description="正在读取受保护的配置视图">
        <SkeletonRows rows={5} />
      </Panel>
    );
  }

  if (config.error && !draft) {
    return (
      <>
        <Banner tone="warn" title="无法读取 QQNT 配置">
          {describeError(config.error)}。需要为 WebUI 配置 QQNT 管理地址与独立管理令牌（DEEPSUKI_QQNT_MANAGEMENT_URL 与
          DEEPSUKI_QQNT_MANAGEMENT_TOKEN）后，才能在这里读取和编辑端点。
        </Banner>
        <Panel title="OneBot 端点">
          <ErrorState message={describeError(config.error)} onRetry={config.reload} retryLabel="重新读取" />
        </Panel>
      </>
    );
  }

  if (!draft) {
    return (
      <Panel title="OneBot 端点">
        <EmptyState title="没有可显示的配置" description="QQNT 管理接口没有返回端点配置。" />
      </Panel>
    );
  }

  return (
    <>
      <Banner tone="info" title="配置来源与覆盖">
        这里编辑的是 QQNT 配置文件中的 OneBot 端点。保存后需要重启 QQNT，设备标识和未修改的令牌会保留；端点类启动参数
        （<code className="code-chip">--host</code>、<code className="code-chip">--http-port</code> 等）不能与含 onebot 段的配置文件同时使用。
      </Banner>

      {saved && (
        <Banner tone="warn" title="已保存，等待重启">
          配置已写入文件，当前运行的 QQNT 仍在使用旧配置。重启 QQNT 后生效。
        </Banner>
      )}

      {conflict && (
        <Banner
          tone="danger"
          title="配置文件已被其他操作修改"
          action={
            <button type="button" className="btn btn-secondary btn-sm" onClick={reload}>
              重新加载
            </button>
          }
        >
          当前版本号已失效，保存被拒绝。重新加载后再修改，避免覆盖别人的改动。
        </Banner>
      )}

      {problems.length > 0 && (
        <Banner tone="danger" title="校验未通过">
          <ul>
            {problems.map((item) => (
              <li key={item}>{item}</li>
            ))}
          </ul>
        </Banner>
      )}

      {validated && problems.length === 0 && (
        <Banner tone="ok" title="服务端校验通过">
          尚未保存。确认变更后点击“保存配置”。
        </Banner>
      )}

      <div className="network-layout" data-view={view}>
        <section className="panel network-list">
          <div className="panel-head">
            <div>
              <h2>端点列表</h2>
              <p>
                {draft.endpoints.length} / {MAX_ENDPOINTS} 个
              </p>
            </div>
            <button
              type="button"
              className="btn btn-secondary btn-sm"
              onClick={addEndpoint}
              disabled={draft.endpoints.length >= MAX_ENDPOINTS}
            >
              <Plus size={14} aria-hidden="true" />
              添加
            </button>
          </div>
          <div className="panel-body tight">
            {draft.endpoints.length === 0 ? (
              <EmptyState
                title="没有端点"
                description="没有端点时 QQNT 不会监听任何 OneBot 端口。添加一个端点后保存。"
              />
            ) : (
              <div className="endpoint-list">
                {draft.endpoints.map((item, index) => (
                  <button
                    key={`${item.name}-${index}`}
                    type="button"
                    className="endpoint-item"
                    aria-current={index === selected}
                    onClick={() => {
                      setSelected(index);
                      setView("editor");
                    }}
                  >
                    <span className="endpoint-item-main">
                      <span className="endpoint-item-name">
                        {item.name || "未命名"}
                        {item.enabled === false && <Tag>已停用</Tag>}
                      </span>
                      <span className="endpoint-item-target">
                        {typeLabel(item.type)} · {endpointTarget(item)}
                      </span>
                    </span>
                    {item.access_token_set && <Tag>令牌</Tag>}
                  </button>
                ))}
              </div>
            )}
          </div>
        </section>

        <section className="panel network-editor">
          <div className="panel-head">
            <div>
              <h2>{endpoint ? endpoint.name || "未命名端点" : "端点详情"}</h2>
              <p>{endpoint ? `${typeLabel(endpoint.type)} · ${endpointTarget(endpoint)}` : "选择左侧端点进行编辑"}</p>
            </div>
            <div className="inline-actions">
              <button type="button" className="btn btn-ghost btn-sm only-mobile" onClick={() => setView("list")}>
                <ArrowLeft size={14} aria-hidden="true" />
                返回列表
              </button>
              {endpoint && (
                <button type="button" className="btn btn-danger btn-sm" onClick={() => setRemoveIndex(selected)}>
                  <Trash2 size={14} aria-hidden="true" />
                  移除
                </button>
              )}
            </div>
          </div>

          <div className="panel-body">
            {!endpoint ? (
              <EmptyState title="未选择端点" description="从列表中选择一个端点，或添加新的端点。" />
            ) : (
              <div className="stack">
                <section className="editor-section">
                  <h3 className="editor-section-title">基本信息</h3>
                  <div className="form-grid">
                    <label className="field">
                      <span className="field-label">名称</span>
                      <input
                        value={endpoint.name}
                        onChange={(event) => update({ name: event.target.value })}
                        placeholder="例如 api"
                      />
                      <span className="field-hint">不能为空，同一配置内不能重复。</span>
                    </label>
                    <label className="field">
                      <span className="field-label">类型</span>
                      <select value={endpoint.type} onChange={(event) => changeType(event.target.value as EndpointType)}>
                        {ENDPOINT_TYPES.map((item) => (
                          <option key={item.value} value={item.value}>
                            {item.label}
                          </option>
                        ))}
                      </select>
                      <span className="field-hint">
                        {ENDPOINT_TYPES.find((item) => item.value === endpoint.type)?.summary}
                      </span>
                    </label>
                    <label className="check span-2">
                      <input
                        type="checkbox"
                        checked={endpoint.enabled !== false}
                        onChange={(event) => update({ enabled: event.target.checked })}
                      />
                      <span>
                        启用端点
                        <span className="field-hint">停用后整个端点被跳过，不参与校验，也不会监听或连接。</span>
                      </span>
                    </label>
                  </div>
                </section>

                <section className="editor-section">
                  <h3 className="editor-section-title">连接</h3>
                  {usesListener(endpoint.type) ? (
                    <div className="form-grid">
                      <label className="field">
                        <span className="field-label">监听地址</span>
                        <input
                          value={endpoint.host ?? ""}
                          placeholder="127.0.0.1"
                          onChange={(event) => update({ host: event.target.value })}
                        />
                        <span className="field-hint">必须是数字 IP；非回环地址必须设置访问令牌。</span>
                      </label>
                      <label className="field">
                        <span className="field-label">端口</span>
                        <input
                          type="number"
                          min={1}
                          max={65535}
                          value={endpoint.port ?? ""}
                          onChange={(event) => {
                            const port = parseBoundedInt(event.target.value, 65535);
                            update({ port: port === undefined ? undefined : port });
                          }}
                        />
                        <span className="field-hint">1 到 65535，默认 {defaultPort(endpoint.type)}。</span>
                      </label>
                    </div>
                  ) : (
                    <label className="field">
                      <span className="field-label">目标地址</span>
                      <input
                        value={endpoint.url ?? ""}
                        placeholder={endpoint.type === "reverse_ws" ? "ws://127.0.0.1:8082/ws" : "http://127.0.0.1:8082/event"}
                        onChange={(event) => update({ url: event.target.value })}
                      />
                      <span className="field-hint">
                        需要 {urlSchemeHint(endpoint.type)}，不能包含空格或换行。
                        {endpoint.url_secret_hidden && " 原地址中的查询参数已隐藏；不修改地址时会保留原值。"}
                      </span>
                    </label>
                  )}
                </section>

                <section className="editor-section">
                  <h3 className="editor-section-title">事件与心跳</h3>
                  {endpoint.type === "http" && (
                    <p className="editor-section-note">
                      HTTP 端点没有事件通道，消息格式与心跳对它没有可见效果。
                    </p>
                  )}
                  <div className="form-grid">
                    <label className="field">
                      <span className="field-label">消息格式</span>
                      <select
                        value={endpoint.post_format ?? "array"}
                        onChange={(event) => update({ post_format: event.target.value })}
                      >
                        <option value="array">数组 array</option>
                        <option value="cq">CQ 字符串</option>
                        {endpoint.post_format === "string" && <option value="string">CQ 字符串（string）</option>}
                      </select>
                      <span className="field-hint">只影响这个端点上报的事件。</span>
                    </label>
                    <label className="check">
                      <input
                        type="checkbox"
                        checked={endpoint.report_self_message === true}
                        onChange={(event) => update({ report_self_message: event.target.checked })}
                      />
                      <span>
                        上报自己发出的消息
                        <span className="field-hint">默认不上报。</span>
                      </span>
                    </label>
                    {supportsHeartbeat(endpoint.type) && (
                      <>
                        <label className="check">
                          <input
                            type="checkbox"
                            checked={endpoint.enable_heartbeats !== false}
                            onChange={(event) => update({ enable_heartbeats: event.target.checked })}
                          />
                          <span>发送心跳</span>
                        </label>
                        <label className="field">
                          <span className="field-label">心跳间隔（毫秒）</span>
                          <input
                            type="number"
                            min={0}
                            max={MAX_INTERVAL_MS}
                            value={endpoint.heartbeat_ms ?? 30000}
                            onChange={(event) => {
                              const value = parseBoundedInt(event.target.value, MAX_INTERVAL_MS);
                              if (value !== undefined) update({ heartbeat_ms: value });
                            }}
                          />
                          <span className="field-hint">0 到 {MAX_INTERVAL_MS}，0 表示不发心跳。</span>
                        </label>
                      </>
                    )}
                    {supportsReconnect(endpoint.type) && (
                      <label className="field">
                        <span className="field-label">断线重连等待（毫秒）</span>
                        <input
                          type="number"
                          min={0}
                          max={MAX_INTERVAL_MS}
                          value={endpoint.reconnect_ms ?? 5000}
                          onChange={(event) => {
                            const value = parseBoundedInt(event.target.value, MAX_INTERVAL_MS);
                            if (value !== undefined) update({ reconnect_ms: value });
                          }}
                        />
                        <span className="field-hint">实际等待不会低于 200 毫秒。</span>
                      </label>
                    )}
                  </div>
                </section>

                <section className="editor-section">
                  <h3 className="editor-section-title">凭据</h3>
                  <SecretField
                    label="访问令牌"
                    isSet={endpoint.access_token_set === true}
                    value={endpoint.access_token}
                    onChange={(next) => update({ access_token: next })}
                    hint="留空表示不鉴权；非回环监听地址必须设置。原有值不会回显。"
                  />
                  {supportsWebhookSecret(endpoint.type) && (
                    <SecretField
                      label="Webhook 签名密钥"
                      isSet={endpoint.webhook_secret_set === true}
                      value={endpoint.webhook_secret}
                      onChange={(next) => update({ webhook_secret: next })}
                      hint="用于给反向 HTTP 推送的请求签名；留空表示不签名。"
                    />
                  )}
                </section>
              </div>
            )}
          </div>
        </section>
      </div>

      <div className="panel">
        <div className="panel-foot">
          <span className="muted" style={{ marginRight: "auto" }}>
            {dirty ? "有未保存的修改" : "没有未保存的修改"}
          </span>
          <button type="button" className="btn btn-secondary" onClick={() => (dirty ? setDiscardOpen(true) : reload())}>
            <RefreshCw size={14} aria-hidden="true" />
            重新加载
          </button>
          <button type="button" className="btn btn-secondary" onClick={() => void validateOnly()} disabled={busy}>
            校验
          </button>
          <button type="button" className="btn btn-primary" onClick={() => void requestSave()} disabled={busy || !dirty}>
            {busy && <span className="spinner" aria-hidden="true" />}
            <Save size={14} aria-hidden="true" />
            保存配置
          </button>
        </div>
      </div>

      <ConfirmDialog
        open={confirmSave}
        title="确认保存端点配置"
        description="保存后需要重启 QQNT 才会生效。未修改的令牌与设备标识会保留。"
        confirmLabel="保存并等待重启"
        busy={busy}
        onConfirm={() => void confirmAndSave()}
        onClose={() => setConfirmSave(false)}
      >
        <div className="change-summary">
          <strong>将要写入的变更</strong>
          {changes.length === 0 ? (
            <span className="muted">没有检测到字段变化。</span>
          ) : (
            <ul>
              {changes.map((item) => (
                <li key={item}>{item}</li>
              ))}
            </ul>
          )}
        </div>
        <p className="field-hint">
          <ShieldAlert size={14} aria-hidden="true" style={{ verticalAlign: "-0.15em" }} /> 非回环监听端点必须设置访问令牌；
          令牌留空表示任何人都能调用接口。
        </p>
      </ConfirmDialog>

      <ConfirmDialog
        open={removeIndex !== null}
        title="移除端点"
        description={removeIndex !== null ? `将从配置中移除「${draft.endpoints[removeIndex]?.name || "未命名"}」。` : undefined}
        confirmLabel="移除"
        tone="danger"
        onConfirm={() => removeIndex !== null && removeEndpoint(removeIndex)}
        onClose={() => setRemoveIndex(null)}
      />

      <ConfirmDialog
        open={discardOpen}
        title="放弃未保存的修改"
        description="重新加载会丢弃当前编辑的内容，并使用 QQNT 配置文件中的最新值。"
        confirmLabel="放弃并重新加载"
        tone="danger"
        onConfirm={reload}
        onClose={() => setDiscardOpen(false)}
      />
    </>
  );
}
