import { useId, type ComponentProps } from "react";
import { useSukiGlass } from "./SukiGlass";
import { GlassTabs, type GlassTabsProps } from "./liquid-glass/glass-tabs";
import { GlassSelect, type GlassSelectProps } from "./liquid-glass/glass-select";
import { Switch, type SwitchProps } from "./liquid-glass/controls/Switch";
import { Checkbox, type CheckboxProps } from "./liquid-glass/controls/Checkbox";
import { GlassInput } from "./liquid-glass/glass-input";

export function SukiTabs<T extends string>({ disabled, ...props }: GlassTabsProps<T> & { disabled?: boolean }) {
  const glass = useSukiGlass();
  return glass && !disabled ? <GlassTabs {...props} className={`suki-tabs ${props.className ?? ""}`} highlightClassName="bg-[#fce5f2] dark:bg-[#5d395b]" /> : (
    <div className={`segmented ${props.className ?? ""}`} role="group" aria-label={props["aria-label"]}>
      {props.options.map((o) => <button key={o.value} type="button" disabled={disabled} aria-pressed={o.value === props.value}
        onClick={() => props.onValueChange(o.value)}>{o.label}</button>)}
    </div>
  );
}

export function SukiSelect({ label, options, value, onValueChange }: GlassSelectProps) {
  const glass = useSukiGlass();
  const id = useId();
  return glass ? <GlassSelect className="suki-select" label={label} options={options} value={value}
    tempo="quick" onValueChange={onValueChange} /> : (
    <div className="field">
      <label className="field-label" htmlFor={id}>{label}</label>
      <select id={id} value={value ?? ""} onChange={e => onValueChange?.(e.target.value)}>
        {options.map(o => <option key={o.value} value={o.value} disabled={o.disabled}>{o.label}</option>)}
      </select>
    </div>
  );
}

export function SukiSwitch({ label, checked, onChange, disabled, theme }: SwitchProps) {
  const glass = useSukiGlass();
  return glass ? <Switch label={label} checked={checked} onChange={onChange} disabled={disabled}
    theme={theme} labelSide="left" color="#a94481" /> : (
    <label className="check suki-native-switch">
      <span>{label}</span><input type="checkbox" role="switch" checked={checked} disabled={disabled}
        onChange={e => onChange?.(e.target.checked)} />
    </label>
  );
}

export function SukiCheckbox({ label, description, checked, onChange, disabled, theme }: CheckboxProps) {
  const glass = useSukiGlass();
  return glass ? <Checkbox label={label} description={description} checked={checked} onChange={onChange}
    disabled={disabled} theme={theme} color="#a94481" /> : (
    <label className="check">
      <input type="checkbox" checked={checked} disabled={disabled} onChange={e => onChange?.(e.target.checked)} />
      <span>{label}{description && <span className="field-hint">{description}</span>}</span>
    </label>
  );
}

export function SukiInput({ className, ...props }: Omit<ComponentProps<"input">, "size" | "value" | "defaultValue"> & { value?: string; defaultValue?: string }) {
  const glass = useSukiGlass();
  return glass ? <GlassInput {...props} inputClassName={className} className="suki-input" clearable={false} material="tinted" />
    : <input {...props} className={className} />;
}
