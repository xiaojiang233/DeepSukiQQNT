import { useEffect, useRef, type MouseEvent, type RefObject } from "react";
import { Info, LogOut, Menu, Moon, RefreshCw, Sun, X } from "lucide-react";
import qqntIcon from "../assets/qqnt-icon.png";
import { Avatar } from "../components/Avatar";
import { SukiButton, useSukiGlass } from "../components/SukiGlass";
import { GlassButtonGroup, GlassButtonGroupItem, GlassButtonGroupSeparator } from "../components/liquid-glass/glass-button-group";
import { NAV_GROUPS, findPage, pageVisibleOffline, type PageId } from "./nav";
import { useStatus } from "./StatusContext";

export function Topbar({
  page,
  onOpenMenu,
  menuOpen,
  menuTrigger,
  theme,
  onToggleTheme,
}: {
  page: PageId;
  onOpenMenu: () => void;
  menuOpen: boolean;
  menuTrigger: RefObject<HTMLButtonElement | null>;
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
        <SukiButton ref={menuTrigger} type="button" className="btn suki-menu-trigger only-mobile" onClick={onOpenMenu}
          aria-label="打开导航菜单" aria-haspopup="dialog" aria-expanded={menuOpen} aria-controls="workspace-navigation">
          <Menu size={18} aria-hidden="true" />
        </SukiButton>
        <div className="topbar-title">
          <h1>{meta.label}</h1>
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
  onDismiss: () => void;
  onNavigate: (page: PageId) => void;
  onLogout: () => void;
};

export function WorkspaceNavigation({ page, compact, open, onDismiss, onNavigate, onLogout }: NavigationProps) {
  const { status } = useStatus();
  const dialog = useRef<HTMLDialogElement>(null);
  const dismissButton = useRef<HTMLButtonElement>(null);
  const lastButton = useRef<HTMLButtonElement>(null);
  const accountId = status?.account?.user_id ? String(status.account.user_id) : "";
  const nickname = status?.account?.nickname ?? "";
  const online = status?.qq === "online";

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
      <strong>DeepSuki QQNT</strong>
      {compact && <button ref={dismissButton} type="button" className="rail-close" onClick={onDismiss} aria-label="关闭导航菜单" autoFocus>
        <X size={18} aria-hidden="true" />
      </button>}
    </div>
    <nav className="rail-nav" aria-label="主导航">
      {NAV_GROUPS.map((group) => {
        const items = online ? group.items : group.items.filter((item) => pageVisibleOffline(item.id));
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
    <dialog ref={dialog} id="workspace-navigation" className="workspace-drawer" aria-label="导航菜单"
      onCancel={(event) => { event.preventDefault(); onDismiss(); }}
      onKeyDown={(event) => {
        if (event.key !== "Tab") return;
        const edge = event.shiftKey ? dismissButton.current : lastButton.current;
        if (event.target !== edge) return;
        event.preventDefault();
        (event.shiftKey ? lastButton.current : dismissButton.current)?.focus();
      }}
      onClick={(event) => { if (event.target === event.currentTarget) onDismiss(); }}>
      <div className="workspace-rail">{contents}</div>
    </dialog>
  ) : <aside className="workspace-rail">{contents}</aside>;
}
