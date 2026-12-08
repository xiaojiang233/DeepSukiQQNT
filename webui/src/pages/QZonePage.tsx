import { SukiTabs, SukiTextarea, SukiFileButton } from "../components/SukiControls";
import { SukiButton, SukiSurface, SukiCapsule } from "../components/SukiGlass";
import { useCallback, useEffect, useRef, useState } from "react";
import { ImagePlus, MessageCircle, RefreshCw, Trash2, X } from "lucide-react";
import { api, zoneThumbnailPath } from "../api/endpoints";
import { describeError, isAbort, toApiError, type ApiError } from "../api/client";
import type { ZoneFeed, ZonePost } from "../api/types";
import { Avatar } from "../components/Avatar";
import { EmptyState, ErrorState, SkeletonRows } from "../components/States";
import { Banner } from "../components/Ui";
import { ConfirmDialog } from "../components/Modal";
import { useToast } from "../components/Toast";
import { useStatus } from "../app/StatusContext";
import { formatBytes, formatRelative, truncate } from "../utils/format";
import { MAX_IMAGE_BYTES, MAX_ZONE_IMAGES, readImage, validateImageFile, type LocalImage } from "../utils/images";

const VISIBILITY_OPTIONS: { value: string; label: string }[] = [
  { value: "public", label: "公开" },
  { value: "friends", label: "好友" },
  { value: "private", label: "私密" },
];

const visibilityLabel = (value: string) =>
  VISIBILITY_OPTIONS.find((option) => option.value === value)?.label ?? value;

function FeedPhotos({ images }: { images: string[] }) {
  const count = images.length;
  const layout = count === 1 ? "1" : count === 2 || count === 4 ? String(count) : "3";
  return (
    <div className="zone-photos" data-count={layout}>
      {images.map((handle) => (
        <FeedPhoto key={handle} handle={handle} />
      ))}
    </div>
  );
}

function FeedPhoto({ handle }: { handle: string }) {
  const [failed, setFailed] = useState(false);
  if (failed) return <div className="zone-photo-fallback">图片不可用</div>;
  return (
    <img src={zoneThumbnailPath(handle)} alt="" loading="lazy" onError={() => setFailed(true)} />
  );
}

export function QZonePage() {
  const { status } = useStatus();
  const toast = useToast();
  const offline = status?.qq === "offline";
  const accountId = status?.account?.user_id ? String(status.account.user_id) : "";
  const accountName = status?.account?.nickname || "我";

  const [text, setText] = useState("");
  const [images, setImages] = useState<LocalImage[]>([]);
  const [visibility, setVisibility] = useState("public");
  const [publishConfirm, setPublishConfirm] = useState(false);
  const [publishBusy, setPublishBusy] = useState(false);

  const [items, setItems] = useState<ZonePost[]>([]);
  const [nextPos, setNextPos] = useState(0);
  const [hasMore, setHasMore] = useState(false);
  const [feedError, setFeedError] = useState<ApiError | null>(null);
  const [feedLoading, setFeedLoading] = useState(true);
  const [loadingMore, setLoadingMore] = useState(false);
  const feedToken = useRef(0);
  const feedAbort = useRef<AbortController | null>(null);

  const [openComment, setOpenComment] = useState<string | null>(null);
  const [commentText, setCommentText] = useState("");
  const [commentTarget, setCommentTarget] = useState<ZonePost | null>(null);
  const [deleteTarget, setDeleteTarget] = useState<ZonePost | null>(null);
  const [postBusy, setPostBusy] = useState(false);

  const totalImageBytes = images.reduce((sum, item) => sum + item.size, 0);

  const loadFeed = useCallback(async (pos: number, replace: boolean) => {
    const token = feedToken.current + 1;
    feedToken.current = token;
    feedAbort.current?.abort();
    const controller = new AbortController();
    feedAbort.current = controller;
    if (replace) setFeedLoading(true);
    else setLoadingMore(true);
    try {
      const page: ZoneFeed = await api.feeds(pos, controller.signal);
      if (feedToken.current !== token) return;
      setItems((current) => {
        const merged = replace ? page.items : [...current, ...page.items];
        const seen = new Set<string>();
        return merged.filter((item) => {
          if (seen.has(item.tid)) return false;
          seen.add(item.tid);
          return true;
        });
      });
      setNextPos(page.next_pos);
      setHasMore(page.has_more);
      setFeedError(null);
    } catch (caught) {
      if (feedToken.current !== token || isAbort(caught)) return;
      if (replace) setFeedError(toApiError(caught));
      else toast({ tone: "danger", title: "没有加载到更多说说", detail: describeError(caught) });
    } finally {
      if (feedToken.current === token) {
        setFeedLoading(false);
        setLoadingMore(false);
      }
    }
  }, [toast]);

  useEffect(() => {
    void loadFeed(0, true);
    return () => feedAbort.current?.abort();
  }, [loadFeed]);

  const addImages = async (files: FileList | null) => {
    if (!files || files.length === 0) return;
    const next = [...images];
    for (const file of Array.from(files)) {
      if (next.length >= MAX_ZONE_IMAGES) {
        toast({ tone: "warn", title: `最多选择 ${MAX_ZONE_IMAGES} 张图片` });
        break;
      }
      const problem = validateImageFile(file);
      if (problem) {
        toast({ tone: "danger", title: `无法添加 ${file.name}`, detail: problem });
        continue;
      }
      const size = next.reduce((sum, item) => sum + item.size, 0) + file.size;
      if (size > MAX_IMAGE_BYTES) {
        toast({ tone: "danger", title: "图片总大小超过 4 MB", detail: "请减少图片或压缩后重试。" });
        break;
      }
      try {
        next.push(await readImage(file));
      } catch (caught) {
        toast({ tone: "danger", title: `读取 ${file.name} 失败`, detail: describeError(caught) });
      }
    }
    setImages(next);
  };

  const publish = async () => {
    setPublishBusy(true);
    try {
      await api.publish({
        text,
        images: images.map((item) => item.base64),
        visibility,
      });
      setText("");
      setImages([]);
      toast({ tone: "ok", title: "说说已发表" });
      void loadFeed(0, true);
    } catch (caught) {
      toast({ tone: "danger", title: "发表失败", detail: describeError(caught) });
    } finally {
      setPublishBusy(false);
      setPublishConfirm(false);
    }
  };

  const sendComment = async () => {
    if (!commentTarget) return;
    setPostBusy(true);
    try {
      await api.zoneAction("comment", {
        tid: commentTarget.tid,
        content: commentText,
        ...(commentTarget.user_id ? { user_id: Number(commentTarget.user_id) } : {}),
      });
      setCommentText("");
      setOpenComment(null);
      setCommentTarget(null);
      toast({ tone: "ok", title: "评论已发表" });
      void loadFeed(0, true);
    } catch (caught) {
      toast({ tone: "danger", title: "评论失败", detail: describeError(caught) });
    } finally {
      setPostBusy(false);
    }
  };

  const removePost = async () => {
    if (!deleteTarget) return;
    setPostBusy(true);
    try {
      await api.zoneAction("delete_post", { tid: deleteTarget.tid });
      setItems((current) => current.filter((item) => item.tid !== deleteTarget.tid));
      setDeleteTarget(null);
      toast({ tone: "ok", title: "说说已删除" });
    } catch (caught) {
      toast({ tone: "danger", title: "删除失败", detail: describeError(caught) });
    } finally {
      setPostBusy(false);
    }
  };

  return (
    <>
      {offline && (
        <Banner tone="danger" title="QQ 会话未在线">
          空间操作需要在线会话，当前已禁用写入按钮。
        </Banner>
      )}

      <div className="zone">
        <SukiSurface className="panel zone-composer">
          <div className="zone-composer-main">
            <Avatar kind="user" id={accountId} label={accountName} size="lg" />
            <SukiTextarea
              value={text}
              maxLength={4000}
              placeholder="分享新鲜事…"
              aria-label="说说内容"
              disabled={offline || publishBusy}
              onChange={(event) => setText(event.target.value)}
            />
          </div>

          {images.length > 0 && (
            <div className="zone-picker">
              {images.map((item, index) => (
                <div className="zone-thumb" key={`${item.name}-${index}`}>
                  <img src={item.preview} alt={item.name} />
                  <SukiButton
                    type="button"
                    onClick={() => setImages((current) => current.filter((_, position) => position !== index))}
                    aria-label={`移除图片 ${item.name}`}
                  >
                    <X size={12} aria-hidden="true" />
                  </SukiButton>
                </div>
              ))}
            </div>
          )}

          <div className="zone-bar">
            <SukiFileButton className="btn btn-ghost btn-sm">
              <ImagePlus size={16} aria-hidden="true" />
              图片
              <input
                className="sr-only"
                type="file"
                multiple
                accept="image/png,image/jpeg,image/gif,image/webp"
                disabled={offline || images.length >= MAX_ZONE_IMAGES}
                onChange={(event) => {
                  void addImages(event.target.files);
                  event.target.value = "";
                }}
              />
            </SukiFileButton>
            <SukiTabs aria-label="可见范围" value={visibility} options={VISIBILITY_OPTIONS}
              disabled={offline || publishBusy} onValueChange={setVisibility} />
            <span className="zone-count">
              {text.length > 0 ? `${text.length}/4000` : images.length > 0 ? formatBytes(totalImageBytes) : ""}
            </span>
            <SukiButton
              type="button"
              className="btn btn-primary"
              disabled={offline || publishBusy || (!text.trim() && images.length === 0)}
              onClick={() => setPublishConfirm(true)}
            >
              {publishBusy && <span className="spinner" aria-hidden="true" />}
              发表
            </SukiButton>
          </div>
        </SukiSurface>

        <section className="zone-stream" aria-label="动态">
          <div className="zone-stream-head">
            <h2><SukiCapsule>动态</SukiCapsule></h2>
            <SukiButton
              type="button"
              className="btn btn-ghost btn-sm"
              onClick={() => void loadFeed(0, true)}
              disabled={feedLoading}
            >
              <RefreshCw size={14} aria-hidden="true" />
              刷新
            </SukiButton>
          </div>

          {feedLoading && items.length === 0 ? (
            <SukiSurface as="div" className="panel zone-post">
              <SkeletonRows rows={4} />
            </SukiSurface>
          ) : feedError && items.length === 0 ? (
            <SukiSurface as="div" className="panel zone-post">
              <ErrorState message={describeError(feedError)} onRetry={() => void loadFeed(0, true)} />
            </SukiSurface>
          ) : items.length === 0 ? (
            <SukiSurface as="div" className="panel zone-post">
              <EmptyState title="还没有说说" description="发表后会出现在这里。" />
            </SukiSurface>
          ) : (
            <ul className="zone-list">
              {items.map((post) => {
                const name = post.name || (post.user_id === accountId ? accountName : "好友");
                return (
                  <SukiSurface as="li" className="panel zone-post" key={post.tid}>
                    <header className="zone-post-head">
                      <Avatar kind="user" id={post.user_id} label={name} />
                      <div className="zone-post-who">
                        <strong>{name}</strong>
                        <span>
                          {post.time ? formatRelative(post.time) : "时间不明"}
                          {post.source ? ` · ${post.source}` : ""}
                        </span>
                      </div>
                    </header>
                    {post.content && <p className="zone-post-text">{post.content}</p>}
                    {post.images.length > 0 && <FeedPhotos images={post.images} />}
                    <div className="zone-actions">
                      <SukiButton
                        type="button"
                        className="btn btn-ghost btn-sm"
                        aria-expanded={openComment === post.tid}
                        onClick={() => {
                          setOpenComment((current) => (current === post.tid ? null : post.tid));
                          setCommentText("");
                        }}
                      >
                        <MessageCircle size={14} aria-hidden="true" />
                        评论{post.comments.length > 0 ? ` ${post.comments.length}` : ""}
                      </SukiButton>
                      <SukiButton
                        type="button"
                        className="btn btn-ghost btn-sm"
                        disabled={offline || postBusy}
                        onClick={() => setDeleteTarget(post)}
                      >
                        <Trash2 size={14} aria-hidden="true" />
                        删除
                      </SukiButton>
                    </div>
                    {(post.comments.length > 0 || openComment === post.tid) && (
                      <div className="zone-comments">
                        {post.comments.map((comment, index) => {
                          const commentName = comment.name || "好友";
                          return (
                            <div className="zone-comment" key={comment.id || `${post.tid}-${index}`}>
                              <Avatar kind="user" id={comment.user_id} label={commentName} size="sm" />
                              <p>
                                <strong>{commentName}</strong>
                                {comment.content}
                                {comment.time ? <time>{formatRelative(comment.time)}</time> : null}
                              </p>
                            </div>
                          );
                        })}
                        {openComment === post.tid && (
                          <form
                            className="zone-comment-form"
                            onSubmit={(event) => {
                              event.preventDefault();
                              if (!commentText.trim() || offline) return;
                              setCommentTarget(post);
                            }}
                          >
                            <SukiTextarea
                              value={commentText}
                              maxLength={4000}
                              placeholder="写评论…"
                              aria-label="评论内容"
                              disabled={offline || postBusy}
                              onChange={(event) => setCommentText(event.target.value)}
                            />
                            <SukiButton
                              type="submit"
                              className="btn btn-primary btn-sm"
                              disabled={offline || postBusy || !commentText.trim()}
                            >
                              发表
                            </SukiButton>
                          </form>
                        )}
                      </div>
                    )}
                  </SukiSurface>
                );
              })}
            </ul>
          )}

          {hasMore && items.length > 0 && (
            <SukiButton
              type="button"
              className="btn btn-secondary"
              disabled={loadingMore}
              onClick={() => void loadFeed(nextPos, false)}
            >
              {loadingMore && <span className="spinner" aria-hidden="true" />}
              更多说说
            </SukiButton>
          )}
        </section>
      </div>

      <ConfirmDialog
        open={publishConfirm}
        title="发表说说"
        description="发表后会出现在动态里。"
        confirmLabel="发表"
        busy={publishBusy}
        onConfirm={() => void publish()}
        onClose={() => setPublishConfirm(false)}
      >
        <dl className="kv-list">
          <div className="kv">
            <dt>可见范围</dt>
            <dd>{visibilityLabel(visibility)}</dd>
          </div>
          <div className="kv">
            <dt>图片</dt>
            <dd>
              {images.length} 张{images.length > 0 ? `（${formatBytes(totalImageBytes)}）` : ""}
            </dd>
          </div>
        </dl>
        <p className="muted">{text.trim() ? truncate(text, 200) : "（无文字，仅图片）"}</p>
      </ConfirmDialog>

      <ConfirmDialog
        open={commentTarget !== null}
        title="发表评论"
        confirmLabel="发表"
        busy={postBusy}
        onConfirm={() => void sendComment()}
        onClose={() => setCommentTarget(null)}
      >
        <p className="muted">{truncate(commentTarget?.content || "这条说说", 80)}</p>
        <p>{truncate(commentText, 200)}</p>
      </ConfirmDialog>

      <ConfirmDialog
        open={deleteTarget !== null}
        title="删除说说"
        description="删除后无法在这里恢复。"
        confirmLabel="删除"
        tone="danger"
        busy={postBusy}
        onConfirm={() => void removePost()}
        onClose={() => setDeleteTarget(null)}
      >
        <p className="muted">{truncate(deleteTarget?.content || "这条说说", 200)}</p>
      </ConfirmDialog>
    </>
  );
}
