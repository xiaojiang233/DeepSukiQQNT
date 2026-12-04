import { useEffect, useState } from "react";

type AvatarProps = {
  kind: "user" | "group";
  id?: string;
  label: string;
  size?: "sm" | "md" | "lg";
};

const PEER_PATTERN = /^\d{5,12}$/;

/**
 * Avatars are proxied by the WebUI backend and limited to peers this account has
 * already seen, so an unknown id simply falls back to the initial.
 */
export function Avatar({ kind, id, label, size = "md" }: AvatarProps) {
  const [failed, setFailed] = useState(false);
  useEffect(() => setFailed(false), [kind, id]);

  const text = (label || (kind === "group" ? "群" : "友")).trim().slice(0, 1) || "友";
  const className = size === "md" ? "avatar" : `avatar avatar-${size}`;

  if (!id || !PEER_PATTERN.test(id) || failed) {
    return (
      <div className={className} aria-hidden="true">
        {text}
      </div>
    );
  }
  return (
    <img
      className={className}
      src={`/api/avatars/${kind}/${id}`}
      alt=""
      loading="lazy"
      onError={() => setFailed(true)}
    />
  );
}
