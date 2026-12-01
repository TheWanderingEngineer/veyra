<script lang="ts">
  // The Stash popover of the sidebar footer (VAULT_SPEC §12.3), a lazy chunk mounted by ./open.ts: anchored above
  // the footer at the sidebar's width, at most 70 % of the window high, scrolling inside. It registers with
  // lib/dismiss.ts, so a press in the page or Esc closes it, and opened from the collapsed rail the browser shows the
  // panel at full width over the page while it is open (sidebar.popup, VT-002). Tab stays inside (focus trap); Esc
  // closes and returns focus to the Stash button.
  import { onMount } from 'svelte';
  import { dismissible } from '../../lib/dismiss';
  import { call, onFeatureEvent, send } from '../../lib/store.svelte';
  import StashPanel from './StashPanel.svelte';
  import type { Dropped } from './upload';

  let { button, drop = null, onclose }: { button: HTMLElement; drop?: Dropped | null; onclose: (returnFocus: boolean) => void } = $props();

  let el: HTMLDivElement;
  const subscribe = (fn: (name: string, data: Record<string, unknown>) => void) => {
    const offs = ['stash.changed', 'vault.status'].map((n) => onFeatureEvent(n, (d) => fn(n, d)));
    return () => offs.forEach((off) => off());
  };
  const openVault = (folderId?: string) => {
    void send('tabs.new', { url: folderId === undefined ? 'veyra://vault/#/stash' : `veyra://vault/#/files${folderId ? `/${folderId}` : ''}` });
    onclose(false);
  };

  onMount(() => {
    el.querySelector<HTMLInputElement>('input')?.focus({ preventScroll: true });
    const undismiss = dismissible(() => onclose(false));
    const press = (e: PointerEvent) => {
      const t = e.target as Node;
      if (!el.contains(t) && !button.contains(t)) onclose(false);
    };
    document.addEventListener('pointerdown', press, true);
    return () => {
      undismiss();
      document.removeEventListener('pointerdown', press, true);
    };
  });

  function onKeydown(e: KeyboardEvent): void {
    if (e.key === 'Escape') {
      e.preventDefault();
      e.stopPropagation();
      onclose(true);
    } else if (e.key === 'Tab') {
      const all = [...el.querySelectorAll<HTMLElement>('button:not(:disabled), input, [tabindex="0"]')].filter((x) => x.offsetParent !== null);
      if (!all.length) return;
      const first = all[0]!;
      const last = all[all.length - 1]!;
      if (e.shiftKey && document.activeElement === first) {
        e.preventDefault();
        last.focus();
      } else if (!e.shiftKey && document.activeElement === last) {
        e.preventDefault();
        first.focus();
      }
    }
  }
</script>

<div bind:this={el} class="pop stash-pop" role="dialog" aria-label="Stash" tabindex="-1" onkeydown={onKeydown}>
  <StashPanel {call} {subscribe} layout="popover" initialDrop={drop} onclose={() => onclose(true)} onopenvault={openVault} />
</div>

<style>
  /* A raised sheet opening upwards from the footer and growing from the Stash button (app.css arrival). */
  .stash-pop {
    position: absolute;
    z-index: 20;
    bottom: calc(100% + var(--space-1));
    left: var(--space-1);
    right: var(--space-1);
    display: flex;
    flex-direction: column;
    max-height: min(70vh, calc(100vh - 72px));
    border: var(--border-w) solid var(--border);
    border-radius: var(--radius-lg);
    background-color: var(--glass, var(--surface-raised));
    -webkit-backdrop-filter: var(--glass-blur, none);
    backdrop-filter: var(--glass-blur, none);
    box-shadow:
      var(--edge-highlight, var(--rim)),
      var(--shadow-popover);
    overflow: hidden;
    transform-origin: calc(100% - 96px) 100%;
    --pop-from: 4px;
  }
  .stash-pop:focus-visible {
    outline: none;
  }
  .stash-pop > :global(.stash) {
    flex: 1;
    min-height: 0;
  }
  @media (forced-colors: active) {
    .stash-pop {
      border-color: CanvasText;
    }
  }
  /* The button that opened this, while it is open (in this lazy chunk, so it costs the startup CSS nothing). */
  :global(.stash-btn[aria-expanded='true']) {
    background: var(--surface-pressed);
    color: var(--text-primary);
  }
</style>