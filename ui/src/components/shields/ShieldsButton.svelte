<script lang="ts">
  // Shields indicator for the sidebar navigation row (SHLD-004): the active tab's blocked-request count, dimmed and
  // crossed out while Shields are off for the site. Hidden for pages Shields do not apply to (veyra://, file:, ...)
  // and when the feature is missing. Click: the lazily loaded ShieldsPopover. Data: shields.get + shields.changed
  // (docs/bridge/shields.md).
  import { call, onFeatureEvent, ui } from '../../lib/store.svelte';
  import { parseTab, type TabShields } from './model';

  let t = $state<TabShields | null>(null);
  let open = $state(false);
  let root: HTMLElement | undefined = $state();
  // The popover chunk, loaded on the first open (a component in state rather than {#await}: no await block runtime).
  let Popover = $state.raw<typeof import('./ShieldsPopover.svelte').default | null>(null);
  async function toggle(): Promise<void> {
    Popover ??= (await import('./ShieldsPopover.svelte')).default;
    open = !open;
  }

  async function load(): Promise<void> {
    const id = ui.activeId;
    if (id === null) return void (t = null);
    try {
      const r = parseTab(await call('shields.get', { tabId: id }));
      if (id === ui.activeId) t = r?.tabId === id ? r : null;
    } catch {
      if (id === ui.activeId) t = null; // No shields feature (dev mock) or the tab is gone: stay hidden.
    }
  }

  $effect(() => {
    void ui.nav.url;
    if (ui.connected) void load();
  });
  $effect(() => {
    void ui.activeId;
    open = false;
  });

  let timer: ReturnType<typeof setTimeout> | undefined;
  const later = () => {
    clearTimeout(timer);
    timer = setTimeout(() => void load(), 100);
  };
  $effect(() =>
    onFeatureEvent('shields.changed', (data) => {
      if (data.tabId !== ui.activeId) return;
      const next = t && parseTab(data, t);
      // Only the count changed: apply it. Another page or other site settings: fetch the whole state again.
      if (next && t && next.host === t.host && next.siteEnabled === t.siteEnabled && next.level === t.level) t = next;
      else later();
    }),
  );
  $effect(() => onFeatureEvent('shields.settingsChanged', later));

  function onFocusOut(e: FocusEvent): void {
    if (open && !(e.relatedTarget instanceof Node && root?.contains(e.relatedTarget))) open = false;
  }

  function close(): void {
    open = false;
    root?.querySelector('button')?.focus();
  }

  const off = $derived(!t?.siteEnabled || t.level === 'off');
  const label = $derived(t && (off ? `Shields: off for ${t.host}` : `Shields: ${t.blocked} blocked on ${t.host}`));
</script>

{#if t?.applicable}
  <!-- svelte-ignore a11y_no_static_element_interactions -->
  <div class="sh" bind:this={root} onfocusout={onFocusOut} onkeydown={(e) => e.key === 'Escape' && open && close()}>
    <button class="icon-button" class:off type="button" aria-label={label} title={label} aria-expanded={open} aria-haspopup="dialog" onclick={toggle}>
      <svg width="20" height="20" viewBox="0 0 20 20" aria-hidden="true" focusable="false">
        <path d="M10 2.8l6 2.4v4.3c0 3.7-2.6 6.5-6 7.7c-3.4-1.2-6-4-6-7.7V5.2z" />
        <path class="x" d="M4 16L16 4" />
      </svg>
      <!-- Empty (hidden by CSS) at 0 and while off. -->
      <span class="badge" aria-hidden="true">{off || !t.blocked ? '' : t.blocked > 99 ? '99+' : t.blocked}</span>
    </button>
    {#if open && Popover}
      <Popover data={t} onchange={(n: TabShields) => (t = n)} onclose={close} />
    {/if}
  </div>
{/if}

<style>
  /* Not positioned: the popover spans the navigation row (NavBar's .nav is the positioned ancestor). */
  .sh {
    flex: none;
  }
  button {
    position: relative;
  }
  .off {
    opacity: 0.55;
  }
  button:not(.off) .x,
  .badge:empty {
    display: none;
  }
  svg {
    display: block;
    fill: none;
    stroke: currentColor;
    stroke-width: 1.6;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  .badge {
    position: absolute;
    top: 1px;
    right: 0;
    min-width: 14px;
    padding: 0 3px;
    border-radius: var(--radius-full);
    background: var(--accent);
    box-shadow: 0 0 0 2px var(--bg);
    color: var(--accent-text);
    font-size: 9px;
    font-weight: var(--weight-semibold);
    font-variant-numeric: tabular-nums;
    line-height: 14px;
  }
</style>
