// The tab icon of a workspace page (WRK-001): the kind's line icon (lib/workspaceIcons.ts) drawn in the theme's
// accent color, as a PNG data URL in <link rel="icon">. The browser only fetches http(s) and data:image icons
// (app/core/veyra_window_tabs.cc), keeps it with the tab (session restore, sleeping tabs) and shows it in the
// sidebar. `extra` draws on top (the Pomodoro page's progress ring).
import { WS_ICONS, type WsIconName } from './workspaceIcons';

const SIZE = 32;

/** The page's accent color (the theme and palette's --accent), or a calm blue before the styles apply. */
export function accentColor(): string {
  return getComputedStyle(document.documentElement).getPropertyValue('--accent').trim() || '#4f7cff';
}

export function iconDataUrl(
  name: WsIconName,
  color = accentColor(),
  extra?: (ctx: CanvasRenderingContext2D, size: number) => void,
): string {
  const canvas = document.createElement('canvas');
  canvas.width = SIZE;
  canvas.height = SIZE;
  const ctx = canvas.getContext('2d');
  if (!ctx) return '';
  ctx.save();
  ctx.scale(SIZE / 24, SIZE / 24);
  ctx.strokeStyle = color;
  ctx.lineWidth = 2.1;
  ctx.lineCap = 'round';
  ctx.lineJoin = 'round';
  for (const d of WS_ICONS[name]) ctx.stroke(new Path2D(d));
  ctx.restore();
  extra?.(ctx, SIZE);
  return canvas.toDataURL('image/png');
}

/** Sets (or replaces) the page's icon. Cheap to call again; unchanged images are not set twice. */
export function setFavicon(url: string): void {
  if (!url) return;
  let link = document.querySelector<HTMLLinkElement>('link[rel="icon"]');
  if (!link) {
    link = document.createElement('link');
    link.rel = 'icon';
    document.head.append(link);
  }
  if (link.href !== url) link.href = url;
}

export function setKindFavicon(name: WsIconName): void {
  setFavicon(iconDataUrl(name));
}
