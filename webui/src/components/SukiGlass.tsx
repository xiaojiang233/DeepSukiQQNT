import { createContext, useContext, useEffect, useState, type ComponentProps, type HTMLAttributes, type ReactNode } from "react";
import { useMediaQuery } from "../hooks/useMediaQuery";
import { GlassCard } from "./liquid-glass/glass-card";
import { getGlassEngine } from "./liquid-glass/engine";
import { GlassLayer, type GlassOptics } from "./liquid-glass/glass-layer";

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
  borderColor: "#ffffff", borderWidth: 0.7, borderAlpha: 0.2,
  refraction: 0.18, bendDepth: 0.28, bendCurve: 10,
  bevel: 0.14, rim: 0.16, inner: 0.08, reflection: 0.12, caustic: 0, mirror: 0.2,
  light: 0, cursorLight: false, shadow: 0,
  dark: { tintColor: "#271c32", tint: 0.78, borderColor: "#d9c6dc", borderAlpha: 0.12 },
};

export function SukiGlassCard({ children, className = "" }: { children: ReactNode; className?: string }) {
  const enabled = useContext(Effects);
  const classes = `suki-glass-card ${className}`;
  return enabled
    ? <GlassCard className={classes} tint={0.65} blur={2} optics={optics}>{children}</GlassCard>
    : <div className={classes}>{children}</div>;
}

export function useSukiGlass() {
  return useContext(Effects);
}

// Keep native form submission, refs and ARIA. Only the presentation is replaced.
export function SukiButton({ className = "", children, ...props }: ComponentProps<"button">) {
  const enabled = useSukiGlass();
  return (
    <button {...props} className={`${className} suki-button`}
      data-glass-host={enabled ? "" : undefined}>
      {enabled && <GlassLayer material="tinted" pull={false} />}
      {children}
    </button>
  );
}

// Still glass for read-only labels and content; only controls swell when pressed.
const quietOptics: GlassOptics = {
  borderColor: "#fff5fd", borderWidth: 0.9, borderAlpha: 0.53,
  refraction: 0.42, dispersion: 0, shadow: 0, cursorLight: false,
  dark: { tint: 0.87, borderColor: "#e6b4e5", borderAlpha: 0.35 },
};

export const panelOptics: GlassOptics = {
  borderColor: "#fff5fd", borderWidth: 0.7, borderAlpha: 0.22,
  refraction: 0.18, dispersion: 0, shadow: 0, cursorLight: false,
  bendMode: "radial", bendCurve: 10, bendDepth: 0.28,
  bevel: 0.14, rim: 0.16, inner: 0.08, reflection: 0.12, caustic: 0, mirror: 0.2,
  dark: { tint: 0.87, borderColor: "#d9c6dc", borderAlpha: 0.12 },
};

export function SukiSurface({
  as: Element = "section", className = "", children, ...props
}: HTMLAttributes<HTMLElement> & { as?: "section" | "div" | "li" | "aside" }) {
  const enabled = useSukiGlass();
  return (
    <Element {...props} className={`suki-surface ${className}`} data-glass-host={enabled ? "" : undefined}>
      {enabled && <GlassLayer tint={0.86} blur={4} optics={panelOptics} swell={false} />}
      {children}
    </Element>
  );
}

export function SukiCapsule({ children, principal = false }: { children: ReactNode; principal?: boolean }) {
  const enabled = useSukiGlass();
  return (
    <span className={principal ? "title-capsule title-capsule--principal" : "title-capsule"}
      data-glass-host={enabled ? "" : undefined}>
      {enabled && <GlassLayer tint={0.85} blur={3} optics={quietOptics} swell={false} />}
      {children}
    </span>
  );
}
