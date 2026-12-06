// The tabs pack in the sidebar, one lazy chunk (the sidebar's JS and CSS budgets): TabList.svelte loads it when the
// pointer or the focus first enters the tab list (attach), PanelChrome.svelte with the first "tabs.duplicate" event.
// TabList itself only keeps the selected ids and draws their marks.
//
//  - Hover cards (TAB-008): components/HoverCard.svelte next to the tab the pointer rests on or that has the keyboard
//    focus (timing: lib/hoverDelay.ts), with the tab's picture from tabs.preview (cached by its "thumb" number).
//    Entering the list asks the browser for a fresh picture of the tab on screen (tabs.thumbHint), so the tab being
//    left looks current. Off with the setting tabs.hoverCards (then the rows keep their plain tooltips); no cards on
//    the icon rail.
//  - Several selected tabs (TAB-011): Ctrl/Cmd-click, Shift-click, Shift+Up/Down (lib/tabSelection.ts) change
//    TabList's selection; the marks are styles/tabsplus.css.
//  - The "Already open" notice (TAB-012): components/DupNotice.svelte.
import { mount, unmount } from 'svelte';
import DupNotice from '../components/DupNotice.svelte';
import HoverCard from '../components/HoverCard.svelte';
import { createHoverIntent } from './hoverDelay';
import { call, onFeatureEvent, send, ui } from './store.svelte';
import { extend, prune, range, toggle, type Selection } from './tabSelection';
import '../styles/tabsplus.css';

export interface HoverCardState {
  /** The tab shown, or null (hidden). */
  id: number | null;
  /** Its picture as a data URL, or null (none yet: the icon tile). */
  thumb: string | null;
  /** Pictures are on and possible here (false: a text-only card). */
  thumbs: boolean;
  /** The row's top and bottom and the sidebar's height (CSS px): HoverCard places itself. */
  top: number;
  bottom: number;
  viewport: number;
}

/** TabList.svelte's side (kept small: it is in the sidebar's eager chunk). */
export interface ListHost {
  scroller: HTMLElement;
  /** The tree's keys in order: "t<tab id>" for the tabs shown (tabs of collapsed groups left out), "g<id>" headers. */
  keys(): string[];
  /** Hover cards on: the rows drop their title tooltips (the card says more). */
  cards(on: boolean): void;
  /** The selected tab ids, and setting them. */
  get(): number[];
  set(ids: number[]): void;
}

/** Where the next Shift-click range starts (lib/tabSelection.ts). */
let anchor: number | null = null;
const order = (host: ListHost) => host.keys().filter((k) => k[0] === 't').map((k) => Number(k.slice(1)));
const current = (host: ListHost): Selection => ({ ids: host.get(), anchor: host.get().length ? anchor : null });
function choose(host: ListHost, next: Selection): void {
  anchor = next.anchor;
  host.set(next.ids);
  watch(host);
}

let watching = false;
/** Tabs that close or leave the window drop out of the selection. */
function watch(host: ListHost): void {
  if (watching) return;
  watching = true;
  $effect.root(() => {
    $effect(() => {
      const ids = ui.tabs.map((t) => t.id);
      const sel = prune(current(host), ids);
      if (sel.ids.length !== host.get().length) host.set(sel.ids);
    });
  });
}

const card: HoverCardState = $state({ id: null, thumb: null, thumbs: false, top: 0, bottom: 0, viewport: 0 });
let cardsOn = true;
let thumbsOn = false;
let attached: HTMLElement | null = null;
/** Pictures by tab id, with their number: fetched again when the tab's "thumb" changes. At most 40 kept. */
const pictures = new Map<number, { seq: number; url: string | null }>();
let fetching = 0;

function parsePreview(reply: unknown): { cards: boolean; thumbnails: boolean; thumb: string | null; seq: number } | null {
  if (typeof reply !== 'object' || reply === null) return null;
  const r = reply as Record<string, unknown>;
  const thumb = typeof r.thumb === 'string' && r.thumb.startsWith('data:image/jpeg;base64,') ? r.thumb : null;
  return { cards: r.cards !== false, thumbnails: r.thumbnails === true, thumb, seq: typeof r.seq === 'number' ? r.seq : 0 };
}

async function loadPicture(id: number): Promise<void> {
  const tab = ui.tabs.find((t) => t.id === id);
  if (!tab) return;
  const seq = tab.thumb ?? 0;
  const known = pictures.get(id);
  if (known && known.seq === seq) {
    card.thumb = known.url;
    return;
  }
  card.thumb = known?.url ?? null; // The older picture until the new one is here.
  const ticket = ++fetching;
  try {
    const r = parsePreview(await call('tabs.preview', { id }));
    if (!r) return;
    apply(r.cards, r.thumbnails);
    pictures.delete(id);
    pictures.set(id, { seq: r.seq || seq, url: r.thumb });
    while (pictures.size > 40) pictures.delete(pictures.keys().next().value!);
    if (ticket === fetching && card.id === id) card.thumb = r.thumb;
  } catch {
    // The tab closed meanwhile: nothing to show.
  }
}

let setCards: (on: boolean) => void = () => {};

function apply(cards: boolean, thumbnails: boolean): void {
  thumbsOn = thumbnails;
  card.thumbs = thumbnails;
  if (cards !== cardsOn) {
    cardsOn = cards;
    if (!cards) intent.dismiss();
  }
  setCards(cardsOn);
}

const intent = createHoverIntent(
  (id) => {
    const row = attached?.querySelector<HTMLElement>(`[data-key="t${id}"]`);
    if (!row || !cardsOn || ui.rail) return;
    const r = row.getBoundingClientRect();
    card.top = r.top;
    card.bottom = r.bottom;
    card.viewport = innerHeight;
    card.thumbs = thumbsOn;
    card.id = id;
    row.setAttribute('aria-describedby', 'tab-hover-card');
    void loadPicture(id);
  },
  () => {
    attached?.querySelector(`[aria-describedby="tab-hover-card"]`)?.removeAttribute('aria-describedby');
    card.id = null;
  },
);

/**
 * Attaches the pack to the list (once); called on every pointer entry (|pointer|: then the tab on screen gets a fresh
 * picture) and focus.
 */
export function attach(host: ListHost, pointer: boolean): void {
  if (pointer && !ui.rail) void send('tabs.thumbHint', {});
  if (attached === host.scroller) return;
  attached = host.scroller;
  setCards = host.cards;
  mount(HoverCard, { target: document.body, props: { card } });
  selectKeys(host);
  // The settings and what this machine can do, from the active tab's reply.
  if (ui.activeId !== null) {
    void call('tabs.preview', { id: ui.activeId }).then(
      (reply) => {
        const r = parsePreview(reply);
        if (r) apply(r.cards, r.thumbnails);
      },
      () => {},
    );
  }
  onFeatureEvent('settings.changed', (d) => {
    if (d.key === 'tabs.hoverCards' || d.key === 'tabs.hoverThumbnails') {
      pictures.clear();
      if (ui.activeId !== null) void call('tabs.preview', { id: ui.activeId }).then((reply) => {
        const r = parsePreview(reply);
        if (r) apply(r.cards, r.thumbnails);
      }, () => {});
    }
  });
  const el = host.scroller;
  const tabOf = (e: Event): number | null => {
    const row = (e.target as Element | null)?.closest<HTMLElement>('[data-key^="t"]');
    // Not while a row's name field is open (TAB-014) or a drag runs.
    if (!row || !el.contains(row) || row.querySelector('[data-act="edit"]') || el.querySelector('.dragging')) return null;
    return Number(row.dataset.key!.slice(1));
  };
  el.addEventListener('pointerover', (e) => {
    if ((e as PointerEvent).pointerType === 'touch') return;
    const id = tabOf(e);
    if (id === null) intent.leave();
    else intent.enter(id);
  });
  el.addEventListener('pointerleave', () => intent.leave());
  // The pointer that brought this chunk is already over a row (its pointerover came before the listener).
  const hovered = el.querySelector<HTMLElement>('[data-key^="t"]:hover');
  if (hovered) intent.enter(Number(hovered.dataset.key!.slice(1)));
  // A press, the wheel, a menu: the card goes at once.
  for (const type of ['pointerdown', 'wheel', 'contextmenu', 'dragstart']) el.addEventListener(type, () => intent.dismiss(), { passive: true });
  // Keyboard: the focused row's card (focus-visible only, not after a click).
  el.addEventListener('focusin', (e) => {
    const id = tabOf(e);
    if (id !== null && (e.target as Element).matches(':focus-visible')) intent.enter(id);
  });
  el.addEventListener('focusout', (e) => {
    if (!el.contains((e as FocusEvent).relatedTarget as Node | null)) intent.dismiss();
  });
  el.addEventListener('keydown', (e) => {
    if ((e as KeyboardEvent).key === 'Escape' && intent.shown !== null) intent.dismiss();
  });
  // The hovered tab closed, or the list changed under the pointer.
  $effect.root(() => {
    $effect(() => {
      const id = card.id;
      if (id !== null && !ui.tabs.some((t) => t.id === id)) intent.dismiss();
      if (ui.rail) intent.dismiss();
    });
    // A new picture of the shown tab arrives while its card is open.
    $effect(() => {
      const id = card.id;
      const seq = id === null ? 0 : (ui.tabs.find((t) => t.id === id)?.thumb ?? 0);
      if (id !== null && seq && pictures.get(id)?.seq !== seq) void loadPicture(id);
    });
  });
}

const isMac = /Mac/i.test(navigator.platform);
/** The tab row of an event's target, or of the focused element. */
const rowTab = (el: HTMLElement, t: EventTarget | Element | null): number | null => {
  const row = (t as Element | null)?.closest?.<HTMLElement>('[data-key^="t"]');
  return row && el.contains(row) ? Number(row.dataset.key!.slice(1)) : null;
};

/**
 * Selecting several tabs (TAB-011), on top of TabList's own click and key handling:
 *  - Ctrl/Cmd-click toggles a tab, Shift-click selects the range from the anchor (with Ctrl/Cmd: adds it); a plain
 *    click on a tab clears the selection. Ctrl/Cmd+Space toggles the focused tab.
 *  - Shift+Up/Down (TabList moves the focus) extend the selection; Esc clears it.
 */
function selectKeys(host: ListHost): void {
  const el = host.scroller;
  const plain = (t: EventTarget | null) => !(t as Element).closest('[data-act]');
  // Capture: runs before TabList's handlers (on the same element, bubbling) and stops them for a modifier click.
  el.addEventListener(
    'click',
    (e) => {
      const id = rowTab(el, e.target);
      if (id === null || !plain(e.target)) return;
      const mod = isMac ? e.metaKey : e.ctrlKey;
      if (mod || e.shiftKey) {
        e.stopPropagation();
        e.preventDefault();
        const sel = current(host);
        const ids = order(host);
        choose(host, e.shiftKey ? range(sel, id, ui.activeId, ids, mod) : toggle(sel, id, ui.activeId, ids));
        intent.dismiss();
      } else if (host.get().length) {
        host.set([]);
      }
    },
    true,
  );
  el.addEventListener(
    'keydown',
    (e) => {
      const id = rowTab(el, e.target);
      if (id !== null && e.key === ' ' && (isMac ? e.metaKey : e.ctrlKey)) {
        e.stopPropagation();
        e.preventDefault();
        choose(host, toggle(current(host), id, ui.activeId, order(host)));
      }
    },
    true,
  );
  // Bubbling, after TabList's handler moved the focus.
  el.addEventListener('keydown', (e) => {
    if (e.key === 'Escape' && host.get().length) {
      host.set([]);
      return;
    }
    if (!e.shiftKey || (e.key !== 'ArrowUp' && e.key !== 'ArrowDown')) return;
    const from = rowTab(el, e.target);
    const to = rowTab(el, document.activeElement);
    if (from !== null && to !== null && from !== to) choose(host, extend(current(host), from, to, ui.activeId, order(host)));
  });
}

// ---------------------------------------------------------------------------- duplicate notice

export interface DuplicateNotice {
  id: number;
  other: number;
  title: string;
  otherWindow: boolean;
  seq: number;
}

let dup: { notice: DuplicateNotice; view: Record<string, unknown> } | null = null;
let dupSeq = 0;

/** The "tabs.duplicate" event (TAB-012). */
export function showDuplicate(data: Record<string, unknown>): void {
  const id = Number(data.id);
  const other = Number(data.other);
  if (!Number.isInteger(id) || !Number.isInteger(other) || id <= 0 || other <= 0) return;
  const notice: DuplicateNotice = {
    id,
    other,
    title: typeof data.title === 'string' ? data.title.slice(0, 200) : '',
    otherWindow: data.otherWindow === true,
    seq: ++dupSeq,
  };
  if (dup) void unmount(dup.view, { outro: false });
  const done = () => {
    if (dup?.notice.seq !== notice.seq) return;
    const view = dup.view;
    dup = null;
    void unmount(view, { outro: true });
  };
  dup = { notice, view: mount(DupNotice, { target: document.body, props: { notice, onDone: done }, intro: true }) };
}
