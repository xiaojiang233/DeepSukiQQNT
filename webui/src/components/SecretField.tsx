import { SukiInput } from "./SukiControls";
import { SukiButton } from "./SukiGlass";
import { useId, useState } from "react";
import { Eye, EyeOff } from "lucide-react";

/**
 * `undefined` keeps the stored secret, `""` clears it and any other string replaces it.
 * The stored value is never sent to the browser, so it can never be echoed back.
 */
export function SecretField({
  label,
  hint,
  isSet,
  value,
  onChange,
}: {
  label: string;
  hint?: string;
  isSet: boolean;
  value: string | undefined;
  onChange: (next: string | undefined) => void;
}) {
  const id = useId();
  const [visible, setVisible] = useState(false);
  const replacing = typeof value === "string" && value.length > 0;
  const clearing = value === "";

  let state = "未设置";
  if (replacing) state = "保存后将替换为新值";
  else if (clearing) state = isSet ? "保存后将清除已有值" : "未设置";

  return (
    <div className="field secret-field" data-glass-skip="">
      <label className="field-label" htmlFor={id}>
        {label}
      </label>
      <div className="inline-actions">
        <SukiInput
          id={id}
          type={visible ? "text" : "password"}
          autoComplete="new-password"
          spellCheck={false}
          value={value ?? ""}
          placeholder={isSet ? "留空表示保留原值" : "留空表示不设置"}
          onChange={(event) => onChange(event.target.value === "" ? undefined : event.target.value)}
        />
        <SukiButton
          type="button"
          className="btn btn-ghost btn-icon"
          onClick={() => setVisible((current) => !current)}
          aria-label={visible ? "隐藏输入内容" : "显示输入内容"}
        >
          {visible ? <EyeOff size={16} aria-hidden="true" /> : <Eye size={16} aria-hidden="true" />}
        </SukiButton>
      </div>
      {(replacing || clearing || !isSet) && (
        <div className="secret-state">
          <span>{state}</span>
          {(clearing || replacing) && (
            <SukiButton type="button" className="btn btn-link" onClick={() => onChange(undefined)}>
              {isSet ? "恢复为保留原值" : "恢复为未设置"}
            </SukiButton>
          )}
        </div>
      )}
      {hint && <span className="field-hint">{hint}</span>}
    </div>
  );
}
