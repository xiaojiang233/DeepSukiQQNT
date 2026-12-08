import { SukiInput } from "../components/SukiControls";
import { SukiButton } from "../components/SukiGlass";
import { useEffect, useMemo, useState } from "react";
import { Download, ExternalLink, KeyRound, RefreshCw, Save } from "lucide-react";
import { api } from "../api/endpoints";
import { ApiError, describeError } from "../api/client";
import type { QsignSettings } from "../api/types";
import { EmptyState, ErrorState, SkeletonRows } from "../components/States";
import { Banner, Panel, Pill, Tag, type Tone } from "../components/Ui";
import { ConfirmDialog } from "../components/Modal";
import { useToast } from "../components/Toast";
import { useResource } from "../hooks/useResource";
import { useVisibleInterval } from "../hooks/useVisibleInterval";
import { useStatus } from "../app/StatusContext";
import { QSignConnection } from "../components/QSignConnection";
import { formatBytes } from "../utils/format";
import { parseBoundedInt } from "../utils/endpoints";

const POLL_MS = 15_000;

export function QSignPage() {
  const { status, reload: reloadStatus } = useStatus();
  const toast = useToast();
  const config = useResource((signal) => api.qsignConfig(signal), []);
  const health = useResource((signal) => api.qsignStatus(signal), []);
  const capabilities = useResource((signal) => api.qsignCapabilities(signal), []);
  const installation = useResource((signal) => api.qsignInstall(signal), []);
  const [installBusy, setInstallBusy] = useState(false);
  const installActive = installation.data != null && ["downloading", "installing", "starting"].includes(installation.data.state);
  useVisibleInterval(installation.reload, installActive ? 2000 : null);
  useEffect(() => {
    if (installation.data?.state === "ready") {
      reloadStatus();
      health.reload();
      config.reload();
      capabilities.reload();
    }
  }, [installation.data?.state]);

  const install = async () => {
    setInstallBusy(true);
    try {
      await api.qsignInstallStart();
      installation.reload();
    } catch (error) {
      toast({ tone: "danger", title: "无法开始部署", detail: describeError(error) });
      installation.reload();
    } finally { setInstallBusy(false); }
  };

  const [workersText, setWorkersText] = useState("");
  const [idleText, setIdleText] = useState("");
  const [problems, setProblems] = useState<string[]>([]);
  const [validated, setValidated] = useState(false);
  const [busy, setBusy] = useState(false);
  const [conflict, setConflict] = useState(false);
  const [saved, setSaved] = useState(false);
  const [confirmOpen, setConfirmOpen] = useState(false);

  useVisibleInterval(() => {
    health.reload();
  }, POLL_MS);

  useEffect(() => {
    if (!config.data) return;
    setWorkersText(String(config.data.settings.max_workers));
    setIdleText(String(config.data.settings.worker_idle_seconds));
    setProblems([]);
    setValidated(false);
    setConflict(false);
  }, [config.data]);

  const parsed = useMemo(() => {
    const next: string[] = [];
    const maxWorkers = parseBoundedInt(workersText, 64);
    if (maxWorkers === undefined || maxWorkers < 1) next.push("worker 数量必须是 1 到 64 之间的整数。");
    const idleSeconds = parseBoundedInt(idleText, 86400);
    if (idleSeconds === undefined || idleSeconds < 60) next.push("空闲回收时间必须是 60 到 86400 秒之间的整数。");
    const settings: QsignSettings | null =
      next.length === 0 && maxWorkers !== undefined && idleSeconds !== undefined
        ? { max_workers: maxWorkers, worker_idle_seconds: idleSeconds }
        : null;
    return { problems: next, settings };
  }, [workersText, idleText]);

  const dirty = useMemo(() => {
    if (!config.data || !parsed.settings) return false;
    const current = config.data.settings;
    return (
      current.max_workers !== parsed.settings.max_workers ||
      current.worker_idle_seconds !== parsed.settings.worker_idle_seconds
    );
  }, [config.data, parsed.settings]);

  const isConflict = (error: unknown) => error instanceof ApiError && error.status === 409;

  const runValidate = async (): Promise<boolean> => {
    setProblems(parsed.problems);
    setValidated(false);
    if (!config.data || !parsed.settings) return false;
    setBusy(true);
    try {
      await api.qsignValidate({ revision: config.data.revision, settings: parsed.settings });
      setValidated(true);
      setConflict(false);
      return true;
    } catch (caught) {
      if (isConflict(caught)) setConflict(true);
      else setProblems([describeError(caught)]);
      return false;
    } finally {
      setBusy(false);
    }
  };

  const requestSave = async () => {
    const ok = await runValidate();
    if (ok) setConfirmOpen(true);
  };

  const save = async () => {
    if (!config.data || !parsed.settings) return;
    setBusy(true);
    try {
      await api.qsignSave({ revision: config.data.revision, settings: parsed.settings });
      setSaved(true);
      setValidated(false);
      setConfirmOpen(false);
      config.reload();
      toast({ tone: "ok", title: "签名服务配置已保存", detail: "重启签名服务后生效。" });
    } catch (caught) {
      if (isConflict(caught)) setConflict(true);
      else setProblems([describeError(caught)]);
      setConfirmOpen(false);
    } finally {
      setBusy(false);
    }
  };

  const healthTone: Tone =
    status === null ? "unknown" : status.qsign === "healthy" ? "ok" : status.qsign === "unhealthy" ? "warn" : "danger";
  const healthLabel =
    status === null
      ? "未知"
      : status.qsign === "healthy"
        ? "健康"
        : status.qsign === "unhealthy"
          ? "响应异常"
          : "不可达";

  return (
    <>
      <Panel title="部署签名服务" description="DeepSuki-QSign · 原生 Windows 与 Linux 签名服务">
        {installation.loading && !installation.data ? <SkeletonRows rows={1} /> : installation.error && !installation.data ? (
          <ErrorState message={describeError(installation.error)} onRetry={installation.reload} />
        ) : installation.data && (
          <div className="stack">
            <div className="theme-row">
              <div>
                <strong>{installation.data.supported ? "本机自动部署" : "查看适合当前环境的部署方式"}</strong>
                <p className="field-hint">{installation.data.reason}</p>
              </div>
              {installation.data.supported ? (
                <SukiButton type="button" className="btn btn-primary" onClick={() => void install()}
                  disabled={installBusy || installActive || status?.qsign === "healthy"}>
                  <Download size={15} aria-hidden="true" />
                  {installActive ? "部署中…" : status?.qsign === "healthy" ? "服务已运行" : "一键下载并启动"}
                </SukiButton>
              ) : (
                <a className="btn btn-secondary" href="https://github.com/xiaojiang233/DeepSuki-QSign#readme" target="_blank" rel="noreferrer">
                  <ExternalLink size={15} aria-hidden="true" />部署指南
                </a>
              )}
            </div>
            {installation.data.message && <p className="field-hint" role="status">{installation.data.message}</p>}
            {installActive && (
              <div className="install-progress">
                {installation.data.total_bytes ? (
                  <>
                    <progress aria-label="下载进度" max={installation.data.total_bytes} value={installation.data.downloaded_bytes ?? 0} />
                    <span className="field-hint">
                      {formatBytes(installation.data.downloaded_bytes ?? 0)} / {formatBytes(installation.data.total_bytes)}
                      {` · ${Math.min(100, Math.floor(100 * (installation.data.downloaded_bytes ?? 0) / installation.data.total_bytes))}%`}
                      {installation.data.source ? ` · ${installation.data.source}` : ""}
                    </span>
                  </>
                ) : (
                  <span className="field-hint"><span className="spinner" aria-hidden="true" /> 正在处理，请稍候</span>
                )}
              </div>
            )}
            <p className="field-hint">QSign 下载会测速 GitHub 和第三方镜像并校验文件；首次启动还会下载官方 QQ 运行时，约 319 MiB。签名请求包含 QQ 号、设备标识和协议内容，使用他人服务时这些数据会到达对方机器。</p>
            <p className="field-hint">Windows 本机默认地址为 http://127.0.0.1:18080/sign。请在下方核对 QQNT 的签名地址和平台；现有启动参数可能覆盖配置。</p>
          </div>
        )}
      </Panel>

      <QSignConnection />

      {config.error && (
        <Banner tone="danger" title="无法读取签名服务配置">
          {describeError(config.error)}
        </Banner>
      )}

      <section className="stat-grid" aria-label="签名服务状态">
        <div className="stat">
          <span>WebUI 连接的签名服务</span>
          <strong>
            <Pill tone={healthTone}>{healthLabel}</Pill>
          </strong>
        </div>
        <div className="stat">
          <span>活跃 worker</span>
          <strong>{health.data ? health.data.worker_count : "未知"}</strong>
        </div>
        <div className="stat">
          <span>签名运行时</span>
          <strong>{health.data ? (health.data.runtime_ready ? "已就绪" : "未就绪") : "未知"}</strong>
        </div>
        <div className="stat">
          <span>管理接口版本</span>
          <strong>{health.data?.api_version ?? capabilities.data?.api_version ?? "未知"}</strong>
        </div>
      </section>

      {health.error && (
        <Banner tone="warn" title="无法读取签名服务管理状态">
          {describeError(health.error)}
        </Banner>
      )}

      <Panel
        title="可配置参数"
        description="保存前会先由签名服务校验；修改后需要重启签名服务才生效"
        actions={
          <SukiButton
            type="button"
            className="btn btn-secondary btn-sm"
            onClick={() => {
              config.reload();
              health.reload();
              capabilities.reload();
            }}
            disabled={config.loading}
          >
            <RefreshCw size={14} aria-hidden="true" />
            重新加载
          </SukiButton>
        }
      >
        {config.loading && !config.data ? (
          <SkeletonRows rows={3} />
        ) : !config.data ? (
          <ErrorState message={describeError(config.error)} onRetry={config.reload} />
        ) : (
          <div className="stack">
            {config.data.restart_required && (
              <Banner tone="warn" title="当前配置需要重启签名服务">
                已保存的参数与签名服务启动时读取的不一致，重启后才会生效。
              </Banner>
            )}
            {saved && (
              <Banner tone="ok" title="配置已保存">
                重启签名服务后生效。
              </Banner>
            )}
            {conflict && (
              <Banner
                tone="danger"
                title="配置已被其他操作修改"
                action={
                  <SukiButton type="button" className="btn btn-secondary btn-sm" onClick={config.reload}>
                    重新加载
                  </SukiButton>
                }
              >
                重新加载后再保存，避免覆盖别人的修改。
              </Banner>
            )}
            {problems.length > 0 && (
              <Banner tone="danger" title="参数未通过校验">
                <ul>
                  {problems.map((item) => (
                    <li key={item}>{item}</li>
                  ))}
                </ul>
              </Banner>
            )}
            {validated && problems.length === 0 && (
              <Banner tone="ok" title="校验通过">
                签名服务接受了当前参数，可以保存。
              </Banner>
            )}

            <div className="form-grid">
              <label className="field">
                <span className="field-label">worker 数量上限</span>
                <SukiInput
                  value={workersText}
                  inputMode="numeric"
                  onChange={(event) => {
                    setWorkersText(event.target.value);
                    setValidated(false);
                    setSaved(false);
                  }}
                />
                <span className="field-hint">1 到 64 之间的整数。</span>
              </label>
              <label className="field">
                <span className="field-label">空闲回收时间（秒）</span>
                <SukiInput
                  value={idleText}
                  inputMode="numeric"
                  onChange={(event) => {
                    setIdleText(event.target.value);
                    setValidated(false);
                    setSaved(false);
                  }}
                />
                <span className="field-hint">60 到 86400 秒之间的整数。</span>
              </label>
            </div>

            <div className="inline-actions">
              <SukiButton type="button" className="btn btn-secondary" onClick={() => void runValidate()} disabled={busy}>
                校验
              </SukiButton>
              <SukiButton
                type="button"
                className="btn btn-primary"
                onClick={() => void requestSave()}
                disabled={busy || !dirty}
              >
                <Save size={14} aria-hidden="true" />
                保存配置
              </SukiButton>
              <span className="faint">{dirty ? "有未保存的修改" : "当前参数与已保存的一致"}</span>
            </div>
          </div>
        )}
      </Panel>

      <Panel title="管理接口能力" description="来自签名服务的管理接口，不包含签名接口本身">
        {capabilities.loading && !capabilities.data ? (
          <SkeletonRows rows={2} />
        ) : capabilities.error ? (
          <ErrorState message={describeError(capabilities.error)} onRetry={capabilities.reload} />
        ) : (capabilities.data?.capabilities?.length ?? 0) === 0 ? (
          <EmptyState title="未返回能力列表" description="签名服务可能不支持能力发现，或管理令牌未配置。" />
        ) : (
          <div className="inline-actions">
            {capabilities.data?.capabilities?.map((item) => <Tag key={item}>{item}</Tag>)}
          </div>
        )}
      </Panel>

      <Panel title="说明">
        <div className="inline-actions">
          <KeyRound size={16} aria-hidden="true" />
          <span className="muted">
            WebUI 只通过受保护的管理接口读写 worker 参数，不代理签名接口，也不会用真实待签名内容做连通性测试。
          </span>
        </div>
      </Panel>

      <ConfirmDialog
        open={confirmOpen}
        title="保存签名服务配置"
        description="保存后需要重启签名服务才会生效。"
        confirmLabel="保存"
        busy={busy}
        onConfirm={() => void save()}
        onClose={() => setConfirmOpen(false)}
      >
        <dl className="kv-list">
          <div className="kv">
            <dt>worker 数量上限</dt>
            <dd>{parsed.settings?.max_workers ?? "未填写"}</dd>
          </div>
          <div className="kv">
            <dt>空闲回收时间</dt>
            <dd>{parsed.settings?.worker_idle_seconds ?? "未填写"} 秒</dd>
          </div>
        </dl>
      </ConfirmDialog>
    </>
  );
}
