import { SukiInput } from "../components/SukiControls";
import { SukiButton } from "../components/SukiGlass";
import { useMemo, useState } from "react";
import { MessageSquare, RefreshCw, Users } from "lucide-react";
import { api } from "../api/endpoints";
import { describeError } from "../api/client";
import type { Contact, ConversationTarget } from "../api/types";
import { Avatar } from "../components/Avatar";
import { EmptyState, ErrorState, SkeletonRows } from "../components/States";
import { Panel, Tag } from "../components/Ui";
import { useResource } from "../hooks/useResource";
import type { PageId } from "../app/nav";

const RENDER_LIMIT = 200;

function friendName(contact: Contact): string {
  return contact.remark || contact.nickname || (contact.user_id ? String(contact.user_id) : "未知好友");
}

function groupName(contact: Contact): string {
  return contact.group_name || (contact.group_id ? String(contact.group_id) : "未命名群聊");
}

export function ContactsPage({
  onNavigate,
  onOpenConversation,
}: {
  onNavigate: (page: PageId) => void;
  onOpenConversation: (target: ConversationTarget) => void;
}) {
  const contacts = useResource((signal) => api.contacts(signal), []);
  const [query, setQuery] = useState("");

  const friends = contacts.data?.friends ?? [];
  const groups = contacts.data?.groups ?? [];

  const keyword = query.trim().toLowerCase();
  const filteredFriends = useMemo(
    () =>
      friends.filter(
        (item) =>
          !keyword ||
          friendName(item).toLowerCase().includes(keyword) ||
          String(item.user_id ?? "").includes(keyword),
      ),
    [friends, keyword],
  );
  const filteredGroups = useMemo(
    () =>
      groups.filter(
        (item) =>
          !keyword ||
          groupName(item).toLowerCase().includes(keyword) ||
          String(item.group_id ?? "").includes(keyword),
      ),
    [groups, keyword],
  );

  return (
    <>
      <Panel
        title="联系人"
        actions={
          <SukiButton type="button" className="btn btn-secondary btn-sm" onClick={contacts.reload} disabled={contacts.loading}>
            <RefreshCw size={14} aria-hidden="true" />
            刷新
          </SukiButton>
        }
      >
        <div className="form-grid">
          <label className="field span-2">
            <span className="field-label">搜索</span>
            <SukiInput
              type="search"
              value={query}
              onChange={(event) => setQuery(event.target.value)}
              placeholder="按名称或号码过滤已加载的联系人"
            />
          </label>
        </div>
      </Panel>

      {contacts.loading && !contacts.data ? (
        <Panel title="正在读取联系人">
          <SkeletonRows rows={6} />
        </Panel>
      ) : contacts.error ? (
        <Panel title="联系人">
          <ErrorState message={describeError(contacts.error)} onRetry={contacts.reload} />
        </Panel>
      ) : (
        <div className="contacts-columns">
          <Panel
            title={`好友（${filteredFriends.length}）`}
            description={friends.length > RENDER_LIMIT ? `仅显示前 ${RENDER_LIMIT} 位` : undefined}
            bodyClassName="tight"
          >
            {filteredFriends.length === 0 ? (
              <EmptyState
                icon={<Users size={22} />}
                title={keyword ? "没有匹配的好友" : "没有读取到好友"}
                description={keyword ? "换一个关键词试试。" : "QQ 未在线或接口失败时列表为空。"}
              />
            ) : (
              <ul>
                {filteredFriends.slice(0, RENDER_LIMIT).map((item) => {
                  const peer = String(item.user_id ?? "");
                  const name = friendName(item);
                  return (
                    <li className="contact-row" key={peer}>
                      <Avatar kind="user" id={peer} label={name} />
                      <span className="list-row-main">
                        <span className="list-row-title">{name}</span>
                        <span className="list-row-sub">
                          QQ {peer}
                          {item.nickname && item.remark ? ` · ${item.nickname}` : ""}
                        </span>
                      </span>
                      <SukiButton
                        type="button"
                        className="btn btn-secondary btn-sm"
                        onClick={() => onOpenConversation({ kind: "private", peer, name })}
                      >
                        <MessageSquare size={14} aria-hidden="true" />
                        发消息
                      </SukiButton>
                    </li>
                  );
                })}
              </ul>
            )}
          </Panel>

          <Panel
            title={`群聊（${filteredGroups.length}）`}
            description={groups.length > RENDER_LIMIT ? `仅显示前 ${RENDER_LIMIT} 个` : undefined}
            bodyClassName="tight"
          >
            {filteredGroups.length === 0 ? (
              <EmptyState
                icon={<Users size={22} />}
                title={keyword ? "没有匹配的群聊" : "没有读取到群聊"}
                description={keyword ? "换一个关键词试试。" : "QQ 未在线或接口失败时列表为空。"}
              />
            ) : (
              <ul>
                {filteredGroups.slice(0, RENDER_LIMIT).map((item) => {
                  const peer = String(item.group_id ?? "");
                  const name = groupName(item);
                  return (
                    <li className="contact-row" key={peer}>
                      <Avatar kind="group" id={peer} label={name} />
                      <span className="list-row-main">
                        <span className="list-row-title">{name}</span>
                        <span className="list-row-sub">
                          群 {peer}
                          {typeof item.member_count === "number" ? ` · ${item.member_count} 人` : ""}
                        </span>
                      </span>
                      <SukiButton
                        type="button"
                        className="btn btn-secondary btn-sm"
                        onClick={() => onOpenConversation({ kind: "group", peer, name })}
                      >
                        <MessageSquare size={14} aria-hidden="true" />
                        发消息
                      </SukiButton>
                    </li>
                  );
                })}
              </ul>
            )}
          </Panel>
        </div>
      )}

      <Panel title="说明">
        <div className="inline-actions">
          <Tag>本服务可见的数据</Tag>
          <SukiButton type="button" className="btn btn-link" onClick={() => onNavigate("messages")}>
            前往消息中心
          </SukiButton>
        </div>
      </Panel>
    </>
  );
}
