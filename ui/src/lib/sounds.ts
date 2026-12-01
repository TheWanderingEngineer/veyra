// UI sound cues of the sidebar (SFX-001, docs/bridge/sounds.md): button clicks, menus and popovers opening and
// closing (lib/dismiss.ts), error notices (lib/toast.ts). The sidebar only reports them, and only the events the
// browser asks for (`ui` of sounds.getState / sounds.changed: nothing while sound effects are off, so no message per
// click then); on/off, volumes, private windows and rate limits are decided natively, where the sound is made.
// A click that opens a menu, switches or closes a tab already has its sound: the click cue waits one task and is
// skipped if something else was cued meanwhile (tab sounds come from the browser, which drops a click right after).
import { observeMenus } from './dismiss';
import { call, onFeatureEvent } from './store.svelte';

let wanted: ReadonlySet<unknown> = new Set();
let cued = 0;

function cue(event: string): void {
  if (!wanted.has(event)) return;
  cued++;
  call('sounds.play', { event }).catch(() => {});
}

const apply = (d: unknown): void => {
  const ui = (d as { ui?: unknown } | null)?.ui;
  if (Array.isArray(ui)) wanted = new Set(ui);
};

const CLICKABLE =
  'button,[role=button],[role^=menuitem],[role=option],[role=tab],[role=switch],input[type=checkbox]';

export function initSounds(): void {
  onFeatureEvent('sounds.changed', apply);
  // The bridge may still be connecting: try again a few times (no feature, e.g. the dev mock: stay silent).
  let tries = 0;
  const load = (): void => {
    call('sounds.getState').then(apply, () => {
      if (++tries < 20) setTimeout(load, 500);
    });
  };
  load();
  observeMenus((opened) => cue(opened ? 'menuOpen' : 'menuClose'));
  document.addEventListener('veyra:error-toast', () => cue('error'));
  document.addEventListener('veyra:drop', () => cue('drop'));
  document.addEventListener(
    'click',
    (e) => {
      const el = wanted.has('click') && e.target instanceof Element ? e.target.closest(CLICKABLE) : null;
      // Disabled buttons fire no click; a button that opens a menu has the menu's sound (it may open lazily).
      if (!el || el.matches('[aria-disabled=true],[aria-haspopup]:not([aria-haspopup=false])')) return;
      // A switch or checkbox flips with its own sound.
      if (el.matches('[role=switch],input[type=checkbox]')) return cue('toggle');
      const before = cued;
      setTimeout(() => cued === before && cue('click'));
    },
    true,
  );
}
