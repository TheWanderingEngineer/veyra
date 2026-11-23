// Behavior of the ambient footer buttons (AmbientButton.svelte), lazily loaded right after the sidebar mounts so the
// startup bundle holds only their markup (AMB-002, AMB-013):
//   - shows them once the state is known and `showButton` is on (ambient.getState + ambient.changed);
//   - click: play/pause (ambient.toggle); the chevron or a right-click: the mini-player (open.ts, its own lazy chunk);
//   - while playing, the icon becomes the level indicator (ambient.css: four bars on the compositor, still with
//     reduced motion).
// The chevron is hidden in the icon rail (styles/rail.css). Contract: docs/bridge/ambient.md.
import './ambient.css';
import { call, onFeatureEvent } from '../../lib/store.svelte';

export function attach(main: HTMLButtonElement): void {
  // The mixer chevron, made here (not in the startup bundle). Narrow via CSSOM (allowed by the CSP; no startup CSS).
  const chevron = document.createElement('button');
  chevron.type = 'button';
  chevron.className = 'icon-button amb-x';
  chevron.hidden = true;
  chevron.dataset.amb = '';
  chevron.setAttribute('aria-label', 'Ambient sounds mixer');
  chevron.setAttribute('aria-haspopup', 'dialog');
  chevron.setAttribute('aria-expanded', 'false');
  chevron.innerHTML =
    '<svg class="icon" width="12" height="12" viewBox="0 0 24 24" aria-hidden="true"><path d="M6 15l6-6 6 6"/></svg>';
  chevron.style.width = '14px';
  main.after(chevron);

  const apply = (d: unknown) => {
    if (!d || typeof d !== 'object') return;
    const o = d as Record<string, unknown>;
    const playing = o.playing === true;
    main.hidden = chevron.hidden = o.showButton === false;
    main.classList.toggle('amb-on', playing);
    main.setAttribute('aria-pressed', String(playing));
  };
  const run = (cmd: string) => call(cmd).then(apply, () => {});
  const expand = (e: Event) => {
    e.preventDefault();
    void import('./open').then((m) => m.toggle(main));
  };

  main.addEventListener('click', () => void run('ambient.toggle'));
  main.addEventListener('contextmenu', expand);
  chevron.addEventListener('click', expand);
  onFeatureEvent('ambient.changed', apply);

  // The bridge may still be connecting: try again a few times (no feature, e.g. the dev mock: stay hidden).
  let tries = 0;
  const load = (): void => {
    call('ambient.getState').then(apply, () => {
      if (++tries < 20) setTimeout(load, 500);
    });
  };
  load();
}
