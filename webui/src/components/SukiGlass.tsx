import { createContext, useContext, type ComponentProps, type ReactNode } from "react";
import { useMediaQuery } from "../hooks/useMediaQuery";
import { GlassButton } from "./liquid-glass/glass-button";
import { GlassCard } from "./liquid-glass/glass-card";

const Effects = createContext(false);

export function SukiGlassProvider({ reduced, children }: { reduced: boolean; children: ReactNode }) {
  const reduceMotion = useMediaQuery("(prefers-reduced-motion: reduce)");
  const reduceTransparency = useMediaQuery("(prefers-reduced-transparency: reduce)");
  const forcedColors = useMediaQuery("(forced-colors: active)");
  return <Effects.Provider value={!reduced && !reduceMotion && !reduceTransparency && !forcedColors}>{children}</Effects.Provider>;
}

const optics = {
  tintColor: "#fff3fb", borderColor: "#ffffff", borderAlpha: 0.65,
  dark: { tintColor: "#2a1839", borderColor: "#f4c8e9", borderAlpha: 0.48 },
};

export function SukiGlassCard({ children, className = "" }: { children: ReactNode; className?: string }) {
  const enabled = useContext(Effects);
  const classes = `suki-glass-card ${className}`;
  return enabled
    ? <GlassCard className={classes} tint={0.68} blur={3} optics={optics}>{children}</GlassCard>
    : <div className={classes}>{children}</div>;
}

type ActionProps = Pick<ComponentProps<"button">, "children" | "disabled" | "aria-label"> & { onClick?: () => void; icon?: ReactNode; variant?: "accent" | "plain" };

export function SukiGlassAction({ icon, children, variant = "accent", ...props }: ActionProps) {
  const enabled = useContext(Effects);
  const className = `suki-glass-action suki-glass-action--${variant}`;
  return enabled
    ? <GlassButton {...props} className={className} icon={icon} iconPosition="start" material="tinted" pull={false}>{children}</GlassButton>
    : <button {...props} type="button" className={className}>{icon}{children}</button>;
}
