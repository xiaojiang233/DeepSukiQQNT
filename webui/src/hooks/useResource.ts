import { useCallback, useEffect, useRef, useState } from "react";
import { ApiError, isAbort, toApiError } from "../api/client";

export type Resource<T> = {
  data: T | null;
  error: ApiError | null;
  loading: boolean;
  updatedAt: number | null;
  reload: () => void;
};

/**
 * Loads a value once per dependency change and exposes an explicit reload.
 * The loader is read through a ref so callers do not need to memoise it.
 */
export function useResource<T>(
  loader: (signal: AbortSignal) => Promise<T>,
  deps: React.DependencyList,
  enabled = true,
): Resource<T> {
  const [state, setState] = useState<{
    data: T | null;
    error: ApiError | null;
    loading: boolean;
    updatedAt: number | null;
  }>({ data: null, error: null, loading: enabled, updatedAt: null });
  const [token, setToken] = useState(0);
  const loaderRef = useRef(loader);
  loaderRef.current = loader;

  useEffect(() => {
    if (!enabled) {
      setState((current) => ({ ...current, loading: false }));
      return;
    }
    const controller = new AbortController();
    let active = true;
    setState((current) => ({ ...current, loading: true }));
    loaderRef
      .current(controller.signal)
      .then((data) => {
        if (active) setState({ data, error: null, loading: false, updatedAt: Date.now() });
      })
      .catch((error: unknown) => {
        if (!active || isAbort(error)) return;
        setState((current) => ({ ...current, error: toApiError(error), loading: false }));
      });
    return () => {
      active = false;
      controller.abort();
    };
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [...deps, token, enabled]);

  const reload = useCallback(() => setToken((value) => value + 1), []);
  return { ...state, reload };
}
