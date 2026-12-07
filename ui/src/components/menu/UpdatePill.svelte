<script lang="ts">
  // The footer's "Update" pill (UPD-001, UPD-006; docs/bridge/update.md), mounted by UpdateReady.svelte (lazy) while
  // an update is staged. One click restarts Veyra into the new version (update.restart: every window closes as on
  // Exit, the session is saved, the launcher or the Mac updater installs it and starts Veyra again). It stays quietly
  // in place: no pop-up, no repeated reminder.
  import { onMount } from 'svelte';
  import { call } from '../../lib/store.svelte';
  import { update } from '../../lib/update.svelte';

  let pill: HTMLButtonElement;
  let version = $state('');
  let busy = $state(false);

  onMount(() => {
    // The version for the tooltip (the sidebar's shared state keeps only "ready" and "critical").
    call('update.status').then(
      (s) => {
        const r = (s as { ready?: { version?: unknown } } | null)?.ready;
        version = typeof r?.version === 'string' ? r.version.slice(0, 32) : '';
      },
      () => {},
    );
    // Full pill ("Update") when the footer has room, else the round icon pill (the word stays in the accessible
    // name). The flexible slot before it (OfflineBadge.svelte) gives up its room first; re-checked whenever the
    // footer's size changes (sidebar width, a footer button shown or hidden, the rail).
    const footer = pill.parentElement;
    if (!footer) return;
    let full = 0;
    const fit = () => {
      if (document.documentElement.hasAttribute('data-rail')) return;
      const slot = footer.querySelector<HTMLElement>(':scope > .slot');
      if (pill.dataset.fit === 'full') {
        full = pill.offsetWidth;
        if (footer.scrollWidth > footer.clientWidth + 0.5) pill.dataset.fit = 'icon';
      } else if (full && slot && slot.clientWidth + pill.offsetWidth >= full) {
        pill.dataset.fit = 'full';
      }
    };
    const observer = new ResizeObserver(fit);
    observer.observe(footer);
    return () => observer.disconnect();
  });

  function restart(): void {
    if (busy) return;
    busy = true;
    call('update.restart').catch((e: unknown) => {
      busy = false;
      console.warn('[veyra]', e);
    });
  }
</script>

<button
  bind:this={pill}
  class="upd"
  class:critical={update.critical}
  data-fit="full"
  data-update-pill
  type="button"
  aria-label={update.critical ? 'Restart to install security update' : 'Update Veyra (restarts Veyra)'}
  title={`${version ? `Veyra ${version} is ready.` : 'An update is ready.'} Click to restart Veyra and install it.`}
  aria-busy={busy}
  onclick={restart}
>
  <svg width="12" height="12" viewBox="0 0 24 24" aria-hidden="true"><path d="M12 19V5M6 11l6-6l6 6" /></svg>
  <span class="word">Update</span>
</button>

<style>
  /* A quiet accent pill (warning tone for a security update), as tall as the footer's other small controls. */
  .upd {
    display: inline-flex;
    flex: none;
    align-items: center;
    justify-content: center;
    gap: 3px;
    height: 24px;
    padding: 0 9px 0 7px;
    border: 0;
    border-radius: var(--radius-full);
    background: var(--accent-soft);
    color: var(--accent);
    font-size: var(--text-xs);
    font-weight: var(--weight-semibold);
    white-space: nowrap;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .upd.critical {
    background: color-mix(in oklab, var(--warning) 14%, transparent);
    color: var(--warning);
  }
  .upd:hover {
    background: color-mix(in oklab, currentColor 20%, transparent);
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  .upd:active {
    scale: 0.95;
  }
  .upd[aria-busy='true'] {
    opacity: 0.6;
    pointer-events: none;
  }
  svg {
    flex: none;
    fill: none;
    stroke: currentColor;
    stroke-width: 2.25;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  /* The round icon pill (narrow sidebars; always in the rail). */
  .upd:not([data-fit='full']),
  :global(:root[data-rail]) .upd {
    width: 24px;
    padding: 0;
    gap: 0;
  }
  .upd:not([data-fit='full']) .word,
  :global(:root[data-rail]) .upd .word {
    position: absolute;
    width: 1px;
    height: 1px;
    overflow: hidden;
    clip-path: inset(50%);
  }
  /* While the pill shows, the lockup is the Fold mark alone (as with the Offline pill). */
  :global(.footer:has(.upd) > svg) {
    width: 22px;
  }
  @media (forced-colors: active) {
    .upd {
      border: 1px solid ButtonText;
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .upd {
      transition: none;
    }
  }
</style>
