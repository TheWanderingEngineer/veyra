<script lang="ts">
  // Downloads indicator for the sidebar navigation row (DL-005). Shown only while a download is running or one
  // finished in the last 24 hours; a ring shows the overall progress of running downloads. Click: a popover with
  // the latest downloads. The popover and the full item model are a lazily loaded chunk, so this always-loaded
  // part only keeps the few numbers it needs. Data: downloads.list + downloads.changed (docs/bridge/downloads.md).
  import { call, onFeatureEvent, ui } from '../../lib/store.svelte';

  interface Lite {
    id: number;
    active: boolean;
    total: number;
    received: number;
    time: number; // End time, or start time while running.
  }

  const RECENT_MS = 24 * 3600_000;
  const C = 2 * Math.PI * 8; // Ring circumference (r = 8).

  let items: Lite[] = $state.raw([]);
  let open = $state(false);
  let now = $state(Date.now());
  let root: HTMLElement | undefined = $state();
  // The popover chunk, loaded on the first open (a component in state rather than {#await}: no await block runtime).
  let Popover = $state.raw<typeof import('./DownloadsPopover.svelte').default | null>(null);
  async function toggle(): Promise<void> {
    Popover ??= (await import('./DownloadsPopover.svelte')).default;
    open = !open;
  }

  const n = (v: unknown) => (typeof v === 'number' && Number.isFinite(v) ? v : 0);
  function lite(v: unknown): Lite | null {
    if (typeof v !== 'object' || v === null) return null;
    const o = v as Record<string, unknown>;
    if (typeof o.id !== 'number' || typeof o.state !== 'string') return null;
    return {
      id: o.id,
      active: o.state === 'in_progress' || o.state === 'paused',
      total: n(o.totalBytes),
      received: n(o.receivedBytes),
      time: n(o.endTime) || n(o.startTime),
    };
  }
  const lites = (v: unknown) => (Array.isArray(v) ? v.map(lite).filter((x): x is Lite => x !== null) : []);

  async function load(): Promise<void> {
    try {
      items = lites(((await call('downloads.list', { limit: 20 })) as { items?: unknown }).items);
    } catch {
      /* No downloads feature (dev mock): stay hidden. */
    }
  }

  $effect(() => {
    if (ui.connected) void load();
  });

  let reload: ReturnType<typeof setTimeout> | undefined;
  $effect(() =>
    onFeatureEvent('downloads.changed', (data) => {
      const removed = Array.isArray(data.removed) ? data.removed : [];
      const changed = lites(data.items);
      const ids = new Set([...removed, ...changed.map((x) => x.id)]);
      items = [...changed, ...items.filter((x) => !ids.has(x.id))].sort((a, b) => b.id - a.id).slice(0, 20);
      now = Date.now();
      // Private downloads are not broadcast with details: private windows list them again.
      if (data.privateChanged === true) {
        clearTimeout(reload);
        reload = setTimeout(() => void load(), 300);
      }
    }),
  );

  // "Recent" expires: re-evaluate every minute.
  $effect(() => {
    const t = setInterval(() => (now = Date.now()), 60_000);
    return () => clearInterval(t);
  });

  const shown = $derived(items.some((x) => x.active || now - x.time < RECENT_MS));
  const active = $derived(items.filter((x) => x.active));
  // Overall progress of running downloads with a known size; null: unknown (spinning arc).
  const progress = $derived.by(() => {
    let done = 0;
    let total = 0;
    for (const x of active) {
      if (x.total > 0) {
        done += x.received;
        total += x.total;
      }
    }
    return total > 0 ? Math.min(1, done / total) : null;
  });

  $effect(() => {
    if (!shown) open = false;
  });

  function onFocusOut(e: FocusEvent): void {
    if (open && !(e.relatedTarget instanceof Node && root?.contains(e.relatedTarget))) open = false;
  }

  function close(): void {
    open = false;
    root?.querySelector('button')?.focus();
  }

  const label = $derived(
    active.length ? `Downloads: ${active.length} running${progress === null ? '' : `, ${Math.round(progress * 100)}%`}` : 'Downloads',
  );
</script>

{#if shown}
  <!-- svelte-ignore a11y_no_static_element_interactions -->
  <div class="dl" bind:this={root} onfocusout={onFocusOut} onkeydown={(e) => e.key === 'Escape' && open && close()}>
    <button class="icon-button" type="button" aria-label={label} title={label} aria-expanded={open} aria-haspopup="dialog" onclick={toggle}>
      <svg width="20" height="20" viewBox="0 0 20 20" aria-hidden="true" focusable="false">
        {#if active.length}
          <circle class="track" cx="10" cy="10" r="8" />
          <circle class="arc" class:spin={progress === null} cx="10" cy="10" r="8" stroke-dasharray="{(progress ?? 0.25) * C} {C}" />
        {/if}
        <path d={active.length ? 'M10 6.5v6M7.5 10.5L10 13l2.5-2.5' : 'M10 3.5v9M6.5 9L10 12.5L13.5 9M4.5 16h11'} />
      </svg>
    </button>
    {#if open && Popover}
      <Popover onclose={close} />
    {/if}
  </div>
{/if}

<style>
  /* Not positioned: the popover spans the navigation row (NavBar's .nav is the positioned ancestor). */
  .dl {
    flex: none;
  }
  svg {
    display: block;
    fill: none;
    stroke: currentColor;
    stroke-width: 1.6;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  .track {
    stroke: var(--border-strong);
    stroke-width: 2;
  }
  .arc {
    stroke: var(--accent);
    stroke-width: 2;
    transform: rotate(-90deg);
    transform-origin: 10px 10px;
  }
  .spin {
    animation: spin 1.2s steps(15) infinite; /* Stepped while a download runs: see Favicon.svelte. */
  }
  @keyframes spin {
    to {
      transform: rotate(270deg);
    }
  }
</style>
