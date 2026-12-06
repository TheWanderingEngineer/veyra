// Behavior of the sidebar's translate button (TranslateButton.svelte), lazily loaded right after the sidebar mounts
// (TRN-001, TRN-004, docs/bridge/translate.md):
//   - translate.tabState for the active tab, again when the tab or its URL changes and on every translate.state event
//     for it; shown when the page offers translation (another language), is being translated, waits for its
//     language files or failed; the accent dot marks a translated page;
//   - click: the popover (TranslatePopover.svelte, its own lazy chunk): translate / show original, always / never.
import { mount, unmount, untrack } from 'svelte';
import './translate.css';
import { call, onFeatureEvent, ui } from '../../lib/store.svelte';
import { parseState, type PageState } from './model';

type Popover = typeof import('./TranslatePopover.svelte').default;

const SVG = 'http://www.w3.org/2000/svg';

function makeButton(): HTMLButtonElement {
  const btn = document.createElement('button');
  btn.className = 'icon-button';
  btn.type = 'button';
  btn.setAttribute('aria-haspopup', 'dialog');
  btn.setAttribute('aria-expanded', 'false');
  btn.setAttribute('aria-label', 'Translate page');
  const svg = document.createElementNS(SVG, 'svg');
  for (const [k, v] of [['width', '20'], ['height', '20'], ['viewBox', '0 0 24 24'], ['aria-hidden', 'true'], ['focusable', 'false']]) {
    svg.setAttribute(k, v);
  }
  const path = document.createElementNS(SVG, 'path');
  path.setAttribute('d', 'M4 5.5h8M8 3.5v2M5.5 5.5c.8 3 3 5.5 6 6.5M10.5 5.5c-.8 3-3 5.5-6 6.5M13 20.5l4-9l4 9M14.4 17.5h5.2');
  svg.appendChild(path);
  btn.appendChild(svg);
  return btn;
}

export function attach(root: HTMLElement): () => void {
  const btn = makeButton();
  root.appendChild(btn);
  let state = $state.raw<PageState | null>(null);
  let popup: Record<string, unknown> | null = null;
  let Pop: Popover | null = null;
  let seq = 0;

  function apply(s: PageState | null): void {
    state = s;
    const visible = !!s && s.status !== 'idle' && s.status !== 'unavailable';
    root.hidden = !visible;
    root.classList.toggle('on', !!s?.active);
    root.classList.toggle('busy', s?.status === 'translating' || s?.status === 'downloading');
    const label = !s
      ? 'Translate page'
      : s.active
        ? `Translated from ${s.fromName} to ${s.toName}`
        : s.status === 'offer'
          ? `Translate this ${s.langName} page to ${s.targetName}`
          : 'Translate page';
    btn.setAttribute('aria-label', label);
    btn.title = label;
    if (!visible) close(false);
  }

  async function load(): Promise<void> {
    const id = ui.activeId;
    const mine = ++seq;
    if (id === null) return apply(null);
    try {
      const s = parseState(await call('translate.tabState', { tabId: id }));
      if (mine === seq) apply(s?.tabId === id ? s : null);
    } catch {
      if (mine === seq) apply(null);
    }
  }

  async function open(): Promise<void> {
    if (popup || !state) return;
    Pop ??= (await import('./TranslatePopover.svelte')).default;
    if (popup || !state) return;
    popup = mount(Pop, {
      target: root,
      props: {
        get page() {
          return state!;
        },
        onclose: close,
      },
    });
    btn.setAttribute('aria-expanded', 'true');
  }

  function close(returnFocus: boolean): void {
    if (!popup) return;
    const inst = popup;
    popup = null;
    void unmount(inst);
    btn.setAttribute('aria-expanded', 'false');
    if (returnFocus) btn.focus();
  }

  const onClick = () => (popup ? close(false) : void open());
  const onFocusOut = (e: FocusEvent) => {
    if (popup && !(e.relatedTarget instanceof Node && root.contains(e.relatedTarget))) close(false);
  };
  const onPress = (e: PointerEvent) => {
    if (popup && !(e.target instanceof Node && root.contains(e.target))) close(false);
  };
  btn.addEventListener('click', onClick);
  root.addEventListener('focusout', onFocusOut);
  document.addEventListener('pointerdown', onPress, true);

  const offs = [
    onFeatureEvent('translate.state', (d) => {
      const s = parseState(d);
      if (s && s.tabId === ui.activeId) apply(s);
    }),
    onFeatureEvent('translate.config', () => void load()),
    $effect.root(() => {
      const where = $derived(ui.connected ? `${ui.activeId} ${ui.nav.url}` : '');
      $effect(() => {
        if (where) untrack(load);
      });
    }),
  ];

  return () => {
    close(false);
    btn.removeEventListener('click', onClick);
    root.removeEventListener('focusout', onFocusOut);
    document.removeEventListener('pointerdown', onPress, true);
    for (const off of offs) off();
    btn.remove();
  };
}
