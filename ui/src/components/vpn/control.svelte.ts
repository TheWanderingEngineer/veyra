// The sidebar's VPN badge and quick switch (VPN-009, docs/bridge/vpn.md). Nothing of it is in the startup bundle
// (sidebar JS budget): PanelChrome.svelte (a lazy chunk mounted once the bridge connects) loads this module, which puts
// a small button at the end of the address field (after the reader buttons) and keeps it there:
//   - hidden while no WireGuard location is imported;
//   - VPN off: a quiet shield; on: the location's flag and country code, with a dot for the state (connecting,
//     reconnecting: pulsing; can't connect: red);
//   - click: the popover (VpnPopover.svelte, its own lazy chunk): on/off and the location picker.
// Private windows show (and pick) the private windows' location.
import { mount, unmount } from 'svelte';
import './vpn.css';
import { call, onFeatureEvent, ui } from '../../lib/store.svelte';
import { parseStatus, stateText, type Status, type Target } from '../../lib/vpn/model';
import { flagShapes } from '../../lib/vpn/flags';
import { countryName } from '../../lib/vpn/countries';

type Popover = typeof import('./VpnPopover.svelte').default;

const SVG = 'http://www.w3.org/2000/svg';
const SHIELD = 'M12 3.5 5.5 6v5.2c0 4 2.7 7.6 6.5 9.3c3.8-1.7 6.5-5.3 6.5-9.3V6z';

function el<K extends keyof SVGElementTagNameMap>(name: K, attrs: Record<string, string>): SVGElementTagNameMap[K] {
  const e = document.createElementNS(SVG, name);
  for (const [k, v] of Object.entries(attrs)) e.setAttribute(k, v);
  return e;
}

/** The badge's picture: a shield (off), or the flag (on). Plain DOM: the badge is not a component. */
function drawFlag(holder: HTMLElement, country: string): void {
  holder.replaceChildren();
  const shapes = country ? flagShapes(country) : null;
  if (!shapes) {
    const svg = el('svg', { viewBox: '0 0 24 24', width: '16', height: '16', 'aria-hidden': 'true', focusable: 'false', class: 'shield' });
    svg.appendChild(el('path', { d: SHIELD }));
    if (country) svg.appendChild(el('path', { d: 'M9 12h6M12 9v6' }));
    holder.appendChild(svg);
    return;
  }
  const svg = el('svg', { viewBox: '0 0 30 20', width: '18', height: '12', preserveAspectRatio: 'none', 'aria-hidden': 'true', focusable: 'false', class: 'flag' });
  for (const s of shapes) {
    const attrs: Record<string, string> = { d: s.d, fill: s.fill ?? 'none' };
    if (s.stroke) {
      attrs.stroke = s.stroke;
      attrs['stroke-width'] = String(s.width ?? 1);
    }
    svg.appendChild(el('path', attrs));
  }
  holder.appendChild(svg);
}

export function attach(root: HTMLElement): () => void {
  const btn = document.createElement('button');
  btn.type = 'button';
  btn.className = 'vpn-badge';
  btn.setAttribute('aria-haspopup', 'dialog');
  btn.setAttribute('aria-expanded', 'false');
  const pic = document.createElement('span');
  pic.className = 'pic';
  const text = document.createElement('span');
  text.className = 'cc';
  const dot = document.createElement('i');
  dot.className = 'dot';
  dot.setAttribute('aria-hidden', 'true');
  btn.append(pic, text, dot);
  root.appendChild(btn);

  let status = $state.raw<Status | null>(null);
  let popup: Record<string, unknown> | null = null;
  let Pop: Popover | null = null;
  let drawn = '';

  const target = (s: Status): Target => (ui.private ? s.private : s.normal);

  function apply(s: Status | null): void {
    status = s;
    root.hidden = !s || s.count === 0;
    if (!s) return;
    const t = target(s);
    const on = s.enabled && t.on;
    const state = on ? t.state : 'off';
    root.dataset.state = state;
    const country = on ? t.country : '';
    const key = `${on}:${country}`;
    if (key !== drawn) {
      drawn = key;
      drawFlag(pic, on ? country || '?' : '');
    }
    text.textContent = on && country ? country : '';
    const where = on ? countryName(t.country) || t.name : '';
    const label = on ? `VPN: ${stateText(t)}${where ? `, ${where}` : ''}` : 'VPN is off';
    btn.setAttribute('aria-label', label);
    btn.title = label;
  }

  async function load(): Promise<void> {
    try {
      apply(parseStatus(await call('vpn.status')));
    } catch {
      apply(null);
    }
  }

  async function open(): Promise<void> {
    if (popup || !status) return;
    Pop ??= (await import('./VpnPopover.svelte')).default;
    if (popup || !status) return;
    popup = mount(Pop, {
      target: root,
      props: {
        get status() {
          return status!;
        },
        onstatus: apply,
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
    // The shared dropdown (Select) lives in the top layer, outside |root|: a press there is still inside.
    const t = e.target as Element | null;
    if (popup && !(t instanceof Node && root.contains(t)) && !t?.closest?.('.vc-list')) close(false);
  };
  btn.addEventListener('click', onClick);
  root.addEventListener('focusout', onFocusOut);
  document.addEventListener('pointerdown', onPress, true);

  void load();
  const offs = [
    onFeatureEvent('vpn.changed', (d) => {
      try {
        apply(parseStatus(d));
      } catch {
        /* keep */
      }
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

// Puts the badge's wrapper at the end of the address field and puts it back whenever the field is re-rendered.
export function install(aside: HTMLElement): () => void {
  const root = document.createElement('span');
  root.className = 'vpn-slot';
  root.hidden = true;
  const place = () => {
    const field = aside.querySelector<HTMLElement>('.omnibox .field');
    if (field && root.parentElement !== field) field.appendChild(root);
    else if (field && field.lastElementChild !== root) field.appendChild(root);
  };
  place();
  const detach = attach(root);
  const omnibox = aside.querySelector<HTMLElement>('.omnibox')?.parentElement ?? aside;
  const watch = new MutationObserver(place);
  watch.observe(omnibox, { childList: true, subtree: true });
  return () => {
    watch.disconnect();
    detach();
    root.remove();
  };
}
