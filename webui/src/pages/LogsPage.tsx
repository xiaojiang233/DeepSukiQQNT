import { useMemo, useState } from "react";
import { RefreshCw } from "lucide-react";
import { api } from "../api/endpoints";
import { describeError } from "../api/client";
import type { LogEntry } from "../api/types";
import { EmptyState, ErrorState, SkeletonRows } from "../components/States";
import { Panel, Tag } from "../components/Ui";
import { useResource } from "../hooks/useResource";
import { useVisibleInterval } from "../hooks/useVisibleInterval";
import { formatClock } from "../utils/format";

const POLL_MS = 10_000;

export function LogsPage() {
  const logs = useResource((signal) => api.logs(signal), []);
  const [level, setLevel] = useState("all");
  const [source, setSource] = useState("all");
  const [keyword, setKeyword] = useState("");
  const [autoRefresh, setAutoRefresh] = useState(true);

  useVisibleInterval(() => {
    if (autoRefresh) logs.reload();
  }, POLL_MS);

  const items = logs.data?.items ?? [];

  const levels = useMemo(() => [...new Set(items.map((item) => item.level))].sort(), [items]);
  const sources = useMemo(() => [...new Set(items.map((item) => item.source))].sort(), [items]);

  const filtered = useMemo(() => {
    const needle = keyword.trim().toLowerCase();
    return items.filter((item: LogEntry) => {
      if (level !== "all" && item.level !== level) return false;
      if (source !== "all" && item.source !== source) return false;
      if (needle && !item.message.toLowerCase().includes(needle) && !item.source.toLowerCase().includes(needle))
        return false;
      return true;
    });
  }, [items, level, source, keyword]);

  return (
    <>
      <Panel
        title="运行日志"
        description={`共 ${items.length} 条，显示 ${filtered.length} 条`}
        actions={
          <button type="button" className="btn btn-secondary btn-sm" onClick={logs.reload} disabled={logs.loading}>
            <RefreshCw size={14} aria-hidden="true" />
            刷新
          </button>
        }
      >
        <div className="log-filters">
          <label className="field">
            <span className="field-label">级别</span>
            <select value={level} onChange={(event) => setLevel(event.target.value)}>
              <option value="all">全部</option>
              {levels.map((item) => (
                <option key={item} value={item}>
                  {item}
                </option>
              ))}
            </select>
          </label>
          <label className="field">
            <span className="field-label">来源</span>
            <select value={source} onChange={(event) => setSource(event.target.value)}>
              <option value="all">全部</option>
              {sources.map((item) => (
                <option key={item} value={item}>
                  {item}
                </option>
              ))}
            </select>
          </label>
          <label className="field">
            <span className="field-label">关键词</span>
            <input
              type="search"
              value={keyword}
              onChange={(event) => setKeyword(event.target.value)}
              placeholder="过滤已加载的日志"
            />
          </label>
          <label className="check">
            <input
              type="checkbox"
              checked={autoRefresh}
              onChange={(event) => setAutoRefresh(event.target.checked)}
            />
            <span>自动刷新（10 秒）</span>
          </label>
        </div>
      </Panel>

      {logs.loading && !logs.data ? (
        <Panel title="日志">
          <SkeletonRows rows={8} height="1.75rem" />
        </Panel>
      ) : logs.error ? (
        <Panel title="日志">
          <ErrorState message={describeError(logs.error)} onRetry={logs.reload} />
        </Panel>
      ) : filtered.length === 0 ? (
        <Panel title="日志">
          <EmptyState
            title={items.length === 0 ? "暂无事件" : "没有匹配的日志"}
            description={items.length === 0 ? "服务产生事件后会显示在这里。" : "调整级别、来源或关键词后再试。"}
          />
        </Panel>
      ) : (
        <div className="log-list" role="log" aria-label="运行日志">
          {filtered.map((item, index) => (
            <div className="log-row" key={`${item.time}-${item.source}-${index}`}>
              <span className="log-time">{formatClock(item.time * 1000)}</span>
              <span>
                <Tag>{item.level}</Tag>
              </span>
              <span className="log-source">{item.source}</span>
              <span className="log-message">{item.message}</span>
            </div>
          ))}
        </div>
      )}
    </>
  );
}
