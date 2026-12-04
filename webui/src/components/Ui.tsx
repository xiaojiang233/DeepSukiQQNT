import type { ReactNode } from "react";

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
    <section className="panel">
      {(title || actions) && (
        <header className="panel-head">
          <div>
            {title && <h2>{title}</h2>}
            {description && <p>{description}</p>}
          </div>
          {actions && <div className="inline-actions">{actions}</div>}
        </header>
      )}
      <div className={bodyClassName ? `panel-body ${bodyClassName}` : "panel-body"}>{children}</div>
      {footer && <footer className="panel-foot">{footer}</footer>}
    </section>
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
  return (
    <div className={`banner banner-${tone}`} role={tone === "danger" ? "alert" : "status"}>
      <div className="banner-body">
        {title && <strong className="banner-title">{title}</strong>}
        {children}
      </div>
      {action}
    </div>
  );
}
