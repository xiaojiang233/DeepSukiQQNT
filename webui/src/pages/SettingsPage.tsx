import { SukiButton } from "../components/SukiGlass";
import { SukiSwitch, SukiTabs } from "../components/SukiControls";
import { Panel } from "../components/Ui";
import { useEffect, useState } from "react";
import { api } from "../api/endpoints";
import { describeError } from "../api/client";
import type { SukiSetting } from "../api/types";
import { ErrorState, SkeletonRows } from "../components/States";
import { useResource } from "../hooks/useResource";
import { useToast } from "../components/Toast";

type Theme = "light" | "night";
type Motion = "auto" | "reduce";

export function SettingsPage({
  theme,
  onThemeChange,
  motion,
  onMotionChange,
}: {
  theme: Theme;
  onThemeChange: (theme: Theme) => void;
  motion: Motion;
  onMotionChange: (motion: Motion) => void;
}) {
  const setting = useResource((signal) => api.sukiSetting(signal), []);
  const [current, setCurrent] = useState<SukiSetting | null>(null);
  const [busy, setBusy] = useState(false);
  const toast = useToast();
  useEffect(() => { if (setting.data) setCurrent(setting.data); }, [setting.data]);

  const changeSuki = async (enabled: boolean) => {
    if (!current || busy || (enabled && current.forced_off)) return;
    setBusy(true);
    try {
      setCurrent(await api.saveSukiSetting(current.revision, enabled));
      toast({ tone: "ok", title: enabled ? "已开启 #suki 回应" : "已关闭 #suki 回应" });
    } catch (error) {
      toast({ tone: "danger", title: "保存失败", detail: describeError(error) });
      setting.reload();
    } finally { setBusy(false); }
  };

  return (
    <>
      <div className="settings-grid">
        <Panel title="外观" description="偏好保存在本机浏览器，可随时改回">
          <div className="stack">
            <div className="theme-row">
              <span>主题</span>
              <SukiTabs<Theme> aria-label="主题" value={theme} onValueChange={onThemeChange}
                options={[{value: "light", label: "樱日"}, {value: "night", label: "樱夜"}]} />
            </div>
            <div className="theme-row">
              <span>动效</span>
              <SukiTabs<Motion> aria-label="动效" value={motion} onValueChange={onMotionChange}
                options={[{value:"auto",label:"跟随系统"},{value:"reduce",label:"减少动效"}]} />
            </div>
            <p className="field-hint">
              减少动效会关闭过渡与动画；系统的“减少动态效果”设置始终生效。
            </p>
          </div>
        </Panel>
        <Panel title="系统命令" description="控制 QQNT 内置的状态回应">
          {setting.loading && !current ? <SkeletonRows rows={1} /> : setting.error && !current ? (
            <ErrorState message={describeError(setting.error)} onRetry={setting.reload} />
          ) : current && (
            <div className="stack">
              <SukiSwitch label="#suki 回应" checked={current.active} disabled={busy || current.forced_off}
                theme={theme === "night" ? "dark" : "light"} onChange={enabled => void changeSuki(enabled)} />
              {current.forced_off && current.enabled && (
                <SukiButton type="button" className="btn btn-link" disabled={busy} onClick={() => void changeSuki(false)}>
                  同时关闭配置中的开关
                </SukiButton>
              )}
              <p className="field-hint">开启后，收到单独的 #suki 会回复版本和在线时长；关闭后该消息会正常上报。更改立即生效。</p>
              {current.forced_off && <p className="field-hint">启动参数 --no-suki-command 已强制关闭，请移除该参数后开启。</p>}
            </div>
          )}
        </Panel>
      </div>
    </>
  );
}
