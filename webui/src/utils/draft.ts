import { FACE_ALIASES, FACES } from "../data/faces";

export type DraftPart =
  | { type: "text"; text: string }
  | { type: "at"; qq: string; name: string }
  | { type: "face"; id: number };

export type MentionDraft = { qq: string; name: string };

const FACE_TOKENS = [
  ...FACES.map((face) => ({ name: face.name, id: face.id })),
  ...Object.entries(FACE_ALIASES).map(([name, id]) => ({ name, id })),
].sort((a, b) => b.name.length - a.name.length || a.id - b.id);

function isBoundary(char: string | undefined): boolean {
  return char === undefined || /[\s,，。！？、；;]/.test(char);
}

/** Split `/微笑` tokens into face parts. A slash must start the text or follow whitespace. */
export function splitFaceText(text: string): DraftPart[] {
  const parts: DraftPart[] = [];
  let buffer = "";
  let index = 0;
  while (index < text.length) {
    const atSlash = text[index] === "/" && (index === 0 || /\s/.test(text[index - 1]));
    if (atSlash) {
      const rest = text.slice(index + 1);
      const found = FACE_TOKENS.find((face) => rest.startsWith(face.name) && isBoundary(rest[face.name.length]));
      if (found) {
        if (buffer) parts.push({ type: "text", text: buffer });
        buffer = "";
        parts.push({ type: "face", id: found.id });
        index += 1 + found.name.length;
        if (text[index] === " ") index += 1;
        continue;
      }
    }
    buffer += text[index];
    index += 1;
  }
  if (buffer) parts.push({ type: "text", text: buffer });
  return parts;
}

export function buildParts(text: string, mentions: MentionDraft[]): DraftPart[] {
  const parts: DraftPart[] = mentions.map((mention) => ({ type: "at", qq: mention.qq, name: mention.name }));
  for (const part of splitFaceText(text)) {
    if (part.type === "text" && part.text.length === 0) continue;
    parts.push(part);
  }
  return parts;
}

export function hasDraftContent(parts: DraftPart[]): boolean {
  return parts.some((part) => part.type !== "text" || part.text.trim().length > 0);
}

export function faceToken(text: string, cursor: number): { start: number; query: string } | null {
  const match = /(^|\s)\/([^\s/]*)$/.exec(text.slice(0, cursor));
  if (!match) return null;
  const query = match[2];
  if ([...query].length > 12) return null;
  return { start: cursor - query.length - 1, query };
}

export function insertFaceToken(
  text: string,
  start: number,
  end: number,
  name: string,
): { text: string; cursor: number } {
  let prefix = text.slice(0, start);
  if (prefix && !/\s$/.test(prefix)) prefix += " ";
  const token = `/${name} `;
  return { text: prefix + token + text.slice(end), cursor: prefix.length + token.length };
}
