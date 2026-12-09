// Small DOM helpers of the canvas page (WRK-003): element builder, icons, buttons, popovers and menus.

type Child = Node | string | null | false | undefined;
export function h<K extends keyof HTMLElementTagNameMap>(tag: K, props: Record<string, unknown> = {}, ...kids: Child[]): HTMLElementTagNameMap[K] {
  const el = document.createElement(tag);
  for (const [k, v] of Object.entries(props)) {
    if (v === undefined || v === false) continue;
    if (k.startsWith('on')) el.addEventListener(k.slice(2), v as EventListener);
    else if (k === 'class') el.className = v as string;
    else el.setAttribute(k, v === true ? '' : String(v));
  }
  for (const c of kids) if (c) el.append(c);
  return el;
}

/** 24 x 24 stroke icons (inner SVG markup). The context bar adds its own (ctxbar.ts). */
export const ICONS: Record<string, string> = {
  select: '<path d="M5.5 3.5l12.5 6.6-5.4 1.7-1.8 5.4z"/>',
  hand: '<path d="M8 12.5V6a1.5 1.5 0 0 1 3 0v5M11 10.5V4.8a1.5 1.5 0 0 1 3 0v5.7M14 11V6.6a1.5 1.5 0 0 1 3 0v7.2a6.2 6.2 0 0 1-6.2 6.2h-.6a6 6 0 0 1-5-2.7l-2.4-3.7a1.5 1.5 0 0 1 2.5-1.6L8 13"/>',
  text: '<path d="M5.5 7V5h13v2M12 5v14M9.5 19h5"/>',
  sticky: '<path d="M5 4.5h14v9.5l-5.5 5.5H5z"/><path d="M13.5 19.5V14H19"/>',
  rect: '<rect x="4" y="6" width="16" height="12" rx="2.5"/>',
  ellipse: '<ellipse cx="12" cy="12" rx="8.5" ry="6.5"/>',
  diamond: '<path d="M12 3.8l8.2 8.2-8.2 8.2L3.8 12z"/>',
  arrow: '<path d="M5.5 18.5l13-13M10 5.5h8.5V14"/>',
  line: '<path d="M5.5 18.5l13-13"/>',
  pen: '<path d="M3.5 16.5c2.4-5.8 4.8-7.8 6.3-5.9 1.4 1.9-1 6 1.6 6.4 2.5.4 4.3-5.8 5.9-8.3 1.3-2 3.1-.2 2.7 2"/>',
  eraser: '<path d="M9 19.5l-4.3-4.3a2 2 0 0 1 0-2.8l7.7-7.7a2 2 0 0 1 2.8 0l4.3 4.3a2 2 0 0 1 0 2.8l-7.7 7.7zM9 19.5h11M9.8 8.8l5.4 5.4"/>',
  undo: '<path d="M8.5 13.5L4 9l4.5-4.5M4 9h10.5a5.5 5.5 0 0 1 0 11H11"/>',
  redo: '<path d="M15.5 13.5L20 9l-4.5-4.5M20 9H9.5a5.5 5.5 0 0 0 0 11H13"/>',
  plus: '<path d="M12 6v12M6 12h12"/>',
  minus: '<path d="M6 12h12"/>',
  fit: '<path d="M4.5 9V4.5H9M15 4.5h4.5V9M19.5 15v4.5H15M9 19.5H4.5V15"/>',
  more: '<path d="M6 12h.01M12 12h.01M18 12h.01" stroke-width="2.6"/>',
  logo: '<rect x="3.5" y="3.5" width="17" height="17" rx="4.5"/><path d="M8 15.5l3-3.5 2.2 2.2L16.5 9"/>',
};
export function icon(name: string): SVGSVGElement {
  const s = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
  s.setAttribute('viewBox', '0 0 24 24');
  s.setAttribute('aria-hidden', 'true');
  s.innerHTML = ICONS[name] ?? '';
  return s;
}
export const MOD = /Mac/.test(navigator.platform) ? '⌘' : 'Ctrl+';
export const btn = (label: string, iconName: string | null, onclick: () => void, extra: Record<string, unknown> = {}) =>
  h('button', { class: 'b', type: 'button', 'aria-label': label, title: label, onclick, ...extra }, iconName ? icon(iconName) : null);

let popClose: (() => void) | null = null;
export const closePop = () => popClose?.();
/** A small popover under (or above) |anchor|; one at a time; Escape or a click outside closes it. */
export function pop(anchor: HTMLElement, fill: (p: HTMLElement, close: () => void) => void, label: string): void {
  const wasOpen = anchor.getAttribute('aria-expanded') === 'true';
  popClose?.();
  if (wasOpen) return;
  const p = h('div', { class: 'ui pop', role: 'dialog', 'aria-label': label });
  const close = () => {
    p.remove();
    anchor.setAttribute('aria-expanded', 'false');
    removeEventListener('pointerdown', outside, true);
    removeEventListener('keydown', esc, true);
    popClose = null;
  };
  const outside = (e: Event) => !p.contains(e.target as Node) && !anchor.contains(e.target as Node) && close();
  const esc = (e: KeyboardEvent) => {
    if (e.key !== 'Escape') return;
    e.stopPropagation();
    e.preventDefault();
    close();
    anchor.focus();
  };
  fill(p, close);
  document.body.append(p);
  const r = anchor.getBoundingClientRect();
  const pr = p.getBoundingClientRect();
  const below = r.bottom + 8 + pr.height < innerHeight;
  p.style.left = `${Math.max(8, Math.min(innerWidth - pr.width - 8, r.left + r.width / 2 - pr.width / 2))}px`;
  p.style.top = `${below ? r.bottom + 8 : r.top - 8 - pr.height}px`;
  p.style.setProperty('--pop-from', below ? '-4px' : '4px');
  anchor.setAttribute('aria-expanded', 'true');
  addEventListener('pointerdown', outside, true);
  addEventListener('keydown', esc, true);
  popClose = close;
  (p.querySelector('[aria-pressed="true"], button') as HTMLElement | null)?.focus({ preventScroll: true });
}

export type MenuItem = [string, () => void, string?] | null;
export function menu(p: HTMLElement, items: MenuItem[], close: () => void): void {
  p.setAttribute('role', 'menu');
  for (const it of items) {
    if (!it) {
      p.append(h('div', { class: 'sep', role: 'separator' }));
      continue;
    }
    p.append(h('button', { type: 'button', class: 'mi', role: 'menuitem', onclick: () => (close(), it[1]()) }, h('span', {}, it[0]), it[2] ? h('kbd', {}, it[2]) : null));
  }
  p.addEventListener('keydown', (e) => {
    if (e.key !== 'ArrowDown' && e.key !== 'ArrowUp') return;
    e.preventDefault();
    const list = [...p.querySelectorAll<HTMLElement>('.mi')];
    const i = list.indexOf(document.activeElement as HTMLElement);
    list[(i + (e.key === 'ArrowDown' ? 1 : list.length - 1)) % list.length]?.focus();
  });
}

/** Arrow keys, Home and End move between the buttons of a toolbar. */
export function rovingFocus(bar: HTMLElement): void {
  bar.onkeydown = (e) => {
    if (e.key !== 'ArrowLeft' && e.key !== 'ArrowRight' && e.key !== 'Home' && e.key !== 'End') return;
    const list = [...bar.querySelectorAll<HTMLElement>(':scope > button')];
    const i = list.indexOf(document.activeElement as HTMLElement);
    if (i < 0) return;
    e.preventDefault();
    e.stopPropagation();
    const n = e.key === 'Home' ? 0 : e.key === 'End' ? list.length - 1 : (i + (e.key === 'ArrowRight' ? 1 : list.length - 1)) % list.length;
    list[n]!.focus();
  };
}
