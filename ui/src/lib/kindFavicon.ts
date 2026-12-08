// The tab icon of a workspace page (lib/workspaceFavicon.ts), kept in the accent color when the theme, finish or
// palette changes live (lib/theme.ts sets them as data-* attributes on <html>) or the system turns light / dark.
import { setKindFavicon } from './workspaceFavicon';
import type { WsIconName } from './workspaceIcons';

export function followKindFavicon(kind: WsIconName): void {
  let queued = false;
  const draw = () => {
    queued = false;
    setKindFavicon(kind);
  };
  const later = () => {
    if (queued) return;
    queued = true;
    requestAnimationFrame(draw);
  };
  draw();
  new MutationObserver(later).observe(document.documentElement, { attributes: true });
  matchMedia('(prefers-color-scheme: dark)').addEventListener('change', later);
}
