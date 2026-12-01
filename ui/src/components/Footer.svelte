<script module lang="ts">
  import { onFeatureEvent } from '../lib/store.svelte';

  // Stash (STH-*, VAULT_SPEC §12.4): the [data-stash] button below is markup only; its badge, drop target and popover
  // are stash/control.ts, a lazy chunk requested as the sidebar starts. A dynamic import always resolves after the
  // first (synchronous) mount, so the button exists by then. The first stash.changed (sent right after ui.ready) may
  // arrive before the chunk: it is kept here and handed over (this listener stays; it only keeps the latest).
  let first: Record<string, unknown> | undefined;
  onFeatureEvent('stash.changed', (d) => (first = d));
  void import('./stash/control').then((m) => m.attach(document.querySelector('[data-stash]'), first));
</script>

<script lang="ts">
  import Icon from './Icon.svelte';
  import OfflineBadge from './OfflineBadge.svelte';
  import ProfileButton from './profiles/ProfileButton.svelte';
  import AmbientButton from './ambient/AmbientButton.svelte';
  import { send } from '../lib/store.svelte';
</script>

<!-- [lockup] [profile] [offline] … [stash] [ambient] [settings] (VAULT_SPEC §12.4). -->
<footer class="footer">
  <!-- Horizontal lockup (Fold mark + wordmark) from branding/logo-horizontal-on-*.svg, colors via tokens. "slice"
       keeps the left edge: narrowed to 22 px (sidebars under 263 px, or while the Offline pill shows:
       OfflineIndicator.svelte) it is the Fold mark alone. 20 px tall so the footer's buttons fit the default 264 px
       sidebar: the full row needs 259 px (12 + 89 + 28 profile + 110 Stash/ambient/chevron/settings + 3 gaps of 4
       + 8), with a few px to spare below 263. -->
  <svg class="lockup" viewBox="0 -5 735.48 165" width="89" height="20" preserveAspectRatio="xMinYMid slice" role="img" aria-label="Veyra">
    <path class="fb" d="M125.5-5h50.6l-58.4 139.4-25.2-60.4z" />
    <path class="ff" d="M0-5h50.5l62.8 150H62.8z" />
    <!-- The wordmark (translated by 239.48). Letters that overlap (e, r, a) keep separate paths: in one path the
         overlap's winding could cancel out. -->
    <g class="wm">
      <path d="M239.5 20h17.6l28.4 76.8 28.4-76.8h17.6l-37 100h-18zm206 0h17.6l28.4 76.8 28.4-76.8h17.6l-51.8 140h-17.6l14.6-39.5zm103 0h16v100h-16zm171 0h16v100h-16z" />
      <path d="M436.9 78a51 51 0 1 0-10.2 23.4l-12.6-9.8a35 35 0 1 1 7-16.1z" />
      <path d="M350.5 62h86.3v16h-86.3z" />
      <path d="M626.2 34.7A44 44 0 0 0 548.5 63h16a28 28 0 0 1 49.5-18z" />
      <path d="M633.5 70a51 51 0 1 0 102 0 51 51 0 1 0-102 0zm16 0a35 35 0 1 1 70 0 35 35 0 1 1-70 0z" />
    </g>
  </svg>

  <!-- The window's profile and the profile switcher (PRF-002, PRF-003); the menu opens upwards over the tabs. -->
  <ProfileButton />

  <OfflineBadge />

  <div class="actions">
    <!-- Stash: hidden in private windows (<html data-private>). The popover opens upwards over the tabs. -->
    <button data-stash class="icon-button" type="button" aria-label="Stash"><Icon name="stash" /></button>
    <!-- Ambient sounds (AMB-002): play/pause and the mini-player. -->
    <AmbientButton />
    <button class="icon-button" type="button" aria-label="Settings" title="Settings" onclick={() => send('tabs.new', { url: 'veyra://settings/' })}>
      <Icon name="settings" />
    </button>
  </div>
</footer>

<style>
  .footer {
    display: flex;
    align-items: center;
    gap: var(--space-1);
    height: 44px;
    padding: 0 var(--space-2) 0 var(--space-3);
    border-top: var(--border-w) solid var(--border);
    /* Anchor of the profile switcher and the Stash popover, which span the sidebar width. */
    position: relative;
  }
  .footer > :global(svg) {
    flex: none;
  }
  /* Narrower sidebars (the sidebar's viewport is the panel): the Fold mark only, so the buttons keep their room. */
  @media (max-width: 262px) {
    .footer > :global(svg) {
      width: 22px;
    }
  }
  /* Fold front, Fold back, wordmark: short global names under .footer, no scoping class on every path (sidebar JS budget). */
  .footer :global(.ff) {
    fill: var(--fold-front);
  }
  .footer :global(.fb) {
    fill: var(--fold-back);
  }
  .footer :global(.wm) {
    fill: var(--wordmark);
  }
  .footer > :global(.actions) {
    display: flex;
    gap: var(--space-1);
  }
  :global([data-private] .footer [data-stash]) {
    display: none;
  }
</style>
