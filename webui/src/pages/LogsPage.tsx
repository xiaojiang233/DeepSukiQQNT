import { SukiSelect, SukiInput, SukiSwitch } from "../components/SukiControls";
import { SukiButton } from "../components/SukiGlass";
import { useMemo, useState } from "react";
import { RefreshCw } from "lucide-react";
import { api } from "../api/endpoints";
import { describeError } from "../api/client";
import type { LogEntry } from "../api/types";
import { EmptyState, ErrorState, SkeletonRows } from "../components/States";
import { Panel, Tag } from "../components/Ui";
import { useResource } from "../hooks/useResource";
import { useVisibleInterval } from "../hooks/useVisibleInterval";
import { formatClock, formatDateTime } from "../utils/format";

const POLL_MS = 10_000;

export function LogsPage() {
  const logs = useResource((signal) => api.logs(signal), []);
  const [level, setLevel] = useState("all");
  const [source, setSource] = useState("all");
  const [category, setCategory] = useState("all");
  const [keyword, setKeyword] = useState("");
  const [autoRefresh, setAutoRefresh] = useState(true);

  useVisibleInterval(() => {
    if (autoRefresh) logs.reload();
  }, POLL_MS);

  const items = logs.data?.items ?? [];

  const levels = useMemo(() => [...new Set(items.map((item) => item.level))].sort(), [items]);
  const sources = useMemo(() => [...new Set(items.map((item) => item.source))].sort(), [items]);
  const categories = useMemo(() => [...new Set(items.map((item) => item.category || "other"))].sort(), [items]);

  const filtered = useMemo(() => {
    const needle = keyword.trim().toLowerCase();
    return items.filter((item: LogEntry) => {
      if (level !== "all" && item.level !== level) return false;
      if (source !== "all" && item.source !== source) return false;
      if (category !== "all" && (item.category || "other") !== category) return false;
      if (needle && !item.message.toLowerCase().includes(needle) && !item.source.toLowerCase().includes(needle) && !(item.category ?? "").toLowerCase().includes(needle))
        return false;
      return true;
    });
  }, [items, level, source, category, keyword]);

  return (
    <>
      <Panel
        title="运行日志"
        description={`共 ${items.length} 条，显示 ${filtered.length} 条；日志保存在内存中，服务重启后清空`}
        actions={
          <SukiButton type="button" className="btn btn-secondary btn-sm" onClick={logs.reload} disabled={logs.loading}>
            <RefreshCw size={14} aria-hidden="true" />
            刷新
          </SukiButton>
        }
      >
        {logs.data && !logs.data.qqnt_available && <p className="log-unavailable" role="status">QQNT 管理日志暂不可用，当前仅显示 WebUI 事件。</p>}
        {!!logs.data?.qqnt_dropped && <p className="log-unavailable" role="status">QQNT 的历史缓冲已满，已移除 {logs.data.qqnt_dropped} 条较早事件。</p>}
        <div className="log-filters">
          <SukiSelect label="级别" value={level}
            options={[{ value: "all", label: "全部" }, ...levels.map(value => ({value, label:value}))]}
            onValueChange={value => { if (value) setLevel(value); }} />
          <SukiSelect label="来源" value={source}
            options={[{ value: "all", label: "全部" }, ...sources.map(value => ({value, label:value}))]}
            onValueChange={value => { if (value) setSource(value); }} />
          <SukiSelect label="类别" value={category}
            options={[{ value: "all", label: "全部" }, ...categories.map(value => ({
              value, label: ({session:"会话", security:"安全通道", signing:"签名服务", service:"服务", other:"未分类"} as Record<string,string>)[value] ?? value,
            }))]} onValueChange={value => { if (value) setCategory(value); }} />
          <label className="field">
            <span className="field-label">关键词</span>
            <SukiInput type="search" value={keyword} onChange={event => setKeyword(event.target.value)} placeholder="过滤已加载的日志" />
          </label>
          <SukiSwitch label="自动刷新（10 秒）" checked={autoRefresh} onChange={setAutoRefresh} />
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
              <span className="log-time">{formatDateTime(item.time).slice(0, 10)} {formatClock(item.time * 1000)}</span>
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
