import { useEffect, useRef, useState } from "react";

/**
 * Persists a UI preference (theme, motion) without ever storing credentials.
 * Falls back to memory when storage is unavailable or blocked.
 */
export function usePreference<T extends string>(key: string, initial: T): [T, (value: T) => void] {
  const [value, setValue] = useState<T>(() => {
    try {
      const stored = window.localStorage.getItem(key);
      return (stored as T | null) ?? initial;
    } catch {
      return initial;
    }
  });
  const keyRef = useRef(key);
  keyRef.current = key;

  useEffect(() => {
    try {
      window.localStorage.setItem(keyRef.current, value);
    } catch {
      /* storage unavailable */
    }
  }, [value]);

  return [value, setValue];
}
