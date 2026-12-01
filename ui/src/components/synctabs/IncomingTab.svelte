<script lang="ts">
  // A tab sent to this device (SYNC-012): a calm card above the sidebar footer, shown only in the profile's active
  // window, never taking the focus. "Tab from <device>", the page title and site, Open and Dismiss; several wait in
  // a queue ("1 of 3", oldest first, "Open all"). Opening or dismissing deletes the message on the server
  // (synctabs.openReceived / synctabs.dismissReceived, docs/bridge/synctabs.md). A lazy chunk, mounted by host.ts
  // with the first tab; then it follows synctabs.received itself (empty: nothing is shown).
  import { untrack } from 'svelte';
  import { call, onFeatureEvent, ui } from '../../lib/store.svelte';
  import { toast } from '../../lib/toast';
  import { hueBucket, isImageDataUrl } from '../../lib/url';
  import { ago, hostOf, parseReceived, PLATFORM_GLYPH, platformKind, showsReceived, tabLabel, type ReceivedTab } from './model';

  let { initial }: { initial: ReceivedTab[] } = $props();

  let items = $state.raw<ReceivedTab[]>(untrack(() => initial));
  let seq = 0;
  async function refresh(): Promise<void> {
    const mine = ++seq;
    let next: ReceivedTab[] = [];
    try {
      const r = parseReceived(await call('synctabs.received'));
      if (showsReceived(r)) next = r.items;
    } catch {
      /* Signed out or sync stopped: nothing to show. */
    }
    if (mine === seq) items = next;
  }
  $effect(() => onFeatureEvent('synctabs.received', () => void refresh()));

  const item = $derived(items[0]);
  const n = $derived(items.length);
  let now = $state(Date.now());
  $effect(() => {
    const t = setInterval(() => (now = Date.now()), 30_000);
    return () => clearInterval(t);
  });

  const iconOf = (url: string): string | null => {
    const host = hostOf(url);
    const icon = host ? (ui.tabs.find((t) => hostOf(t.url) === host && isImageDataUrl(t.favicon))?.favicon ?? null) : null;
    return isImageDataUrl(icon) ? icon : null;
  };

  async function act(t: ReceivedTab, open: boolean, background = false): Promise<void> {
    items = items.filter((x) => x.id !== t.id); // At once; the browser confirms with synctabs.received.
    try {
      await call(open ? 'synctabs.openReceived' : 'synctabs.dismissReceived', open ? { id: t.id, background } : { id: t.id });
    } catch (e) {
      toast(`Could not ${open ? 'open' : 'dismiss'} the tab (${e instanceof Error ? e.message : String(e)})`, { kind: 'error' });
    }
  }

  async function openAll(): Promise<void> {
    const all = items;
    for (let i = all.length - 1; i >= 0; i--) await act(all[i]!, true, i !== 0);
  }

  const onOpen = (e: MouseEvent) => item && act(item, true, e.ctrlKey || e.metaKey || e.button === 1);
</script>

{#if item}
  {@const icon = iconOf(item.url)}
  <div class="incoming" role="status" aria-live="polite" aria-label="Tab sent from {item.from || 'another device'}">
    <div class="top">
      <svg class="pglyph" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d={PLATFORM_GLYPH[platformKind(item.platform)]} /></svg>
      <span class="from">Tab from <b>{item.from || 'another device'}</b></span>
      <span class="when">{ago(item.sent, now)}</span>
      {#if n > 1}<span class="count" title="{n} tabs were sent to this device">1 of {n}</span>{/if}
    </div>
    <button
      type="button"
      class="page"
      title={`${tabLabel(item)}\n${item.url}`}
      onclick={onOpen}
      onauxclick={(e) => e.button === 1 && onOpen(e)}
      onmousedown={(e) => e.button === 1 && e.preventDefault()}
    >
      {#if icon}
        <img class="fav" src={icon} alt="" width="16" height="16" draggable="false" />
      {:else}
        <span class="fav mono mono-{hueBucket(hostOf(item.url) || item.title)}" aria-hidden="true">{[...(hostOf(item.url) || '·')][0]!.toUpperCase()}</span>
      {/if}
      <span class="words">
        <span class="title">{tabLabel(item)}</span>
        <span class="host">{hostOf(item.url)}</span>
      </span>
    </button>
    <div class="actions">
      <button type="button" class="btn primary" onclick={onOpen}>Open</button>
      <button type="button" class="btn" onclick={() => act(item, false)}>Dismiss</button>
      {#if n > 1}<button type="button" class="link" onclick={openAll}>Open all {n}</button>{/if}
    </div>
  </div>
{/if}

<style>
  .incoming {
    position: absolute;
    right: var(--space-2);
    bottom: 52px; /* Above the footer (44 px). */
    left: var(--space-2);
    z-index: 11;
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    padding: 10px var(--space-2) var(--space-2);
    border: var(--border-w) solid var(--border);
    border-radius: var(--radius-lg);
    background: var(--surface-raised);
    box-shadow: var(--rim), var(--shadow-popover);
    animation: rise var(--motion-emphasis) var(--ease-spring) both;
  }
  @keyframes rise {
    from {
      opacity: 0;
      transform: translateY(12px) scale(0.97);
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .incoming {
      animation: none;
    }
  }
  .top {
    display: flex;
    align-items: center;
    gap: var(--space-1);
    min-width: 0;
    padding: 0 var(--space-1);
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .pglyph {
    flex: none;
    fill: none;
    stroke: var(--accent);
    stroke-width: 1.8;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  .from {
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .from b {
    color: var(--text-primary);
    font-weight: var(--weight-semibold);
  }
  .when {
    flex: none;
  }
  .when::before {
    content: '·';
    margin-right: var(--space-1);
  }
  .count {
    flex: none;
    margin-left: auto;
    padding: 0 6px;
    border-radius: var(--radius-full);
    background: var(--surface-hover);
    font-weight: var(--weight-medium);
  }
  .page {
    display: flex;
    align-items: flex-start;
    gap: var(--space-2);
    padding: 6px var(--space-1);
    border-radius: var(--radius-md);
    text-align: left;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .page:hover,
  .page:focus-visible {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  .page:active {
    background: var(--surface-pressed);
    scale: 0.985;
  }
  .page:focus-visible {
    outline: none;
    box-shadow: inset 0 0 0 var(--focus-w) var(--focus-ring);
  }
  .fav {
    display: grid;
    place-items: center;
    flex: none;
    width: 16px;
    height: 16px;
    margin-top: 1px;
    border-radius: var(--radius-sm);
  }
  .mono {
    font-size: var(--text-2xs);
    font-weight: var(--weight-semibold);
    line-height: 1;
  }
  .mono-0 { background: var(--mono-0-bg); color: var(--mono-0-fg); }
  .mono-1 { background: var(--mono-1-bg); color: var(--mono-1-fg); }
  .mono-2 { background: var(--mono-2-bg); color: var(--mono-2-fg); }
  .mono-3 { background: var(--mono-3-bg); color: var(--mono-3-fg); }
  .mono-4 { background: var(--mono-4-bg); color: var(--mono-4-fg); }
  .mono-5 { background: var(--mono-5-bg); color: var(--mono-5-fg); }
  .words {
    display: flex;
    flex: 1;
    min-width: 0;
    flex-direction: column;
  }
  .title {
    display: -webkit-box;
    overflow: hidden;
    color: var(--text-primary);
    font-weight: var(--weight-medium);
    line-height: 1.3;
    -webkit-box-orient: vertical;
    -webkit-line-clamp: 2;
    line-clamp: 2;
  }
  .host {
    overflow: hidden;
    color: var(--text-secondary);
    font-size: var(--text-xs);
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .actions {
    display: flex;
    align-items: center;
    gap: var(--space-1);
  }
  .btn {
    height: 28px;
    padding: 0 var(--space-3);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    background: var(--surface-raised);
    color: var(--text-primary);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      filter var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .btn:hover {
    background: color-mix(in oklab, var(--surface-raised), var(--text-primary) 5%);
  }
  .btn:active {
    scale: 0.97;
  }
  .btn.primary {
    border-color: transparent;
    background: var(--accent);
    color: var(--accent-text);
    font-weight: var(--weight-medium);
  }
  .btn.primary:hover {
    background: var(--accent);
    filter: brightness(1.08);
  }
  .link {
    margin-left: auto;
    height: 28px;
    padding: 0 var(--space-2);
    border-radius: var(--radius-md);
    color: var(--accent);
    font-weight: var(--weight-medium);
    font-size: var(--text-sm);
    white-space: nowrap;
  }
  .link:hover {
    background: var(--accent-soft);
  }
  @media (forced-colors: active) {
    .incoming {
      border-color: CanvasText;
    }
  }
</style>
