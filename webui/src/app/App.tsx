import { useCallback, useEffect, useMemo, useState, type FormEvent } from "react";
import { Info, LogOut, Menu, Moon, RefreshCw, Sun } from "lucide-react";
import qqntIcon from "../assets/qqnt-icon.png";
import { api } from "../api/endpoints";
import { describeError, onUnauthorized, setCsrfToken } from "../api/client";
import type { ConversationTarget } from "../api/types";
import { Avatar } from "../components/Avatar";
import { ToastProvider } from "../components/Toast";
import { SukiGlassProvider, SukiButton, useSukiGlass } from "../components/SukiGlass";
import { GlassButtonGroup, GlassButtonGroupItem, GlassButtonGroupSeparator } from "../components/liquid-glass/glass-button-group";
import { useMediaQuery } from "../hooks/useMediaQuery";
import { usePreference } from "../hooks/usePreference";
import { NAV_GROUPS, findPage, pageVisibleOffline, parseHash, type PageId } from "./nav";
import { StatusProvider, useStatus } from "./StatusContext";
import { OverviewPage } from "../pages/OverviewPage";
import { LoginPage } from "../pages/LoginPage";
import { MessagesPage } from "../pages/MessagesPage";
import { ContactsPage } from "../pages/ContactsPage";
import { NetworkPage } from "../pages/NetworkPage";
import { QSignPage } from "../pages/QSignPage";
import { QZonePage } from "../pages/QZonePage";
import { LogsPage } from "../pages/LogsPage";
import { SettingsPage } from "../pages/SettingsPage";
import { AboutPage } from "../pages/AboutPage";

function useHashPage(): [PageId, (page: PageId) => void] {
  const [page, setPage] = useState<PageId>(() => parseHash(window.location.hash));
  useEffect(() => {
    const listener = () => setPage(parseHash(window.location.hash));
    window.addEventListener("hashchange", listener);
    return () => window.removeEventListener("hashchange", listener);
  }, []);
  const navigate = useCallback((next: PageId) => {
    window.location.hash = next;
    setPage(next);
  }, []);
  return [page, navigate];
}

function useAppearance() {
  const [theme, setTheme] = usePreference<"light" | "night">("deepsuki-qqnt-theme", "light");
  const [motion, setMotion] = usePreference<"auto" | "reduce">("deepsuki-qqnt-motion", "auto");

  useEffect(() => {
    const root = document.documentElement;
    root.dataset.theme = theme;
    root.classList.toggle("dark", theme === "night");
    if (motion === "reduce") root.dataset.motion = "reduce";
    else delete root.dataset.motion;
  }, [theme, motion]);

  return { theme, setTheme, motion, setMotion };
}

function AuthScreen({ onAuthenticated }: { onAuthenticated: () => void }) {
  const [password, setPassword] = useState("");
  const [error, setError] = useState("");
  const [busy, setBusy] = useState(false);

  async function submit(event: FormEvent) {
    event.preventDefault();
    setBusy(true);
    setError("");
    try {
      const result = await api.login(password);
      setCsrfToken(result.csrf);
      setPassword("");
      onAuthenticated();
    } catch (caught) {
      setError(describeError(caught));
    } finally {
      setBusy(false);
    }
  }

  return (
    <main className="auth">
      <section className="auth-card glass" data-glass-skip="">
        <div className="brand-mark" aria-hidden="true">
          <img src={qqntIcon} alt="" />
        </div>
        <div>
          <h1>DeepSuki QQNT 控制台</h1>
          <p>使用管理员密码登录（单管理员）。密码只保存在 WebUI 服务的运行环境里。</p>
        </div>
        <form className="stack" onSubmit={submit}>
          <label className="field">
            <span className="field-label">管理员密码</span>
            <input
              type="password"
              name="password"
              autoComplete="current-password"
              required
              value={password}
              onChange={(event) => setPassword(event.target.value)}
              placeholder="请输入管理员密码"
            />
          </label>
          {error && (
            <p className="field-error" role="alert">
              {error}
            </p>
          )}
          <SukiButton type="submit" className="btn btn-primary btn-block" disabled={busy || !password}>
            {busy && <span className="spinner" aria-hidden="true" />}
            进入控制台
          </SukiButton>
        </form>
        <p className="auth-foot">单管理员 · 默认只监听本机回环</p>
      </section>
    </main>
  );
}

function Topbar({
  page,
  onOpenMenu,
  theme,
  onToggleTheme,
}: {
  page: PageId;
  onOpenMenu: () => void;
  theme: "light" | "night";
  onToggleTheme: () => void;
}) {
  const { status, reload, loading } = useStatus();
  const glass = useSukiGlass();
  const meta = findPage(page);
  const themeLabel = theme === "night" ? "切换到樱日主题" : "切换到樱夜主题";
  const themeIcon = theme === "night" ? <Sun aria-hidden="true" /> : <Moon aria-hidden="true" />;
  const streamLabel = status === null ? "事件流未知" : status.event_stream ? "事件流已连接" : "事件流未连接";

  return (
    <header className="topbar">
      <div className="topbar-leading">
        <SukiButton type="button" className="btn suki-menu-trigger only-mobile" onClick={onOpenMenu} aria-label="打开导航菜单">
          <Menu size={18} aria-hidden="true" />
        </SukiButton>
        <div className="topbar-title">
          <h1>{meta.label}</h1>
          {page !== "overview" && <p>{meta.description}</p>}
        </div>
      </div>
      <div className="topbar-actions">
        <span className="suki-stream-status hide-mobile" data-connected={status?.event_stream === true}>
          {streamLabel}
        </span>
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

function Sidebar({
  page,
  open,
  onNavigate,
  onLogout,
}: {
  page: PageId;
  open: boolean;
  onNavigate: (page: PageId) => void;
  onLogout: () => void;
}) {
  const { status } = useStatus();
  const accountId = status?.account?.user_id ? String(status.account.user_id) : "";
  const nickname = status?.account?.nickname ?? "";
  const online = status?.qq === "online";
  const compact = useMediaQuery("(max-width: 1023px)");

  return (
    <aside className="sidebar suki-sidebar" data-open={open} inert={compact && !open}>
      <div className="sidebar-brand">
        <div className="brand-mark" aria-hidden="true">
          <img src={qqntIcon} alt="" />
        </div>
        <div className="brand-text">
          <strong>DeepSuki</strong>
        </div>
      </div>

      <nav aria-label="主导航">
        {NAV_GROUPS.map((group) => {
          const items = online ? group.items : group.items.filter((item) => pageVisibleOffline(item.id));
          if (items.length === 0) return null;
          return (
            <div className="nav-group" key={group.label}>
              <div className="nav-group-label">{group.label}</div>
              {items.map((item) => {
                const Icon = item.icon;
                return (
                  <button
                    key={item.id}
                    type="button"
                    className="nav-item"
                    aria-current={page === item.id ? "page" : undefined}
                    onClick={() => onNavigate(item.id)}
                  >
                    <Icon size={17} aria-hidden="true" />
                    {item.label}
                  </button>
                );
              })}
            </div>
          );
        })}
      </nav>

      <button type="button" className="nav-item sidebar-about" aria-current={page === "about" ? "page" : undefined}
        onClick={() => onNavigate("about")}>
        <Info size={17} aria-hidden="true" />关于
      </button>
      <div className="sidebar-foot">
        <Avatar kind="user" id={accountId} label={nickname || "管"} size="sm" />
        <div className="sidebar-foot-text">
          <strong>{nickname || "管理员"}</strong>
          <span>{accountId ? `QQ ${accountId}` : "未获取账号"}</span>
        </div>
        <SukiButton type="button" className="btn btn-ghost btn-icon" onClick={onLogout} aria-label="退出登录">
          <LogOut size={16} aria-hidden="true" />
        </SukiButton>
      </div>
    </aside>
  );
}

function Shell({
  theme,
  onToggleTheme,
  onThemeChange,
  motion,
  onMotionChange,
}: {
  theme: "light" | "night";
  onToggleTheme: () => void;
  onThemeChange: (theme: "light" | "night") => void;
  motion: "auto" | "reduce";
  onMotionChange: (value: "auto" | "reduce") => void;
}) {
  const { status } = useStatus();
  const online = status?.qq === "online";
  const [page, navigate] = useHashPage();
  const [menuOpen, setMenuOpen] = useState(false);
  const [pendingConversation, setPendingConversation] = useState<ConversationTarget | null>(null);
  const compact = useMediaQuery("(max-width: 1023px)");

  useEffect(() => {
    if (!menuOpen) return;
    const onKey = (event: KeyboardEvent) => {
      if (event.key === "Escape") setMenuOpen(false);
    };
    window.addEventListener("keydown", onKey);
    return () => window.removeEventListener("keydown", onKey);
  }, [menuOpen]);

  useEffect(() => {
    if (status && !online && !pageVisibleOffline(page)) navigate("login");
  }, [status, online, page, navigate]);

  const go = useCallback(
    (next: PageId) => {
      navigate(next);
      setMenuOpen(false);
    },
    [navigate],
  );

  const openConversation = useCallback(
    (target: ConversationTarget) => {
      setPendingConversation(target);
      go("messages");
    },
    [go],
  );

  const clearPendingConversation = useCallback(() => setPendingConversation(null), []);

  const content = useMemo(() => {
    switch (page) {
      case "overview":
        return <OverviewPage onNavigate={go} onOpenConversation={openConversation} />;
      case "login":
        return <LoginPage onOpenQSign={() => go("qsign")} />;
      case "messages":
        return (
          <MessagesPage pending={pendingConversation} onPendingConsumed={clearPendingConversation} />
        );
      case "contacts":
        return <ContactsPage onNavigate={go} onOpenConversation={openConversation} />;
      case "network":
        return <NetworkPage theme={theme} />;
      case "qsign":
        return <QSignPage />;
      case "qzone":
        return <QZonePage />;
      case "logs":
        return <LogsPage />;
      case "about":
        return <AboutPage />;
      case "settings":
        return (
          <SettingsPage
            theme={theme}
            onThemeChange={onThemeChange}
            motion={motion}
            onMotionChange={onMotionChange}
          />
        );
      default:
        return <OverviewPage onNavigate={go} onOpenConversation={openConversation} />;
    }
  }, [
    page,
    go,
    openConversation,
    pendingConversation,
    clearPendingConversation,
    theme,
    onThemeChange,
    motion,
    onMotionChange,
  ]);

  return (
    <div className="app">
      <a className="skip-link" href="#main">
        跳到主要内容
      </a>
      {compact && menuOpen && <button type="button" className="scrim" aria-label="关闭导航菜单" onClick={() => setMenuOpen(false)} />}
      <Sidebar page={page} open={menuOpen} onNavigate={go} onLogout={() => void logout()} />
      <div className="main">
        <Topbar
          page={!online && !pageVisibleOffline(page) ? "login" : page}
          onOpenMenu={() => setMenuOpen(true)}
          theme={theme}
          onToggleTheme={onToggleTheme}
        />
        <main id="main" className="page" tabIndex={-1}>
          <div key={page} className={`page-content page-content--${page}`}>
          {!online && !pageVisibleOffline(page) ? (
            status === null ? (
              <p className="muted" role="status">
                正在确认登录状态…
              </p>
            ) : (
              <LoginPage onOpenQSign={() => go("qsign")} />
            )
          ) : (
            content
          )}
          </div>
        </main>
      </div>
    </div>
  );
}

async function logout(): Promise<void> {
  try {
    await api.logout();
  } catch {
    /* the local session is dropped either way */
  }
  setCsrfToken("");
  window.location.reload();
}

export function App() {
  const [authenticated, setAuthenticated] = useState<boolean | null>(null);
  const { theme, setTheme, motion, setMotion } = useAppearance();

  useEffect(() => {
    let active = true;
    api
      .session()
      .then((session) => {
        if (!active) return;
        setCsrfToken(session.csrf ?? "");
        setAuthenticated(session.authenticated);
      })
      .catch(() => {
        if (active) setAuthenticated(false);
      });
    return () => {
      active = false;
    };
  }, []);

  useEffect(() => {
    onUnauthorized(() => setAuthenticated(false));
    return () => onUnauthorized(null);
  }, []);

  const toggleTheme = useCallback(() => setTheme(theme === "night" ? "light" : "night"), [theme, setTheme]);

  if (authenticated === null) {
    return (
      <div className="auth">
        <p className="muted" role="status">
          正在检查登录状态…
        </p>
      </div>
    );
  }

  return (
    <SukiGlassProvider reduced={motion === "reduce"}>
      <ToastProvider theme={theme}>
      {authenticated ? (
        <StatusProvider>
          <Shell
            theme={theme}
            onToggleTheme={toggleTheme}
            onThemeChange={setTheme}
            motion={motion}
            onMotionChange={setMotion}
          />
        </StatusProvider>
      ) : (
        <AuthScreen onAuthenticated={() => setAuthenticated(true)} />
      )}
      </ToastProvider>
    </SukiGlassProvider>
  );
}
