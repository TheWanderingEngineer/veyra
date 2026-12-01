<script lang="ts">
  // "Tabs from other devices" (SYNC-011): a sheet over the sidebar, a lazy chunk mounted by host.svelte.ts (opened
  // from the main menu, the command palette or the command synctabs.show). Lists every other device of the sync
  // account (name, platform, when its tabs were updated) with its windows, groups and tabs, newest device first;
  // devices whose tabs are older than 30 days are folded and dimmed. Click opens the tab here, Ctrl/middle click in
  // the background, Shift+click in a new window; "Open all" per device and per group. A search field filters titles,
  // addresses and group names. Signed out, an unsynced profile or "Open tabs" switched off point to Settings → Sync.
  // Data: synctabs.list + synctabs.changed (docs/bridge/synctabs.md). Esc or a press outside the sidebar closes it.
  import { onMount, tick, untrack } from 'svelte';
  import StatePanel from '../feedback/StatePanel.svelte';
  import { dismissible } from '../../lib/dismiss';
  import { groupColorCss } from '../../lib/groupColorCss';
  import { call, onFeatureEvent, send, ui } from '../../lib/store.svelte';
  import { hueBucket } from '../../lib/url';
  import { iconsByHost, letterOf as letter, openTabs } from './view';
  import {
    ago,
    blocksOf,
    filterDevices,
    hostOf,
    parseList,
    PLATFORM_GLYPH,
    platformKind,
    tabCount,
    tabLabel,
    urlsOfDevice,
    type RemoteDevice,
    type TabsList,
  } from './model';

  let { onclose }: { onclose: (returnFocus: boolean) => void } = $props();

  let data = $state.raw<TabsList | null>(null);
  let failed = $state(false);
  let query = $state('');
  let now = $state(Date.now());
  /** Devices the user folded or unfolded (default: inactive devices folded). */
  let folded = $state<Record<string, boolean>>({});
  let sheet: HTMLElement | undefined = $state();
  let searchEl: HTMLInputElement | undefined = $state();

  async function load(): Promise<void> {
    try {
      data = parseList(await call('synctabs.list'));
      failed = false;
    } catch {
      failed = true;
    }
    now = Date.now();
  }

  $effect(() => onFeatureEvent('synctabs.changed', () => void load()));
  $effect(() => onFeatureEvent('sync.changed', () => void load()));
  $effect(() => {
    if (ui.connected) untrack(load);
  });
  $effect(() => {
    const t = setInterval(() => (now = Date.now()), 30_000);
    return () => clearInterval(t);
  });

  onMount(() => {
    void tick().then(() => searchEl?.focus());
    return dismissible(() => onclose(false));
  });

  const shown = $derived(data ? filterDevices(data.devices, query) : []);
  const searching = $derived(query.trim() !== '');
  const isFolded = (d: RemoteDevice) => !searching && (folded[d.id] ?? d.stale);

  /** The favicon of a tab open here on the same site, if any (synced tabs carry no icons). */
  const icons = $derived(iconsByHost(ui.tabs));
  const iconOf = (url: string): string | null => icons.get(hostOf(url)) ?? null;

  async function open(urls: string[], e?: MouseEvent | KeyboardEvent): Promise<void> {
    if (await openTabs(urls, e)) onclose(false);
  }

  function settings(): void {
    void send('tabs.new', { url: 'veyra://settings/#sync' });
    onclose(false);
  }

  const rows = () => [...(sheet?.querySelectorAll<HTMLElement>('.row, .dhead-btn') ?? [])];

  function onKeydown(e: KeyboardEvent): void {
    const all = rows();
    const i = all.indexOf(document.activeElement as HTMLElement);
    const inSearch = e.target === searchEl;
    let next = -1;
    switch (e.key) {
      case 'Escape':
        e.preventDefault();
        if (query && inSearch) query = '';
        else onclose(true);
        return;
      case 'ArrowDown':
        next = Math.min(all.length - 1, i + 1);
        break;
      case 'ArrowUp':
        if (i <= 0) {
          e.preventDefault();
          searchEl?.focus();
          return;
        }
        next = i - 1;
        break;
      case 'Home':
      case 'End':
        if (inSearch) return;
        next = e.key === 'Home' ? 0 : all.length - 1;
        break;
      default:
        return;
    }
    e.preventDefault();
    all[next]?.focus();
  }

  const DEVICES_GLYPH = 'M3.5 5.5h12v8h-12zM7 17h5M9.5 13.5V17M17.5 8.5h3v10h-3z';
</script>

<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
<div class="sheet" role="dialog" aria-label="Tabs from other devices" tabindex="-1" bind:this={sheet} onkeydown={onKeydown}>
  <header class="head">
    <svg class="hglyph" width="18" height="18" viewBox="0 0 24 24" aria-hidden="true"><path d={DEVICES_GLYPH} /></svg>
    <h2>Tabs from other devices</h2>
    <button type="button" class="icon-btn" aria-label="Close" title="Close (Esc)" onclick={() => onclose(true)}>
      <svg width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M7.5 7.5l9 9M16.5 7.5l-9 9" /></svg>
    </button>
  </header>
  {#if data?.state === 'ok' && data.devices.length}
    <label class="search">
      <svg width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M11 5a6 6 0 1 0 0 12a6 6 0 1 0 0-12zM15.5 15.5L20 20" /></svg>
      <input bind:this={searchEl} bind:value={query} type="search" placeholder="Search tabs" aria-label="Search tabs from other devices" maxlength="256" />
    </label>
  {/if}
  <div class="list">
    {#if failed}
      <StatePanel kind="error" title="Tabs from other devices are unavailable" text="Sync did not answer." action={{ label: 'Try again', run: load }} />
    {:else if !data}
      <StatePanel kind="loading" />
    {:else if data.state === 'signed_out'}
      <StatePanel glyph={DEVICES_GLYPH} title="See your tabs from other devices" text="Sign in to Veyra Sync on this and your other devices, and the tabs open there appear here." action={{ label: 'Open Sync settings', run: settings }} />
    {:else if data.state === 'not_synced'}
      <StatePanel glyph={DEVICES_GLYPH} title="This profile isn't synced" text="Turn on “Sync this profile” in Settings → Sync to see the tabs of your other devices here." action={{ label: 'Open Sync settings', run: settings }} />
    {:else if data.state === 'tabs_off'}
      <StatePanel glyph={DEVICES_GLYPH} title="Open tabs aren't synced" text="Turn on “Open tabs” for this profile in Settings → Sync." action={{ label: 'Open Sync settings', run: settings }} />
    {:else if !data.devices.length}
      <StatePanel glyph={DEVICES_GLYPH} title="No tabs from other devices yet" text="Tabs open in Veyra on your other synced devices appear here a few seconds after they change." />
    {:else if !shown.length}
      <p class="none">No tabs match “{query.trim()}”.</p>
    {:else}
      {#each shown as d (d.id)}
        {@const n = tabCount(d)}
        {@const fold = isFolded(d)}
        <div class="device" class:stale={d.stale}>
          <div class="dhead">
            <button
              type="button"
              class="dhead-btn"
              aria-expanded={!fold}
              title={d.stale ? `${d.name}: not active for more than 30 days` : d.name}
              onclick={() => (folded = { ...folded, [d.id]: !fold })}
            >
              <span class="pglyph"><svg width="18" height="18" viewBox="0 0 24 24" aria-hidden="true"><path d={PLATFORM_GLYPH[platformKind(d.platform)]} /></svg></span>
              <span class="dwords">
                <span class="dname">{d.name}</span>
                <span class="dmeta" title="Tabs updated {ago(d.updated, now)}">{n} {n === 1 ? 'tab' : 'tabs'} · {d.stale ? 'inactive · ' : ''}{ago(d.updated, now)}</span>
              </span>
              <svg class="chev" class:open={!fold} width="12" height="12" viewBox="0 0 24 24" aria-hidden="true"><path d="M9 6l6 6-6 6" /></svg>
            </button>
            {#if !fold && n > 1}
              <button type="button" class="link" title="Open all {n} tabs of {d.name}" onclick={(e) => open(urlsOfDevice(d), e)}>Open all</button>
            {/if}
          </div>
          {#if !fold}
            {#each d.windows as w, wi (wi)}
              {#if d.windows.length > 1}<p class="caption">Window {wi + 1}</p>{/if}
              {#each blocksOf(w) as b (b.key)}
                {#if b.group}
                  <div class="ghead" style:--g={groupColorCss(b.group.color)}>
                    <span class="gdot" aria-hidden="true"></span>
                    <span class="gname">{b.group.title || 'Unnamed group'}</span>
                    <span class="gcount">{b.tabs.length}</span>
                    {#if b.tabs.length > 1}
                      <button type="button" class="link small" title="Open the {b.tabs.length} tabs of this group" onclick={(e) => open(b.tabs.map((t) => t.url), e)}>Open all</button>
                    {/if}
                  </div>
                {/if}
                <ul class:grouped={!!b.group} style:--g={b.group ? groupColorCss(b.group.color) : undefined} aria-label={b.group ? b.group.title || 'Unnamed group' : b.pinned ? 'Pinned tabs' : 'Tabs'}>
                  {#each b.tabs as t, ti (ti)}
                    {@const icon = iconOf(t.url)}
                    <li>
                      <button
                        type="button"
                        class="row"
                        title={`${tabLabel(t)}\n${t.url}`}
                        onclick={(e) => open([t.url], e)}
                        onauxclick={(e) => e.button === 1 && open([t.url], e)}
                        onmousedown={(e) => e.button === 1 && e.preventDefault()}
                      >
                        {#if icon}
                          <img class="fav" src={icon} alt="" width="16" height="16" draggable="false" />
                        {:else}
                          <span class="fav mono mono-{hueBucket(hostOf(t.url) || t.title)}" aria-hidden="true">{letter(t)}</span>
                        {/if}
                        <span class="tname">{tabLabel(t)}</span>
                        {#if t.pinned}<span class="badge" title="Pinned">Pinned</span>{/if}
                        {#if !tabLabel(t).includes(hostOf(t.url))}<span class="thost">{hostOf(t.url)}</span>{/if}
                      </button>
                    </li>
                  {/each}
                </ul>
              {/each}
            {/each}
          {/if}
        </div>
      {/each}
    {/if}
  </div>
</div>

<style>
  .sheet {
    position: absolute;
    inset: 0;
    z-index: 9;
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    padding: var(--space-2) var(--space-2) 0;
    background: var(--bg);
    box-shadow: inset calc(-1 * var(--border-w)) 0 0 var(--border);
    container-type: inline-size;
    animation: enter var(--motion-emphasis) var(--ease-glide) both;
  }
  .sheet:focus-visible {
    outline: none;
  }
  @keyframes enter {
    from {
      opacity: 0;
      transform: translateX(-10px);
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .sheet {
      animation: none;
    }
  }
  .head {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    min-height: 32px;
    padding-left: 6px;
  }
  .hglyph,
  .pglyph svg,
  .search svg,
  .icon-btn svg,
  .chev {
    fill: none;
    stroke: currentColor;
    stroke-width: 1.6;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  .hglyph {
    flex: none;
    color: var(--accent);
  }
  h2 {
    flex: 1;
    min-width: 0;
    margin: 0;
    overflow: hidden;
    font-size: var(--text-base);
    font-weight: var(--weight-semibold);
    letter-spacing: -0.005em;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .icon-btn {
    display: grid;
    place-items: center;
    flex: none;
    width: 28px;
    height: 28px;
    border-radius: var(--radius-md);
    color: var(--text-secondary);
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .icon-btn:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .icon-btn:active {
    background: var(--surface-pressed);
    scale: 0.92;
  }
  .search {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    height: 30px;
    padding: 0 10px;
    border-radius: var(--radius-md);
    background: var(--surface-hover);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    color: var(--text-secondary);
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      box-shadow var(--motion-micro) var(--ease-standard);
  }
  .search:focus-within {
    background: var(--surface);
    box-shadow:
      inset 0 0 0 1.5px var(--focus-ring),
      0 0 0 3px color-mix(in oklab, var(--focus-ring) 24%, transparent);
  }
  input[type='search'] {
    flex: 1;
    min-width: 0;
    border: 0;
    outline: none;
    background: transparent;
    color: var(--text-primary);
    font: inherit;
    font-size: var(--text-md);
    user-select: text;
  }
  .list {
    flex: 1;
    min-height: 0;
    overflow-y: auto;
    margin: 0 calc(-1 * var(--space-2));
    padding: 0 var(--space-2) var(--space-4);
    scrollbar-width: thin;
    scrollbar-color: var(--border-strong) transparent;
  }
  .none {
    margin: var(--space-4) var(--space-2);
    color: var(--text-secondary);
    text-align: center;
  }
  .device {
    padding: var(--space-1) 0;
  }
  .device + .device {
    border-top: var(--border-w) solid var(--border);
  }
  .stale .dhead-btn {
    opacity: 0.7;
  }
  .dhead {
    display: flex;
    align-items: center;
    gap: var(--space-1);
  }
  .dhead-btn {
    display: flex;
    flex: 1;
    min-width: 0;
    align-items: center;
    gap: var(--space-2);
    padding: var(--space-1) var(--space-2);
    border-radius: var(--radius-md);
    text-align: left;
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .dhead-btn:hover,
  .dhead-btn:focus-visible {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant);
  }
  .dhead-btn:focus-visible {
    outline: none;
    box-shadow: inset 0 0 0 var(--focus-w) var(--focus-ring);
  }
  .pglyph {
    display: grid;
    place-items: center;
    flex: none;
    width: 30px;
    height: 30px;
    border-radius: var(--radius-full);
    background: color-mix(in oklab, var(--text-primary) 5%, transparent);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    color: var(--text-secondary);
  }
  .dwords {
    display: flex;
    flex: 1;
    min-width: 0;
    flex-direction: column;
  }
  .dname,
  .dmeta,
  .tname,
  .gname {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .dname {
    color: var(--text-primary);
    font-weight: var(--weight-semibold);
  }
  .dmeta {
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .chev {
    flex: none;
    color: var(--text-secondary);
    transition: transform var(--motion-standard) var(--ease-spring);
  }
  .chev.open {
    transform: rotate(90deg);
  }
  .link {
    flex: none;
    height: 24px;
    padding: 0 var(--space-2);
    border-radius: var(--radius-md);
    color: var(--accent);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
    white-space: nowrap;
  }
  .link.small {
    height: 20px;
    font-size: var(--text-xs);
  }
  .link:hover {
    background: var(--accent-soft);
  }
  .caption {
    margin: var(--space-2) var(--space-2) 2px;
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
  }
  .ghead {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    margin: var(--space-1) 0 0;
    padding: 2px var(--space-2);
    font-size: var(--text-sm);
  }
  .gdot {
    flex: none;
    width: 8px;
    height: 8px;
    border-radius: var(--radius-full);
    background: var(--g, var(--group-grey));
  }
  .gname {
    min-width: 0;
    color: var(--text-primary);
    font-weight: var(--weight-medium);
  }
  .gcount {
    flex: 1;
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  ul {
    margin: 0;
    padding: 0;
    list-style: none;
  }
  ul.grouped {
    margin-left: calc(var(--space-2) + 3px);
    padding-left: var(--space-1);
    border-left: 2px solid color-mix(in oklab, var(--g, var(--group-grey)) 70%, transparent);
  }
  .row {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    width: 100%;
    height: var(--row-h);
    padding: 0 var(--space-2);
    border-radius: var(--radius-md);
    color: var(--text-primary);
    text-align: left;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .row:hover,
  .row:focus-visible {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  .row:active {
    background: var(--surface-pressed);
    scale: 0.985;
  }
  .row:focus-visible {
    outline: none;
    box-shadow: inset 0 0 0 var(--focus-w) var(--focus-ring);
  }
  .fav {
    display: grid;
    place-items: center;
    flex: none;
    width: 16px;
    height: 16px;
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
  .tname {
    flex: 1;
    min-width: 0;
  }
  .thost {
    flex: none;
    max-width: 40%;
    overflow: hidden;
    color: var(--text-secondary);
    font-size: var(--text-xs);
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .badge {
    flex: none;
    padding: 0 5px;
    border-radius: var(--radius-full);
    background: var(--surface-hover);
    color: var(--text-secondary);
    font-size: var(--text-2xs);
  }
  /* Narrow sidebars: the host goes, the title stays. */
  @container (max-width: 240px) {
    .thost {
      display: none;
    }
  }
  @media (forced-colors: active) {
    .gdot {
      background: CanvasText;
    }
  }
</style>
