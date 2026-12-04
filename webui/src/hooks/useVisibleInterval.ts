import { useEffect, useRef } from "react";

/**
 * Polls while the tab is visible and refreshes once when the tab becomes
 * visible again, so a background tab does not accumulate requests.
 */
export function useVisibleInterval(callback: () => void, delayMs: number | null): void {
  const saved = useRef(callback);
  saved.current = callback;

  useEffect(() => {
    if (delayMs === null) return;
    const timer = window.setInterval(() => {
      if (!document.hidden) saved.current();
    }, delayMs);
    const onVisibility = () => {
      if (!document.hidden) saved.current();
    };
    document.addEventListener("visibilitychange", onVisibility);
    return () => {
      window.clearInterval(timer);
      document.removeEventListener("visibilitychange", onVisibility);
    };
  }, [delayMs]);
}
