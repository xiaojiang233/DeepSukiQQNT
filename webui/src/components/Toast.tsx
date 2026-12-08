import { createContext, useCallback, useContext, useMemo, useRef, useState, type ReactNode } from "react";
import { X } from "lucide-react";
import { useSukiGlass, SukiButton } from "./SukiGlass";
import type { GlassOptics } from "./liquid-glass/glass-layer";
import { createToaster, GlassToaster } from "./liquid-glass/glass-toast";

export type ToastTone = "ok" | "warn" | "danger" | "info";

type ToastItem = { id: number; tone: ToastTone; title: string; detail?: string };

type ToastContextValue = { push: (toast: Omit<ToastItem, "id">) => void };

// Keep the rim and the stack animation, but never refract text through a notification.
const lightToastOptics: GlassOptics = {
  tintColor: "#fff7fc",
  borderColor: "#f1b9d7",
  borderAlpha: 0.45,
};
const darkToastOptics: GlassOptics = {
  tintColor: "#241a32", borderColor: "#bd8eaf", borderAlpha: 0.52,
  dark: { tintColor: "#241a32", tint: 0.94, borderColor: "#bd8eaf", borderAlpha: 0.52 },
};

const ToastContext = createContext<ToastContextValue | null>(null);

export function ToastProvider({ children, theme }: { children: ReactNode; theme: "light" | "night" }) {
  const glass = useSukiGlass();
  const [toaster] = useState(() => createToaster<ReactNode>());
  const [items, setItems] = useState<ToastItem[]>([]);
  const nextId = useRef(1);

  const push = useCallback((toast: Omit<ToastItem, "id">) => {
    const lifetime = toast.tone === "danger" ? 9500 : toast.tone === "warn" ? 8000 : 7200;
    if (glass) {
      const type = { ok: "success", warn: "warning", danger: "error", info: "info" } as const;
      toaster({ type: type[toast.tone], title: toast.title, description: toast.detail, duration: lifetime });
      return;
    }
    const id = nextId.current++;
    setItems((current) => [...current.slice(-3), { ...toast, id }]);
    window.setTimeout(() => setItems((current) => current.filter((item) => item.id !== id)), lifetime);
  }, [glass, toaster]);

  const dismiss = useCallback((id: number) => {
    setItems((current) => current.filter((item) => item.id !== id));
  }, []);

  const value = useMemo(() => ({ push }), [push]);

  return (
    <ToastContext.Provider value={value}>
      {children}
      {glass && <GlassToaster toaster={toaster} title="操作通知" labels={{ less: "收起", clear: "清除" }}
        offset={20} className="suki-toaster" tint={0.93} optics={theme === "night" ? darkToastOptics : lightToastOptics} gather={false} />}
      <div className="toast-region" role="status" aria-live="polite">
        {items.map((item) => (
          <div key={item.id} className={`toast toast-${item.tone}`}>
            <div className="toast-body">
              <strong className="toast-title">{item.title}</strong>
              {item.detail && <span className="toast-detail">{item.detail}</span>}
            </div>
            <SukiButton type="button" className="btn btn-ghost btn-icon" onClick={() => dismiss(item.id)} aria-label="关闭提示">
              <X size={14} aria-hidden="true" />
            </SukiButton>
          </div>
        ))}
      </div>
    </ToastContext.Provider>
  );
}

export function useToast(): (toast: Omit<ToastItem, "id">) => void {
  const context = useContext(ToastContext);
  if (!context) throw new Error("useToast must be used inside ToastProvider");
  return context.push;
}
