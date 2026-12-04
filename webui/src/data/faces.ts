import table from "./faces.json";

export type Face = { id: number; name: string; mark?: string };

const MARKS: Record<number, string> = {
  0: "😲",
  1: "😒",
  2: "😍",
  4: "😏",
  5: "😢",
  6: "😊",
  8: "😴",
  9: "😭",
  11: "😡",
  12: "😜",
  13: "😁",
  14: "🙂",
  16: "😎",
  20: "🤭",
  21: "😊",
  22: "🙄",
  26: "😨",
  27: "😓",
  32: "❓",
  33: "🤫",
  37: "💀",
  39: "👋",
  49: "🤗",
  53: "🎂",
  54: "⚡",
  55: "💣",
  57: "⚽",
  59: "💩",
  60: "☕",
  63: "🌹",
  66: "❤",
  67: "💔",
  74: "☀",
  75: "🌙",
  76: "👍",
  77: "👎",
  78: "🤝",
  79: "✌",
  85: "😘",
  101: "😏",
  179: "🐶",
  182: "😂",
  192: "🧧",
  277: "🐶",
  319: "🫶",
};

/** Names typed after `/` that refer to the same face id as the table entry. */
export const FACE_ALIASES: Record<string, number> = {
  强: 76,
  弱: 77,
  亲亲: 109,
};

const POPULAR = [14, 13, 182, 179, 76, 66, 5, 9, 21, 4, 12, 20, 1, 22, 32, 39, 63, 192, 277, 319];

export const FACES: Face[] = table.map((face) => ({
  id: face.id,
  name: face.name,
  mark: MARKS[face.id],
}));

const byId = new Map(FACES.map((face) => [face.id, face]));
const popular = POPULAR.map((id) => byId.get(id)).filter((face): face is Face => face !== undefined);
const popularIds = new Set(popular.map((face) => face.id));

export const PICKER_FACES: Face[] = [...popular, ...FACES.filter((face) => !popularIds.has(face.id))];

export function faceById(id: unknown): Face | null {
  const number = typeof id === "number" ? id : typeof id === "string" && /^\d+$/.test(id) ? Number(id) : NaN;
  if (!Number.isInteger(number)) return null;
  return byId.get(number) ?? null;
}

export function faceLabel(id: unknown): string {
  const face = faceById(id);
  if (face) return `[${face.name}]`;
  if (typeof id === "number" && id >= 0 && id <= 100000) return `[表情 ${id}]`;
  if (typeof id === "string" && /^\d{1,6}$/.test(id)) return `[表情 ${id}]`;
  return "[表情]";
}

export function searchFaces(query: string): Face[] {
  const keyword = query.trim().toLowerCase();
  if (!keyword) return PICKER_FACES;
  return PICKER_FACES.filter((face) => {
    if (face.name.toLowerCase().includes(keyword)) return true;
    return Object.entries(FACE_ALIASES).some(([alias, id]) => id === face.id && alias.toLowerCase().includes(keyword));
  });
}

export function faceChipText(id: unknown): string {
  const label = faceLabel(id);
  return label.startsWith("[") && label.endsWith("]") ? label.slice(1, -1) : label;
}
