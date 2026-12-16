<script lang="ts">
  // The address field's reading buttons (RL-001, PG-006), a lazy chunk mounted by host.ts into AddressBar's
  // [data-readinglist-slot]: "Reader view" while the active tab's page has an article (or leave it while the tab
  // shows the reader), and "Add to reading list" / "In your reading list" for pages that can be saved. Follows
  // readinglist.tab (docs/bridge/readinglist.md); hidden while the address field is focused (AddressBar.svelte).
  import { call, onFeatureEvent, ui } from '../../lib/store.svelte';
  import { toast } from '../../lib/toast';
  import { keysOf } from '../../lib/commandKeys.svelte';
  import { parseTabState, type TabReaderState } from './model';

  let { initial }: { initial: Map<number, TabReaderState> } = $props();

  // svelte-ignore state_referenced_locally
  let states = $state.raw(new Map(initial));
  let pulse = $state(false);

  $effect(() =>
    onFeatureEvent('readinglist.tab', (d) => {
      const s = parseTabState(d);
      if (!s) return;
      const before = states.get(s.tabId);
      states = new Map(states).set(s.tabId, s);
      // A short confirmation on the button when the active page was just saved.
      if (s.tabId === ui.activeId && s.saved && before && !before.saved) {
        pulse = true;
        setTimeout(() => (pulse = false), 700);
      }
    }),
  );
  // Closed tabs drop out.
  $effect(() => {
    const ids = new Set(ui.tabs.map((t) => t.id));
    if ([...states.keys()].some((id) => !ids.has(id))) states = new Map([...states].filter(([id]) => ids.has(id)));
  });

  const st = $derived(ui.activeId === null ? undefined : states.get(ui.activeId));
  const mac = /mac/i.test(navigator.platform);
  // KEY-002: the user's own keys once known.
  const readerKey = $derived(keysOf('readinglist.reader', { text: mac ? '⌥⌘R' : 'F9', aria: '' })?.text);
  const saveKey = $derived(keysOf('readinglist.add', { text: mac ? '⇧⌘D' : 'Ctrl+Shift+D', aria: '' })?.text);

  async function toggleReader(): Promise<void> {
    if (!st) return;
    try {
      await call('readinglist.toggleReader', { tabId: st.tabId });
    } catch {
      toast('The page is still loading. Try again in a moment.');
    }
  }

  async function save(): Promise<void> {
    if (!st) return;
    if (st.saved) {
      document.dispatchEvent(new Event('veyra:reading-list'));
      return;
    }
    try {
      await call('readinglist.add', { tabId: st.tabId });
    } catch {
      toast('Could not add the page to the reading list', { kind: 'error' });
    }
  }
</script>

{#if st && (st.readerable || st.reader)}
  <button
    type="button"
    class="rc"
    class:on={st.reader}
    aria-pressed={st.reader}
    aria-label={st.reader ? 'Leave reader view' : 'Reader view'}
    title={(st.reader ? 'Leave reader view' : `Reader view${st.minutes ? ` · ${st.minutes} min read` : ''}`) + (readerKey ? ` (${readerKey})` : '')}
    onclick={toggleReader}
  >
    <!-- An open book. -->
    <svg width="16" height="16" viewBox="0 0 24 24" aria-hidden="true"><path d="M12 6.5C10 5 7.5 4.5 4 4.8v12.7c3.5-.3 6 .2 8 1.7 2-1.5 4.5-2 8-1.7V4.8c-3.5-.3-6 .2-8 1.7zM12 6.5v12.7" /></svg>
  </button>
{/if}
{#if st && (st.canSave || st.saved) && !ui.private}
  <button
    type="button"
    class="rc"
    class:on={st.saved}
    class:pulse
    aria-label={st.saved ? 'In your reading list' : 'Add to reading list'}
    title={st.saved ? 'In your reading list (show it)' : `Add to reading list${saveKey ? ` (${saveKey})` : ''}`}
    onclick={save}
  >
    <svg width="16" height="16" viewBox="0 0 24 24" aria-hidden="true">
      <path class="mark" d="M7 4.5h10a1 1 0 0 1 1 1v14l-6-3.6-6 3.6v-14a1 1 0 0 1 1-1z" />
      {#if !st.saved}<path d="M12 8.5v5M9.5 11h5" />{/if}
    </svg>
  </button>
{/if}

<style>
  .rc {
    display: grid;
    place-items: center;
    flex: none;
    width: 24px;
    height: 24px;
    border-radius: var(--radius-sm);
    color: var(--text-secondary);
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .rc:hover {
    background: var(--surface-pressed);
    color: var(--text-primary);
  }
  .rc:active {
    scale: 0.9;
  }
  .rc.on {
    color: var(--accent);
  }
  svg {
    fill: none;
    stroke: currentColor;
    stroke-width: 1.7;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  .rc.on .mark {
    fill: currentColor;
  }
  .rc.pulse {
    animation: pulse 600ms var(--ease-spring);
  }
  @keyframes pulse {
    40% {
      scale: 1.25;
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .rc.pulse {
      animation: none;
    }
  }
</style>
