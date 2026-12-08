import { useEffect, useRef, type MouseEvent } from "react";
import { Ellipsis, Info, LogOut, Moon, RefreshCw, Sun } from "lucide-react";
import qqntIcon from "../assets/qqnt-icon.png";
import { Avatar } from "../components/Avatar";
import { useSukiGlass, SukiButton, SukiCapsule, panelOptics } from "../components/SukiGlass";
import { GlassLayer } from "../components/liquid-glass/glass-layer";
import { NAV_GROUPS, findPage, pageVisibleOffline, type PageId } from "./nav";
import { useStatus } from "./StatusContext";

export function Topbar({
  page,
  theme,
  onToggleTheme,
}: {
  page: PageId;
  theme: "light" | "night";
  onToggleTheme: () => void;
}) {
  const { status: lastStatus, error, reload, loading } = useStatus();
  const status = error ? null : lastStatus;
  const meta = findPage(page);
  const themeLabel = theme === "night" ? "切换到樱日主题" : "切换到樱夜主题";
  const themeIcon = theme === "night" ? <Sun size={18} aria-hidden="true" /> : <Moon size={18} aria-hidden="true" />;
  const streamLabel = status === null ? "事件流未知" : status.event_stream ? "事件流已连接" : "事件流未连接";

  return (
    <header className="topbar">
      <div className="topbar-scrim" aria-hidden="true" />
      <div className="topbar-leading">
        <div className="topbar-title">
          <h1><SukiCapsule principal>{meta.label}</SukiCapsule></h1>
        </div>
      </div>
      <div className="topbar-actions">
        {page !== "overview" && <span className="suki-stream-status hide-mobile" data-connected={status?.event_stream === true}>
          {streamLabel}
        </span>}
        <SukiButton type="button" className="suki-toolbar-btn" onClick={reload} disabled={loading}
          aria-label="刷新运行状态" title="刷新运行状态">
          <RefreshCw size={18} aria-hidden="true" />
        </SukiButton>
        <SukiButton type="button" className="suki-toolbar-btn" onClick={onToggleTheme} aria-label={themeLabel} title={themeLabel}>
          {themeIcon}
        </SukiButton>
      </div>
    </header>
  );
}

type NavigationProps = {
  page: PageId;
  compact: boolean;
  open: boolean;
  onOpen: () => void;
  onDismiss: () => void;
  onNavigate: (page: PageId) => void;
  onLogout: () => void;
};

export function WorkspaceNavigation({ page, compact, open, onOpen, onDismiss, onNavigate, onLogout }: NavigationProps) {
  const { status } = useStatus();
  const dialog = useRef<HTMLDialogElement>(null);
  const lastButton = useRef<HTMLButtonElement>(null);
  const accountId = status?.account?.user_id ? String(status.account.user_id) : "";
  const nickname = status?.account?.nickname ?? "";
  const online = status?.qq === "online";
  const glass = useSukiGlass();
  const primary: PageId[] = ["overview", online ? "messages" : "login", "logs"];
  const activeSlot = open || !primary.includes(page) ? 3 : primary.indexOf(page);

  useEffect(() => {
    const drawer = dialog.current;
    if (!drawer) return;
    if (open && !drawer.open) {
      drawer.showModal();
      drawer.querySelector<HTMLElement>(".rail-link")?.focus();
    } else if (!open && drawer.open) drawer.close();
    return () => { if (drawer.open) drawer.close(); };
  }, [compact, open]);

  function follow(event: MouseEvent<HTMLAnchorElement>, id: PageId) {
    if (event.button !== 0 || event.metaKey || event.ctrlKey || event.shiftKey || event.altKey) return;
    event.preventDefault();
    dialog.current?.close();
    onNavigate(id);
  }

  const contents = <>
    {!compact && <div className="rail-brand">
      <img src={qqntIcon} alt="" width="28" height="28" />
      <strong>DeepSuki QQNT</strong>
    </div>}
    <nav className="rail-nav" aria-label="主导航">
      {NAV_GROUPS.map((group) => {
        const items = group.items.filter(({ id }) => (online || pageVisibleOffline(id)) && (!compact || !primary.includes(id)));
        if (items.length === 0) return null;
        return (
          <div className="rail-group" key={group.label}>
            <div className="rail-label">{group.label}</div>
            {items.map(({ id, icon: Icon, label }) => (
              <a key={id} className="rail-link" href={`#${id}`}
                aria-current={page === id ? "page" : undefined} onClick={(event) => follow(event, id)}>
                <Icon size={16} aria-hidden="true" /><span>{label}</span>
              </a>
            ))}
          </div>
        );
      })}
      <a className="rail-link rail-about" href="#about" aria-current={page === "about" ? "page" : undefined}
        onClick={(event) => follow(event, "about")}><Info size={16} aria-hidden="true" /><span>关于</span></a>
    </nav>
    <div className="rail-account">
      <Avatar kind="user" id={accountId} label={nickname || "管"} size="sm" />
      <div className="rail-account-detail">
        <strong title={nickname || "管理员"}>{nickname || "管理员"}</strong>
        <span>{accountId ? `QQ ${accountId}` : "未获取账号"}</span>
      </div>
      <button ref={lastButton} type="button" className="rail-close" onClick={onLogout} aria-label="退出登录" title="退出登录">
        <LogOut size={16} aria-hidden="true" />
      </button>
    </div>
  </>;

  return compact ? (
    <>
      <div className="workspace-dock-slot">
        <nav className="workspace-dock" aria-label="底部导航" data-active-slot={activeSlot}
          data-glass-host={glass ? "" : undefined}>
          {glass && <GlassLayer tint={0.46} blur={14} swell={false} optics={{
            ...panelOptics,
            refraction: 0.42,
            bendDepth: 0.55,
            bendCurve: 8,
            rim: 0.28,
            reflection: 0.2,
            bevel: 0.18,
            mirror: 0.55,
            borderAlpha: 0.34,
          }} />}
          <span className="dock-selection" aria-hidden="true" />
          {primary.map((id) => {
            const { icon: Icon } = findPage(id);
            const label = id === "overview" ? "概览" : id === "messages" ? "消息" : id === "login" ? "QQ 登录" : "日志";
            return <a key={id} href={`#${id}`} aria-current={page === id ? "page" : undefined}
              className="dock-item" onClick={(event) => follow(event, id)}>
              <Icon aria-hidden="true" /><span>{label}</span>
            </a>;
          })}
          <button type="button" className="dock-item" onClick={onOpen}
            aria-haspopup="dialog" aria-expanded={open} aria-controls="workspace-navigation"
            aria-current={!primary.includes(page) ? "true" : undefined}>
            <Ellipsis aria-hidden="true" /><span>更多</span>
          </button>
        </nav>
      </div>
      <dialog ref={dialog} id="workspace-navigation" className="workspace-drawer" data-glass-host={open && glass ? "" : undefined} aria-label="更多页面"
        onCancel={(event) => { event.preventDefault(); onDismiss(); }}
        onKeyDown={(event) => {
          if (event.key !== "Tab") return;
          const items = [...event.currentTarget.querySelectorAll<HTMLElement>("a, button")];
          const edge = event.shiftKey ? items[0] : items[items.length - 1];
          if (event.target !== edge) return;
          event.preventDefault();
          (event.shiftKey ? items[items.length - 1] : items[0])?.focus();
        }}
        onClick={(event) => { if (event.target === event.currentTarget) onDismiss(); }}>
        {open && glass && <GlassLayer tint={0.55} blur={12} swell={false} optics={{
          ...panelOptics, refraction: 0.36, bendDepth: 0.45, rim: 0.24, reflection: 0.18, mirror: 0.4, borderAlpha: 0.3,
        }} />}
        <div className="workspace-rail">{contents}</div>
      </dialog>
    </>
  ) : (
    <aside className="workspace-rail" data-glass-host={glass ? "" : undefined}>
      {glass && <GlassLayer tint={0.86} blur={4} swell={false} optics={{ ...panelOptics, mirror: 0 }} />}
      {contents}
    </aside>
  );
}
