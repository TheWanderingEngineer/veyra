// The sidebar's side of spaces (WS-002) and the tab cleanup (TAB-013), started by PanelChrome.svelte (itself a lazy
// chunk, so none of this counts against the sidebar's eager budget; docs/bridge/spaces.md):
//  - keeps this window's spaces (state.svelte.ts) from `spaces.list` and the `spaces.state` event;
//  - from two spaces on: mounts the switcher (Switcher.svelte, lazy) under the tab list, tints the panel faintly in
//    the shown space's colour, and turns a two-finger sideways swipe over the panel into a step to the next or
//    previous space (the list follows the fingers, then slides in from that side);
//  - the list slides in from the side of the new space whenever the space changes (click, Ctrl+Alt+Left/Right);
//  - opens the space editor (SpaceEditor.svelte, lazy) and the cleanup sheet (CleanupPanel.svelte, lazy, for the
//    tab.cleanUp command's `spaces.cleanup` event);
//  - moves tabs dropped on a space button (lib/tabDrag.ts dispatches `veyra:space-drop`).
// Private windows have no spaces: nothing starts.
import { mount, unmount } from 'svelte';
import { glide, MOTION } from '../../lib/motion';
import { call, onFeatureEvent, ui } from '../../lib/store.svelte';
import { colorCss, parseSpaces, SwipeTracker } from './model';
import { moveToSpace, setSpaces, spaces } from './state.svelte';

let aside: HTMLElement | null = null;
let slot: HTMLElement | null = null;
let tint: HTMLElement | null = null;
let switcher: Record<string, unknown> | null = null;
let sized: ResizeObserver | null = null;
let loading = false;
let editor: Record<string, unknown> | null = null;
let cleanup: Record<string, unknown> | null = null;
const reduced = () => matchMedia('(prefers-reduced-motion: reduce)').matches;
const scroller = () => aside?.querySelector<HTMLElement>('.scroller') ?? null;

function apply(d: unknown): void {
  const s = parseSpaces(d);
  if (!s) return;
  const before = spaces.spaces.findIndex((x) => x.id === spaces.active);
  const changed = !!spaces.active && s.active !== spaces.active;
  setSpaces(s);
  if (changed) {
    quietRows();
    slideIn(s.spaces.findIndex((x) => x.id === s.active) > before ? 1 : -1);
  }
  void layout();
}

/** The switcher and the tint while there are two spaces or more. */
async function layout(): Promise<void> {
  if (!aside) return;
  const many = spaces.spaces.length > 1;
  const color = spaces.spaces.find((x) => x.id === spaces.active)?.color ?? '';
  if (tint) tint.style.setProperty('--tint', many ? colorCss(color) : 'transparent');
  if (!many) return removeSwitcher();
  if (switcher || loading) return;
  loading = true;
  try {
    const { default: Switcher } = await import('./Switcher.svelte');
    const list = scroller();
    if (switcher || !aside || !list || spaces.spaces.length < 2) return;
    slot = document.createElement('div');
    slot.className = 'spaces-slot';
    list.after(slot);
    tint = document.createElement('div');
    tint.className = 'space-tint';
    tint.setAttribute('aria-hidden', 'true');
    tint.style.setProperty('--tint', colorCss(color));
    aside.prepend(tint);
    aside.style.isolation = 'isolate';
    switcher = mount(Switcher, { target: slot, props: { onedit: openEditor } });
    // Toasts (feedback/Toaster.svelte) stay above the switcher, as above the footer.
    const room = slot;
    sized = new ResizeObserver(() => document.documentElement.style.setProperty('--spaces-h', `${room.offsetHeight}px`));
    sized.observe(room);
  } finally {
    loading = false;
  }
}

function removeSwitcher(): void {
  if (switcher) void unmount(switcher);
  switcher = null;
  sized?.disconnect();
  sized = null;
  document.documentElement.style.removeProperty('--spaces-h');
  slot?.remove();
  tint?.remove();
  slot = tint = null;
}

// The tab list's rows of the space left and of the space shown would close and open one by one (TabList.svelte
// tabOut / tabIn / tabFlip) under the slide: the list that follows this state (the browser sends it right after) is
// swapped at once instead. Only the rows' own animations end (never the slide or a loading spinner).
let quiet: MutationObserver | null = null;
let quietTimer = 0;
function quietRows(): void {
  const list = aside?.querySelector<HTMLElement>('.tabs');
  if (!list) return;
  const done = (): void => {
    quiet?.disconnect();
    quiet = null;
    clearTimeout(quietTimer);
  };
  done();
  quiet = new MutationObserver(() => {
    done();
    setTimeout(() => {
      for (const a of list.getAnimations({ subtree: true })) {
        const target = (a.effect as KeyframeEffect | null)?.target;
        if (!target?.classList.contains('row')) continue;
        try {
          a.finish();
        } catch {
          // Not finite: not one of the rows' transitions.
        }
      }
    });
  });
  quiet.observe(list, { childList: true });
  quietTimer = window.setTimeout(done, 1000);
}

// --- the slide -----------------------------------------------------------------------------------------------------

let following: Animation | null = null;
function slideIn(dir: number): void {
  const el = scroller();
  if (!el) return;
  following?.cancel();
  const rtl = getComputedStyle(el).direction === 'rtl' ? -1 : 1;
  const from = el.style.transform || `translateX(${dir * rtl * 28}px)`;
  el.style.transform = '';
  el.style.opacity = '';
  following = el.animate(
    reduced()
      ? [{ opacity: 0.4 }, { opacity: 1 }]
      : [
          { transform: from, opacity: 0.35 },
          { transform: 'none', opacity: 1 },
        ],
    { duration: reduced() ? MOTION.micro : MOTION.emphasis, easing: reduced() ? 'linear' : springEasing },
  );
}
// The glide spring (lib/motion.ts) as a CSS linear() curve, sampled once.
const springEasing = `linear(${Array.from({ length: 21 }, (_, i) => glide(i / 20).toFixed(3)).join(',')})`;

const swipe = new SwipeTracker();
let settle = 0;
function wheel(e: WheelEvent): void {
  if (spaces.spaces.length < 2 || e.ctrlKey || (e.target as Element).closest?.('[role="dialog"], [role="menu"], input, select, textarea')) return;
  // Mostly sideways: ours (the sidebar has nothing to scroll sideways, and no history to swipe through).
  if (Math.abs(e.deltaX) > Math.abs(e.deltaY)) e.preventDefault();
  const el = scroller();
  const rtl = !!el && getComputedStyle(el).direction === 'rtl';
  const step = swipe.wheel(e.deltaMode === 1 ? e.deltaX * 16 : e.deltaX, e.deltaY, performance.now(), rtl);
  if (step) {
    // Next space: the list leaves to the left (fingers move left, deltaX > 0), the new one comes from the right.
    void call('spaces.step', { delta: step }).catch(() => {});
    return;
  }
  if (el && swipe.offset && !reduced()) {
    const dx = Math.max(-40, Math.min(40, -swipe.offset * 0.35));
    el.style.transform = `translateX(${dx.toFixed(1)}px)`;
    el.style.opacity = String(1 - Math.abs(dx) / 120);
  }
  clearTimeout(settle);
  settle = window.setTimeout(() => {
    if (!swipe.idle(performance.now()) || !el || !el.style.transform) return;
    const from = el.style.transform;
    el.style.transform = '';
    el.style.opacity = '';
    el.animate([{ transform: from }, { transform: 'none' }], { duration: MOTION.standard, easing: springEasing });
  }, 220);
}

// --- editor and cleanup sheet --------------------------------------------------------------------------------------

function closeEditor(returnFocus: boolean, anchor?: HTMLElement): void {
  if (!editor) return;
  void unmount(editor);
  editor = null;
  if (returnFocus && anchor?.isConnected) anchor.focus();
}

async function openEditor(id: string, anchor: HTMLElement): Promise<void> {
  closeEditor(false);
  const { default: Editor } = await import('./SpaceEditor.svelte');
  if (!aside || editor) return;
  editor = mount(Editor, { target: aside, props: { id, anchor, onclose: (f: boolean) => closeEditor(f, anchor) } });
}

function closeCleanup(returnFocus: boolean): void {
  if (!cleanup) return;
  void unmount(cleanup);
  cleanup = null;
  if (returnFocus) aside?.querySelector<HTMLElement>('.tabs [data-key][tabindex="0"]')?.focus();
}

async function openCleanup(): Promise<void> {
  if (cleanup || !aside) return;
  const { default: Panel } = await import('./CleanupPanel.svelte');
  if (!aside || cleanup) return;
  cleanup = mount(Panel, { target: aside, props: { onclose: closeCleanup } });
}

/** Call once with the sidebar element; returns the cleanup. */
export function startSpaces(el: HTMLElement): () => void {
  if (ui.private) return () => {};
  aside = el;
  const offs = [onFeatureEvent('spaces.state', apply), onFeatureEvent('spaces.cleanup', () => void openCleanup())];
  const drop = (e: Event) => {
    const d = (e as CustomEvent<{ space: string; ids?: number[]; group?: number }>).detail;
    if (d?.space) void moveToSpace(d.space, d.group ? { group: d.group } : { ids: d.ids ?? [] });
  };
  document.addEventListener('veyra:space-drop', drop);
  el.addEventListener('wheel', wheel, { passive: false });
  call('spaces.list').then(apply, () => {});
  return () => {
    offs.forEach((off) => off());
    document.removeEventListener('veyra:space-drop', drop);
    el.removeEventListener('wheel', wheel);
    clearTimeout(settle);
    closeEditor(false);
    closeCleanup(false);
    quiet?.disconnect();
    quiet = null;
    clearTimeout(quietTimer);
    removeSwitcher();
    el.style.isolation = '';
    aside = null;
  };
}
