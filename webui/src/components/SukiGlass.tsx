import { createContext, useContext, useEffect, useState, type ComponentProps, type ReactNode } from "react";
import { useMediaQuery } from "../hooks/useMediaQuery";
import { GlassButton } from "./liquid-glass/glass-button";
import { GlassCard } from "./liquid-glass/glass-card";
import { getGlassEngine } from "./liquid-glass/engine";
import { GlassLayer } from "./liquid-glass/glass-layer";

const Effects = createContext(false);

export function SukiGlassProvider({ reduced, children }: { reduced: boolean; children: ReactNode }) {
  const reduceMotion = useMediaQuery("(prefers-reduced-motion: reduce)");
  const reduceTransparency = useMediaQuery("(prefers-reduced-transparency: reduce)");
  const forcedColors = useMediaQuery("(forced-colors: active)");
  const allowed = !reduced && !reduceMotion && !reduceTransparency && !forcedColors;
  const [webgl, setWebgl] = useState(false);
  useEffect(() => {
    if (allowed) setWebgl("adoptedStyleSheets" in document && typeof CSSStyleSheet.prototype.replaceSync === "function" && Boolean(getGlassEngine()));
  }, [allowed]);
  return <Effects.Provider value={allowed && webgl}>{children}</Effects.Provider>;
}

const optics = {
  borderColor: "#ffffff", borderAlpha: 0.38,
  dark: { tintColor: "#271c32", tint: 0.78, borderColor: "#fce1f5", borderAlpha: 0.35 },
};

export function SukiGlassCard({ children, className = "" }: { children: ReactNode; className?: string }) {
  const enabled = useContext(Effects);
  const classes = `suki-glass-card ${className}`;
  return enabled
    ? <GlassCard className={classes} tint={0.65} blur={2} optics={optics}>{children}</GlassCard>
    : <div className={classes}>{children}</div>;
}

type ActionProps = Pick<ComponentProps<"button">, "children" | "disabled" | "aria-label"> & { onClick?: () => void; icon?: ReactNode };

export function SukiGlassAction({ icon, children, ...props }: ActionProps) {
  const enabled = useSukiGlass();
  return enabled
    ? <GlassButton {...props} className="suki-glass-action" icon={icon} size="lg" iconPosition="end" material="tinted">{children}</GlassButton>
    : <button {...props} type="button" className="suki-glass-action suki-glass-action--fallback">{children}{icon}</button>;
}

export function useSukiGlass() {
  return useContext(Effects);
}

// Keep native form submission, refs and ARIA. Only the presentation is replaced.
export function SukiButton({ className = "", children, ...props }: ComponentProps<"button">) {
  const enabled = useSukiGlass() && !className.includes("btn-link") && !className.includes("btn-ghost");
  return (
    <button {...props} className={enabled ? `${className} suki-button` : className}
      data-glass-host={enabled ? "" : undefined}>
      {enabled && <GlassLayer material="tinted" pull={false} />}
      {children}
    </button>
  );
}
