import { useState } from "react";
import { messageImagePath } from "../api/endpoints";
import type { Segment } from "../api/types";
import { faceById, faceChipText } from "../data/faces";
import { atLabel, readQuote, segmentText } from "../utils/format";

function AtSpan({ segment }: { segment: Segment }) {
  return <span className="msg-at">{atLabel(segment.data?.qq, segment.data?.name)}</span>;
}

function FaceSpan({ segment }: { segment: Segment }) {
  const face = faceById(segment.data?.id);
  const summary = segment.type === "mface" ? segment.data?.summary : undefined;
  const label =
    segment.type === "mface"
      ? typeof summary === "string" && summary.trim()
        ? summary.trim()
        : "商城表情"
      : (face?.name ?? faceChipText(segment.data?.id));
  return (
    <span className="msg-face" title={label}>
      {face?.mark && (
        <span className="face-mark" aria-hidden="true">
          {face.mark}
        </span>
      )}
      {label}
    </span>
  );
}

export function MessageBody({
  segments,
  messageId,
  onQuote,
  localImage,
}: {
  segments: Segment[];
  messageId?: number;
  onQuote?: (localId: number) => void;
  localImage?: string;
}) {
  const [failed, setFailed] = useState<Record<number, boolean>>({});
  const hasRich = segments.some((segment) => segment.type !== "image");
  const imagesOnly = !hasRich && (Boolean(localImage) || segments.some((segment) => segment.type === "image"));

  return (
    <div className={imagesOnly ? "msg-bubble image-only" : "msg-bubble"}>
      {segments.map((segment, index) => {
        if (segment.type === "image") {
          if (messageId === undefined) return null;
          return failed[index] ? (
            <div className="msg-image-fallback" key={index}>
              图片不可用：可能已过期、超过大小限制或来源不受支持。
            </div>
          ) : (
            <img
              key={index}
              className="msg-image"
              src={messageImagePath(messageId, index)}
              alt="图片消息"
              loading="lazy"
              onError={() => setFailed((current) => ({ ...current, [index]: true }))}
            />
          );
        }
        if (segment.type === "reply") {
          const quote = readQuote(segment);
          if (!quote) {
            return (
              <span className="msg-quote" key={index}>
                回复了一条消息
              </span>
            );
          }
          const body = (
            <>
              <span className="msg-quote-name">{quote.name || "原消息"}</span>
              <span className="msg-quote-text">{quote.text || "空消息"}</span>
            </>
          );
          if (quote.localId !== null && onQuote) {
            return (
              <button type="button" className="msg-quote" key={index} onClick={() => onQuote(quote.localId as number)}>
                {body}
              </button>
            );
          }
          return (
            <span className="msg-quote" key={index}>
              {body}
            </span>
          );
        }
        if (segment.type === "at") return <AtSpan segment={segment} key={index} />;
        if (segment.type === "face" || segment.type === "mface") return <FaceSpan segment={segment} key={index} />;
        return <span key={index}>{segmentText(segment)}</span>;
      })}
      {localImage && <img className="msg-image" src={localImage} alt="待发送的图片" />}
    </div>
  );
}
