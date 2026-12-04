import { createContext, useContext, useMemo, type ReactNode } from "react";
import { api } from "../api/endpoints";
import type { ApiError } from "../api/client";
import type { Status } from "../api/types";
import { useResource } from "../hooks/useResource";
import { useVisibleInterval } from "../hooks/useVisibleInterval";

export const STATUS_POLL_MS = 10_000;

type StatusValue = {
  status: Status | null;
  error: ApiError | null;
  loading: boolean;
  updatedAt: number | null;
  reload: () => void;
};

const StatusContext = createContext<StatusValue | null>(null);

/** One polled /api/status shared by every page, so the shell and pages agree. */
export function StatusProvider({ children }: { children: ReactNode }) {
  const resource = useResource<Status>((signal) => api.status(signal), []);
  useVisibleInterval(resource.reload, STATUS_POLL_MS);
  const value = useMemo<StatusValue>(
    () => ({
      status: resource.data,
      error: resource.error,
      loading: resource.loading,
      updatedAt: resource.updatedAt,
      reload: resource.reload,
    }),
    [resource.data, resource.error, resource.loading, resource.updatedAt, resource.reload],
  );
  return <StatusContext.Provider value={value}>{children}</StatusContext.Provider>;
}

export function useStatus(): StatusValue {
  const context = useContext(StatusContext);
  if (!context) throw new Error("useStatus must be used inside StatusProvider");
  return context;
}
