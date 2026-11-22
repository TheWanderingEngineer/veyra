<script lang="ts">
  import Icon from './Icon.svelte';
  import OfflineBadge from './OfflineBadge.svelte';
  import ProfileButton from './profiles/ProfileButton.svelte';
  import { send } from '../lib/store.svelte';
</script>

<footer class="footer">
  <!-- Horizontal lockup (Fold mark + wordmark) from branding/logo-horizontal-on-*.svg, colors via tokens. -->
  <svg class="lockup" viewBox="0 -5 735.48 165" width="96" height="22" role="img" aria-label="Veyra">
    <path class="fold-back" d="M125.54 -5L176.09 -5L117.73 134.44L92.46 74.05Z" />
    <path class="fold-front" d="M0 -5L50.54 -5L113.32 145L62.77 145Z" />
    <g class="wordmark" transform="translate(239.48 0)">
      <path d="M0 20L17.6 20L46 96.8L74.4 20L92 20L55 120L37 120Z" />
      <path d="M197.37 78A51 51 0 1 0 187.19 101.4L174.58 91.55A35 35 0 1 1 181.57 75.49Z" />
      <path d="M111 62H197.32V78H111Z" />
      <path d="M206 20L223.6 20L252 96.8L280.4 20L298 20L246.2 160L228.6 160L243.2 120.5Z" />
      <path d="M309 20H325V120H309Z" />
      <path d="M386.71 34.72A44 44 0 0 0 309 63L325 63A28 28 0 0 1 374.45 45Z" />
      <path d="M394 70a51 51 0 1 0 102 0a51 51 0 1 0 -102 0ZM410 70a35 35 0 1 1 70 0a35 35 0 1 1 -70 0Z" />
      <path d="M480 20H496V120H480Z" />
    </g>
  </svg>

  <OfflineBadge />

  <div class="actions">
    <!-- The window's profile and the profile switcher (PRF-002, PRF-003); the menu opens upwards over the tabs. -->
    <ProfileButton />
    <!-- aria-disabled (not disabled) keeps these focusable so the "coming soon" tooltip is discoverable. -->
    <button class="icon-button" type="button" aria-disabled="true" aria-label="Ambient sounds, coming soon" title="Ambient sounds — coming soon">
      <Icon name="ambient" />
    </button>
    <button class="icon-button" type="button" aria-label="Settings" title="Settings" onclick={() => send('tabs.new', { url: 'veyra://settings/' })}>
      <Icon name="settings" />
    </button>
  </div>
</footer>

<style>
  .footer {
    display: flex;
    align-items: center;
    justify-content: space-between;
    height: 44px;
    padding: 0 var(--space-2) 0 var(--space-3);
    border-top: var(--border-w) solid var(--border);
    /* Anchor of the profile switcher, which spans the sidebar width. */
    position: relative;
  }
  .lockup {
    flex: none;
  }
  .fold-front {
    fill: var(--fold-front);
  }
  .fold-back {
    fill: var(--fold-back);
  }
  .wordmark {
    fill: var(--wordmark);
  }
  .actions {
    display: flex;
    gap: var(--space-1);
  }
</style>
