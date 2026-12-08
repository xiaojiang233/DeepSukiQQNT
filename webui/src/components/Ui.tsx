import { SukiSurface, SukiCapsule } from "./SukiGlass";
import type { ReactNode } from "react";
import { Check, CircleAlert, Info, TriangleAlert } from "lucide-react";

export type Tone = "ok" | "warn" | "danger" | "info" | "unknown" | "accent";

export function Pill({ tone = "unknown", children }: { tone?: Tone; children: ReactNode }) {
  return (
    <span className={`pill pill-${tone}`}>
      <span className="pill-dot" aria-hidden="true" />
      {children}
    </span>
  );
}

export function Tag({ children, mono = false }: { children: ReactNode; mono?: boolean }) {
  return <span className={mono ? "tag tag-mono" : "tag"}>{children}</span>;
}

export function Panel({
  title,
  description,
  actions,
  children,
  footer,
  bodyClassName,
}: {
  title?: ReactNode;
  description?: ReactNode;
  actions?: ReactNode;
  children: ReactNode;
  footer?: ReactNode;
  bodyClassName?: string;
}) {
  return (
    <SukiSurface className="panel">
      {(title || actions) && (
        <header className="panel-head">
          <div>
            {title && <h2><SukiCapsule>{title}</SukiCapsule></h2>}
            {description && <p>{description}</p>}
          </div>
          {actions && <div className="inline-actions">{actions}</div>}
        </header>
      )}
      <div className={bodyClassName ? `panel-body ${bodyClassName}` : "panel-body"}>{children}</div>
      {footer && <footer className="panel-foot">{footer}</footer>}
    </SukiSurface>
  );
}

export function Banner({
  tone = "info",
  title,
  children,
  action,
}: {
  tone?: "info" | "ok" | "warn" | "danger";
  title?: string;
  children?: ReactNode;
  action?: ReactNode;
}) {
  const Icon = { info: Info, ok: Check, warn: TriangleAlert, danger: CircleAlert }[tone];

  return (
    <div className={`notice notice--${tone}`}>
      <div className="notice-copy" role={tone === "danger" ? "alert" : "status"}>
        <strong className="notice-capsule">
          <Icon size={15} aria-hidden="true" />
          <span>{title ?? children}</span>
        </strong>
        {title != null && children != null && <div className="notice-detail">{children}</div>}
      </div>
      {action && <div className="notice-action">{action}</div>}
    </div>
  );
}
