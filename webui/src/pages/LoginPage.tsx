import { SukiButton } from "../components/SukiGlass";
import { useCallback, useEffect, useState } from "react";
import { QrCode, RefreshCw } from "lucide-react";
import { api, QR_IMAGE_PATH } from "../api/endpoints";
import { describeError } from "../api/client";
import { Avatar } from "../components/Avatar";
import { Banner, Panel, Pill, type Tone } from "../components/Ui";
import { ConfirmDialog } from "../components/Modal";
import { useToast } from "../components/Toast";
import { useResource } from "../hooks/useResource";
import { useVisibleInterval } from "../hooks/useVisibleInterval";
import { useStatus } from "../app/StatusContext";

type Phase =
  | "unknown"
  | "management_unavailable"
  | "idle"
  | "waiting_for_scan"
  | "waiting_for_confirmation"
  | "authenticating"
  | "online"
  | "expired"
  | "cancelled"
  | "failed";

const PHASE_LABEL: Record<Phase, string> = {
  unknown: "状态未知",
  management_unavailable: "无法读取登录阶段",
  idle: "未登录",
  waiting_for_scan: "等待扫码",
  waiting_for_confirmation: "等待手机确认",
  authenticating: "登录中",
  online: "在线",
  expired: "二维码已过期",
  cancelled: "登录已取消",
  failed: "登录失败",
};

const PHASE_TONE: Record<Phase, Tone> = {
  unknown: "unknown",
  management_unavailable: "unknown",
  idle: "warn",
  waiting_for_scan: "info",
  waiting_for_confirmation: "info",
  authenticating: "info",
  online: "ok",
  expired: "warn",
  cancelled: "warn",
  failed: "danger",
};

function toPhase(state: string | undefined): Phase {
  switch (state) {
    case "idle":
      return "idle";
    case "waiting_for_scan":
      return "waiting_for_scan";
    case "waiting_for_confirmation":
      return "waiting_for_confirmation";
    case "confirmed":
    case "authenticated":
      return "authenticating";
    case "online":
      return "online";
    case "expired":
      return "expired";
    case "cancelled":
      return "cancelled";
    case "failed":
      return "failed";
    default:
      return "unknown";
  }
}

function qrHint(phase: Phase): string {
  switch (phase) {
    case "waiting_for_confirmation":
      return "请在手机上确认登录。";
    case "authenticating":
      return "正在登录。";
    case "waiting_for_scan":
      return "请使用手机 QQ 扫描二维码。";
    case "expired":
      return "二维码已过期，请重新开始登录。";
    case "cancelled":
      return "登录已取消，可以重新开始。";
    case "failed":
      return "登录失败，可以重新开始。";
    default:
      return "开始登录后会显示二维码。";
  }
}

export function LoginPage({ onOpenQSign }: { onOpenQSign: () => void }) {
  const { status, reload: reloadStatus } = useStatus();
  const toast = useToast();
  const management = useResource((signal) => api.managementStatus(signal), []);
  const [qrToken, setQrToken] = useState(() => Date.now());
  const [qrFailed, setQrFailed] = useState(false);
  const [starting, setStarting] = useState(false);
  const [leaving, setLeaving] = useState(false);
  const [confirmLogout, setConfirmLogout] = useState(false);
  const [feedback, setFeedback] = useState<{ tone: "ok" | "warn" | "danger"; text: string } | null>(null);

  const managementUnavailable = management.error !== null;
  const signPending = !status;
  const signBlocked = status?.login_sign === "unavailable" || status?.login_sign === "unhealthy";
  const signUnconfirmed = managementUnavailable && status?.login_sign === "unknown" && status.qsign === "unavailable";
  const phase: Phase = managementUnavailable
    ? "management_unavailable"
    : management.data
      ? toPhase(management.data.state)
      : "unknown";

  const showAccount =
    !leaving && (phase === "online" || (managementUnavailable && status?.qq === "online"));
  const showQr =
    !showAccount && !signPending && !signBlocked && !signUnconfirmed &&
    (phase === "waiting_for_scan" ||
      phase === "waiting_for_confirmation" ||
      leaving ||
      (managementUnavailable && status?.qq !== "online"));

  useVisibleInterval(management.reload, 5000);

  useEffect(() => {
    if (leaving && phase !== "online" && phase !== "unknown" && phase !== "management_unavailable") {
      setLeaving(false);
    }
  }, [leaving, phase]);

  useEffect(() => {
    setQrFailed(false);
  }, [qrToken, phase]);

  const startLogin = useCallback(async () => {
    if (!status || status.login_sign === "unavailable" || status.login_sign === "unhealthy") return;
    setStarting(true);
    setFeedback(null);
    try {
      await api.startLogin();
      setQrToken(Date.now());
      management.reload();
      setFeedback({ tone: "ok", text: "已请求开始扫码登录，二维码生成后显示在这里。" });
      toast({ tone: "ok", title: "已请求开始登录" });
      // Keep the button disabled briefly so a double click cannot start a
      // second SSO connect while the first one is still in flight.
      await new Promise((resolve) => window.setTimeout(resolve, 1500));
    } catch (caught) {
      const message = describeError(caught);
      setFeedback({ tone: "danger", text: `无法开始登录：${message}` });
      toast({ tone: "danger", title: "无法开始登录", detail: message });
    } finally {
      setStarting(false);
    }
  }, [management, toast, status]);

  const logout = useCallback(async () => {
    setLeaving(true);
    try {
      await api.qqLogout(!signBlocked);
      setConfirmLogout(false);
      setQrToken(Date.now());
      setQrFailed(false);
      management.reload();
      reloadStatus();
      toast({ tone: "ok", title: "已退出登录" });
    } catch (caught) {
      setLeaving(false);
      const message = describeError(caught);
      toast({ tone: "danger", title: "无法退出登录", detail: message });
    }
  }, [management, reloadStatus, toast, signBlocked]);

  const account = status?.account;
  const canStart =
    !leaving &&
    !managementUnavailable &&
    (phase === "idle" || phase === "expired" || phase === "cancelled" || phase === "failed");

  return (
    <>
      {feedback && (
        <Banner tone={feedback.tone} title="操作结果">
          {feedback.text}
        </Banner>
      )}

      {showAccount ? (
        <Panel title="当前账号" actions={<Pill tone="ok">在线</Pill>}>
          <div className="account-card">
            <Avatar
              kind="user"
              id={account?.user_id ? String(account.user_id) : ""}
              label={account?.nickname || "QQ"}
              size="lg"
            />
            <div className="account-card-text">
              <strong>{account?.nickname || "未获取昵称"}</strong>
              <span>{account?.user_id ? `QQ ${account.user_id}` : "未获取号码"}</span>
            </div>
          </div>
          <div className="inline-actions" style={{ marginTop: "var(--sp-4)" }}>
            <SukiButton type="button" className="btn btn-danger btn-sm" onClick={() => setConfirmLogout(true)} disabled={leaving}>
              退出登录
            </SukiButton>
          </div>
        </Panel>
      ) : (
        <Panel
          title="登录二维码"
          actions={<Pill tone={PHASE_TONE[phase]}>{leaving ? "正在退出" : PHASE_LABEL[phase]}</Pill>}
        >
          {signBlocked && (
            <Banner tone="warn" title="无法连接 QQNT 使用的签名服务">
              <p>请先前往签名服务页面设置地址或部署服务，然后刷新状态。</p>
              <SukiButton type="button" className="btn btn-secondary btn-sm" onClick={onOpenQSign}>前往签名服务</SukiButton>
            </Banner>
          )}
          {signUnconfirmed && (
            <Banner tone="warn" title="无法确认签名服务状态">
              <p>WebUI 无法连接签名服务，也无法读取 QQNT 管理状态。请先检查签名服务配置。</p>
              <SukiButton type="button" className="btn btn-secondary btn-sm" onClick={onOpenQSign}>前往签名服务</SukiButton>
            </Banner>
          )}
          {!signBlocked && !signUnconfirmed && !signPending && status?.login_sign === "unknown" && (
            <p className="field-hint">无法从 WebUI 确认 QQNT 的签名服务状态；请确保 QQNT 能访问签名服务。</p>
          )}
          {showQr && !leaving ? (
            <div className="qr-frame">
              {qrFailed ? (
                <div className="qr-placeholder">
                  <QrCode size={28} aria-hidden="true" />
                  <span>二维码还没生成好。</span>
                </div>
              ) : (
                <img
                  src={`${QR_IMAGE_PATH}?refresh=${qrToken}`}
                  alt="QQ 登录二维码"
                  width={240}
                  height={240}
                  onError={() => setQrFailed(true)}
                />
              )}
            </div>
          ) : (
            <div className="qr-placeholder">
              <QrCode size={28} aria-hidden="true" />
              <span>{signPending ? "正在检查签名服务…" : signBlocked || signUnconfirmed ? "暂不请求二维码，请先检查签名服务。" : leaving ? "正在退出，随后显示二维码。" : qrHint(phase)}</span>
            </div>
          )}
          <div className="inline-actions" style={{ marginTop: "var(--sp-3)" }}>
            {showQr && !leaving && (
              <SukiButton type="button" className="btn btn-secondary btn-sm" onClick={() => setQrToken(Date.now())}>
                <RefreshCw size={14} aria-hidden="true" />
                刷新二维码
              </SukiButton>
            )}
            {canStart && (
              <SukiButton type="button" className="btn btn-primary btn-sm" onClick={() => void startLogin()} disabled={starting || signPending || signBlocked}>
                {starting && <span className="spinner" aria-hidden="true" />}
                {starting ? "正在连接" : "开始登录"}
              </SukiButton>
            )}
          </div>
          {showQr && !leaving && (
            <p className="field-hint" style={{ marginTop: "var(--sp-3)" }}>
              {qrHint(phase)}
            </p>
          )}
        </Panel>
      )}

      <ConfirmDialog
        open={confirmLogout}
        title="退出登录"
        description={signBlocked ? "退出后请先恢复签名服务，再开始扫码登录。" : "退出后会回到扫码登录。"}
        confirmLabel="退出"
        tone="danger"
        busy={leaving}
        onConfirm={() => void logout()}
        onClose={() => {
          if (!leaving) setConfirmLogout(false);
        }}
      />
    </>
  );
}
