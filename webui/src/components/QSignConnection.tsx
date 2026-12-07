import { SukiInput } from "./SukiControls";
import { SukiButton } from "./SukiGlass";
import { useEffect, useState } from "react";
import { RefreshCw, Save } from "lucide-react";
import { api } from "../api/endpoints";
import { describeError } from "../api/client";
import { useResource } from "../hooks/useResource";
import { normalizeConfig } from "../utils/endpoints";
import { useToast } from "./Toast";
import { SecretField } from "./SecretField";
import { ErrorState, SkeletonRows } from "./States";
import { Panel } from "./Ui";
import { useStatus } from "../app/StatusContext";

export function QSignConnection() {
  const config = useResource((signal) => api.managementConfig(signal), []);
  const running = useResource((signal) => api.managementStatus(signal), []);
  const { status } = useStatus();
  const [url, setUrl] = useState("");
  const [key, setKey] = useState<string | undefined>();
  const [busy, setBusy] = useState(false);
  const toast = useToast();
  useEffect(() => {
    if (config.data) { setUrl(config.data.sign_url ?? ""); setKey(undefined); }
  }, [config.data]);

  const dirty = !!config.data && (url !== (config.data.sign_url ?? "") || key !== undefined);
  const save = async () => {
    if (!config.data || !dirty || busy) return;
    setBusy(true);
    try {
      const payload = normalizeConfig(config.data);
      if (url !== (config.data.sign_url ?? "")) payload.sign_url = url;
      if (key !== undefined) payload.sign_api_key = key;
      await api.managementValidate(payload);
      await api.managementSave(payload);
      setKey(undefined);
      config.reload();
      toast({ tone: "ok", title: "签名地址已保存", detail: "重启 QQNT 后生效；启动参数可能覆盖此设置。" });
    } catch (error) {
      toast({ tone: "danger", title: "保存失败", detail: describeError(error) });
    } finally { setBusy(false); }
  };

  return (
    <Panel title="QQNT 签名连接" description="设置 QQNT 使用的签名服务地址和 Key">
      {config.loading && !config.data ? <SkeletonRows rows={2} /> : config.error && !config.data ? (
        <ErrorState message={describeError(config.error)} onRetry={config.reload} />
      ) : config.data && (
        <div className="stack">
          <label className="field">
            <span className="field-label">签名服务地址</span>
            <SukiInput value={url} placeholder="http://127.0.0.1:18080/sign" onChange={(event) => setUrl(event.target.value)} />
            <span className="field-hint">
              输入完整的 HTTP(S) 地址；不修改时保留原地址中的隐藏参数。
              {config.data.sign_url_has_query && " 当前地址含有已隐藏的参数或凭据。"}
            </span>
          </label>
          <SecretField label="签名服务 Key" isSet={config.data.sign_api_key_set === true} value={key} onChange={setKey} />
          {running.data?.sign_url && (
            <p className="field-hint">QQNT 当前生效地址：{running.data.sign_url}
              {running.data.sign_url_from_cli ? "（由启动参数指定）" : ""}
              {running.data.sign_url_hidden ? "（敏感参数已隐藏）" : ""}
            </p>
          )}
          <p className="field-hint">QQNT 签名服务状态：
            {status?.login_sign === "healthy" ? "可访问" : status?.login_sign === "unavailable" || status?.login_sign === "unhealthy" ? "不可用" : "无法确认"}
          </p>
          <p className="field-hint">保存后需要重启 QQNT。启动参数 --sign-url 和非空环境变量 DEEPSUKI_QSIGN_API_TOKEN 优先。</p>
          <div className="inline-actions">
            <SukiButton type="button" className="btn btn-secondary" onClick={config.reload} disabled={busy}>
              <RefreshCw size={14} aria-hidden="true" />重新加载
            </SukiButton>
            <SukiButton type="button" className="btn btn-primary" onClick={() => void save()} disabled={!dirty || busy}>
              <Save size={14} aria-hidden="true" />保存连接设置
            </SukiButton>
          </div>
        </div>
      )}
    </Panel>
  );
}
