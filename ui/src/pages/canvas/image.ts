// Pasted images on the canvas (WRK-003, lazy chunk): decoded without a URL (the CSP allows no blob: images),
// scaled down to at most 1600 px and stored inline as a WebP data URL, so a canvas with pictures still fits the
// workspace's 8 MiB document limit. Larger results are scaled down further; past 2 MB per picture it refuses.
import { newId, type ImageObj } from './model';

const MAX_SIDE = 1600;
const MAX_BYTES = 2 * 1024 * 1024;

export async function imageObject(file: Blob): Promise<ImageObj> {
  if (file.size > 40 * 1024 * 1024) throw new Error('That picture is too large to paste');
  const bmp = await createImageBitmap(file).catch(() => {
    throw new Error('Could not read that picture');
  });
  let side = MAX_SIDE;
  let url = '';
  for (let i = 0; i < 4; i++) {
    const k = Math.min(1, side / Math.max(bmp.width, bmp.height));
    const c = document.createElement('canvas');
    c.width = Math.max(1, Math.round(bmp.width * k));
    c.height = Math.max(1, Math.round(bmp.height * k));
    c.getContext('2d')!.drawImage(bmp, 0, 0, c.width, c.height);
    url = c.toDataURL('image/webp', 0.86);
    if (url.length <= MAX_BYTES) break;
    side = Math.round(side * 0.7);
    url = '';
  }
  if (!url) throw new Error('That picture is too large to paste');
  const w = Math.min(480, bmp.width);
  const h = (w * bmp.height) / bmp.width;
  bmp.close();
  return { id: newId(), type: 'image', x: 0, y: 0, w, h, src: url };
}
