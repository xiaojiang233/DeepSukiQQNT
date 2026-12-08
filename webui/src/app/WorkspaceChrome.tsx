import { useEffect, useRef, type MouseEvent } from "react";
import { Ellipsis, Info, LogOut, Moon, RefreshCw, Sun, X } from "lucide-react";
import qqntIcon from "../assets/qqnt-icon.png";
import { Avatar } from "../components/Avatar";
import { useSukiGlass, SukiCapsule, SukiButton } from "../components/SukiGlass";
import { GlassButtonGroup, GlassButtonGroupItem, GlassButtonGroupSeparator } from "../components/liquid-glass/glass-button-group";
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
  const glass = useSukiGlass();
  const meta = findPage(page);
  const themeLabel = theme === "night" ? "切换到樱日主题" : "切换到樱夜主题";
  const themeIcon = theme === "night" ? <Sun aria-hidden="true" /> : <Moon aria-hidden="true" />;
  const streamLabel = status === null ? "事件流未知" : status.event_stream ? "事件流已连接" : "事件流未连接";

  return (
    <header className="topbar">
      <div className="topbar-leading">
        <div className="topbar-title">
          <h1><SukiCapsule principal>{meta.label}</SukiCapsule></h1>
          <p>{meta.description}</p>
        </div>
      </div>
      <div className="topbar-actions">
        {page !== "overview" && <span className="suki-stream-status hide-mobile" data-connected={status?.event_stream === true}>
          {streamLabel}
        </span>}
        {glass ? (
          <GlassButtonGroup aria-label="页面操作" size="lg" material="tinted" className="suki-toolbar">
            <GlassButtonGroupItem className="suki-toolbar-item" onClick={reload} disabled={loading}
              aria-label="刷新运行状态" title="刷新运行状态">
              <RefreshCw aria-hidden="true" />
            </GlassButtonGroupItem>
            <GlassButtonGroupSeparator />
            <GlassButtonGroupItem className="suki-toolbar-item" onClick={onToggleTheme} aria-label={themeLabel} title={themeLabel}>
              {themeIcon}
            </GlassButtonGroupItem>
          </GlassButtonGroup>
        ) : (
          <div role="group" aria-label="页面操作" className="suki-toolbar suki-toolbar--fallback">
            <button type="button" className="suki-toolbar-item" onClick={reload} disabled={loading}
              aria-label="刷新运行状态" title="刷新运行状态"><RefreshCw aria-hidden="true" /></button>
            <span className="suki-toolbar-rule" aria-hidden="true" />
            <button type="button" className="suki-toolbar-item" onClick={onToggleTheme} aria-label={themeLabel} title={themeLabel}>
              {themeIcon}
            </button>
          </div>
        )}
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
  const dismissButton = useRef<HTMLButtonElement>(null);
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
    if (open && !drawer.open) drawer.showModal();
    else if (!open && drawer.open) drawer.close();
    return () => { if (drawer.open) drawer.close(); };
  }, [compact, open]);

  function follow(event: MouseEvent<HTMLAnchorElement>, id: PageId) {
    if (event.button !== 0 || event.metaKey || event.ctrlKey || event.shiftKey || event.altKey) return;
    event.preventDefault();
    dialog.current?.close();
    onNavigate(id);
  }

  const contents = <>
    <div className="rail-brand">
      <img src={qqntIcon} alt="" width="28" height="28" />
      <strong>{compact ? "更多" : "DeepSuki QQNT"}</strong>
      {compact && <SukiButton ref={dismissButton} type="button" className="rail-close" onClick={onDismiss} aria-label="关闭更多" autoFocus>
        <X size={18} aria-hidden="true" />
      </SukiButton>}
    </div>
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
      <SukiButton ref={lastButton} type="button" className="rail-close" onClick={onLogout} aria-label="退出登录" title="退出登录">
        <LogOut size={16} aria-hidden="true" />
      </SukiButton>
    </div>
  </>;

  return compact ? (
    <>
      <div className="workspace-dock-slot">
        <nav className="workspace-dock" aria-label="底部导航" data-active-slot={activeSlot}
          data-glass-host={glass ? "" : undefined}>
          {glass && <GlassLayer tint={0.76} blur={6} swell={false} />}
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
          const edge = event.shiftKey ? dismissButton.current : lastButton.current;
          if (event.target !== edge) return;
          event.preventDefault();
          (event.shiftKey ? lastButton.current : dismissButton.current)?.focus();
        }}
        onClick={(event) => { if (event.target === event.currentTarget) onDismiss(); }}>
        {open && glass && <GlassLayer tint={0.91} blur={7} swell={false} />}
        <div className="workspace-rail">{contents}</div>
      </dialog>
    </>
  ) : <aside className="workspace-rail">{contents}</aside>;
}
