export const MAX_IMAGE_BYTES = 4 * 1024 * 1024;
export const MAX_ZONE_IMAGES = 9;
export const ALLOWED_IMAGE_TYPES = ["image/png", "image/jpeg", "image/gif", "image/webp"];

export type LocalImage = { name: string; base64: string; preview: string; size: number };

export function validateImageFile(file: File): string | null {
  if (!ALLOWED_IMAGE_TYPES.includes(file.type)) return "只支持 PNG、JPEG、GIF 或 WebP 图片";
  if (file.size > MAX_IMAGE_BYTES) return "单张图片不能超过 4 MB";
  return null;
}

export function readImage(file: File): Promise<LocalImage> {
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onload = () => {
      const preview = String(reader.result ?? "");
      const separator = preview.indexOf(",");
      if (separator < 0) {
        reject(new Error("读取图片失败"));
        return;
      }
      resolve({ name: file.name, preview, base64: preview.slice(separator + 1), size: file.size });
    };
    reader.onerror = () => reject(new Error("读取图片失败"));
    reader.readAsDataURL(file);
  });
}
