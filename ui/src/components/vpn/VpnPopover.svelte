<script lang="ts">
  // The VPN badge's popover (VPN-009), lazily loaded by control.svelte.ts on its first open: on/off, the connection's
  // state, and the location picker (favorites, recent, every location by country; a search field once there are
  // many). Picking a location turns the VPN on there. Arrow keys move through the list, Esc closes (focus back on
  // the badge). Contract: docs/bridge/vpn.md.
  import { onMount } from 'svelte';
  import { dismissible } from '../../lib/dismiss';
  import { call, send, ui } from '../../lib/store.svelte';
  import Switch from '../../lib/controls/Switch.svelte';
  import Flag from '../../lib/vpn/Flag.svelte';
  import { countryName } from '../../lib/vpn/countries';
  import { parseList, parseStatus, placeText, stateText, type Location, type LocationList, type Status } from '../../lib/vpn/model';

  interface Props {
    status: Status;
    onstatus: (s: Status) => void;
    onclose: (returnFocus: boolean) => void;
  }
  let { status, onstatus, onclose }: Props = $props();

  let panel: HTMLElement;
  let list = $state.raw<LocationList | null>(null);
  let query = $state('');
  let busy = $state(false);
  let message = $state('');
  const text = (e: unknown) => (e instanceof Error ? e.message : String(e));
  const isPrivate = ui.private;
  const target = $derived(isPrivate ? status.private : status.normal);
  const on = $derived(status.enabled && target.on);
  const covered = $derived(isPrivate ? status.scope !== 'normal' : status.scope !== 'private');
  const lineText = $derived.by(() => {
    if (!on) return status.enabled && !covered ? `Not used in ${isPrivate ? 'private' : 'normal'} windows` : 'Off';
    const bits = [stateText(target)];
    if (target.country || target.name) bits.push(placeText(target.country, target.city, target.name, countryName));
    if (target.state === 'connected' && target.rtt) bits.push(`${target.rtt} ms`);
    return bits.join(' · ');
  });
  const current = $derived(
    isPrivate ? (list?.privateLocation || list?.location || '') : (list?.location ?? ''),
  );
  const place = (l: Location) => placeText(l.country, l.city, '', countryName) || 'Country not set';

  onMount(() => {
    void call('vpn.list').then(
      (r) => (list = parseList(r)),
      () => (message = 'The VPN list is not available.'),
    );
    void call('vpn.watch').catch(() => {});
    (panel.querySelector<HTMLElement>('input[type="search"]') ?? panel.querySelector<HTMLElement>('[role="switch"], input') ?? panel).focus();
    return dismissible(() => onclose(false));
  });

  async function run(args: Record<string, unknown>): Promise<void> {
    busy = true;
    message = '';
    try {
      onstatus(parseStatus(await call('vpn.set', args)));
      list = parseList(await call('vpn.list'));
    } catch (e) {
      message = text(e);
    } finally {
      busy = false;
    }
  }

  function pick(l: Location): void {
    const usePrivate = isPrivate && status.defaultProfile;
    void run(usePrivate ? { privateLocation: l.id, enabled: true } : { location: l.id, enabled: true });
  }

  function settings(): void {
    void send('tabs.new', { url: 'veyra://settings/#vpn' });
    onclose(false);
  }

  const words = $derived(query.trim().toLowerCase().split(/\s+/).filter(Boolean));
  const matches = (l: Location) => {
    const hay = `${l.name} ${l.city} ${countryName(l.country)} ${l.country}`.toLowerCase();
    return words.every((w) => hay.includes(w));
  };
  const byPlace = (a: Location, b: Location) =>
    countryName(a.country || 'ZZ').localeCompare(countryName(b.country || 'ZZ')) || a.name.localeCompare(b.name, undefined, { numeric: true });
  const groups = $derived.by(() => {
    const all = (list?.locations ?? []).filter(matches);
    if (words.length) return [{ title: '', items: [...all].sort(byPlace) }];
    const favorites = all.filter((l) => l.favorite).sort(byPlace);
    const recent = all
      .filter((l) => !l.favorite && l.lastUsed)
      .sort((a, b) => b.lastUsed - a.lastUsed)
      .slice(0, 3);
    const shown = new Set([...favorites, ...recent].map((l) => l.id));
    const rest = all.filter((l) => !shown.has(l.id)).sort(byPlace);
    return [
      { title: 'Favorites', items: favorites },
      { title: 'Recent', items: recent },
      { title: favorites.length || recent.length ? 'All locations' : '', items: rest },
    ].filter((g) => g.items.length);
  });

  function onKeydown(e: KeyboardEvent): void {
    if (e.key === 'Escape') {
      e.preventDefault();
      e.stopPropagation();
      onclose(true);
      return;
    }
    if (e.key !== 'ArrowDown' && e.key !== 'ArrowUp') return;
    const items = Array.from(panel.querySelectorAll<HTMLElement>('.opt'));
    if (!items.length) return;
    e.preventDefault();
    const at = items.indexOf(document.activeElement as HTMLElement);
    const next = at < 0 ? (e.key === 'ArrowDown' ? 0 : items.length - 1) : (at + (e.key === 'ArrowDown' ? 1 : -1) + items.length) % items.length;
    items[next]?.focus();
  }
</script>

<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
<div class="vpn-pop" role="dialog" aria-labelledby="vpn-pop-title" tabindex="-1" bind:this={panel} onkeydown={onKeydown} data-state={on ? target.state : 'off'}>
  <div class="head">
    <Flag code={on ? target.country : ''} size={24} />
    <div class="titles">
      <h2 id="vpn-pop-title">VPN{isPrivate ? ' · private windows' : ''}</h2>
      <p class="line" aria-live="polite">
        <i class="dot" aria-hidden="true"></i>
        <span class="txt" title={lineText}>{lineText}</span>
      </p>
    </div>
    <Switch small checked={status.enabled} disabled={busy} label="Use the VPN" onchange={(v) => void run({ enabled: v })} />
  </div>

  {#if on && (target.state === 'failed' || target.state === 'reconnecting') && target.error}
    <div class="problem" role="status">
      <span>{target.error}</span>
      <button type="button" class="mini" onclick={() => void call('vpn.reconnect').catch(() => {})}>Try again</button>
    </div>
  {/if}
  {#if isPrivate && !status.defaultProfile}
    <p class="note">Private windows follow your Default profile's VPN settings.</p>
  {/if}

  {#if (list?.locations.length ?? 0) > 6}
    <input class="search" type="search" placeholder="Search countries and cities" aria-label="Search locations" aria-controls="vpn-pop-list" bind:value={query} />
  {/if}

  <div class="list" id="vpn-pop-list">
    {#if !list}
      <p class="note">{message || 'Loading…'}</p>
    {:else if !groups.length}
      <p class="note">{query ? 'No location matches.' : 'No locations yet.'}</p>
    {:else}
      {#each groups as g (g.title)}
        {#if g.title}<h3>{g.title}</h3>{/if}
        <ul role="list">
          {#each g.items as l (l.id)}
            {@const chosen = l.id === current}
            <li>
              <button type="button" class="opt" class:chosen aria-current={chosen ? 'true' : undefined} disabled={busy} onclick={() => pick(l)}>
                <Flag code={l.country} size={20} />
                <span class="names">
                  <span class="name">{l.name}</span>
                  <span class="place">{place(l)}</span>
                </span>
                {#if l.rtt}<span class="rtt">{l.rtt} ms</span>{/if}
                <svg class="tick" width="14" height="14" viewBox="0 0 16 16" aria-hidden="true"><path d="M3.5 8.5 6.5 11.5 12.5 4.5" /></svg>
              </button>
            </li>
          {/each}
        </ul>
      {/each}
    {/if}
  </div>

  {#if message && list}<p class="note warn" role="alert">{message}</p>{/if}

  <div class="more">
    <button type="button" onclick={settings}>VPN settings</button>
  </div>
</div>

<style>
  .vpn-pop {
    position: absolute;
    z-index: 10;
    top: calc(100% + var(--space-1));
    right: 0;
    left: 0;
    display: grid;
    grid-template-columns: minmax(0, 1fr);
    gap: var(--space-2);
    max-width: 320px;
    margin-left: auto;
    padding: var(--space-3) var(--space-3) var(--space-1);
    border: var(--border-w) solid var(--border);
    border-radius: var(--radius-lg);
    background: var(--surface-raised);
    box-shadow: var(--rim), var(--shadow-popover);
    animation: vpn-in var(--motion-standard) var(--ease-spring);
  }
  @keyframes vpn-in {
    from {
      opacity: 0;
      translate: 0 -4px;
    }
  }
  .vpn-pop:focus-visible {
    outline: none;
  }
  .head {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    padding: 0 2px;
  }
  .titles {
    flex: 1;
    min-width: 0;
  }
  h2 {
    margin: 0;
    font-size: var(--text-base);
    font-weight: var(--weight-semibold);
    letter-spacing: -0.005em;
  }
  .line {
    display: flex;
    align-items: center;
    gap: 6px;
    margin: 1px 0 0;
    overflow: hidden;
    color: var(--text-secondary);
    font-size: var(--text-xs);
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .txt {
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
  }
  .dot {
    flex: none;
    width: 6px;
    height: 6px;
    border-radius: var(--radius-full);
    background: var(--text-secondary);
    opacity: 0.5;
  }
  [data-state='connected'] .dot {
    background: var(--success, #2f9e6e);
    opacity: 1;
  }
  [data-state='connecting'] .dot,
  [data-state='reconnecting'] .dot {
    background: var(--warning);
    opacity: 1;
    animation: vpn-pulse 1.1s var(--ease-standard) infinite alternate;
  }
  [data-state='failed'] .dot {
    background: var(--danger);
    opacity: 1;
  }
  @keyframes vpn-pulse {
    to {
      opacity: 0.35;
    }
  }
  .problem {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    padding: var(--space-2) var(--space-2) var(--space-2) var(--space-3);
    border-radius: var(--radius-md);
    background: color-mix(in oklab, var(--danger) 10%, transparent);
    color: var(--text-primary);
    font-size: var(--text-xs);
    line-height: 1.4;
  }
  .problem span {
    flex: 1;
  }
  .mini {
    flex: none;
    min-height: 24px;
    padding: 0 8px;
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-sm);
    background: var(--surface-raised);
    font-size: var(--text-xs);
  }
  .note {
    margin: 0;
    padding: 0 2px;
    color: var(--text-secondary);
    font-size: var(--text-xs);
    line-height: 1.4;
  }
  .note.warn {
    color: var(--danger);
  }
  .search {
    height: 30px;
    padding: 0 10px;
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    outline: none;
    background: var(--surface);
    color: var(--text-primary);
    font: inherit;
    font-size: var(--text-sm);
  }
  .search:focus-visible {
    box-shadow: 0 0 0 2px var(--focus-ring);
  }
  .list {
    max-height: min(340px, calc(100vh - 220px));
    margin: 0 calc(-1 * var(--space-2));
    padding: 0 var(--space-1);
    overflow-y: auto;
    overscroll-behavior: contain;
  }
  h3 {
    margin: var(--space-2) 0 2px;
    padding: 0 var(--space-2);
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
  }
  ul {
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .opt {
    display: flex;
    align-items: center;
    gap: 10px;
    width: 100%;
    min-height: 40px;
    padding: 4px var(--space-2);
    border: 0;
    border-radius: var(--radius-md);
    background: transparent;
    color: var(--text-primary);
    text-align: start;
    cursor: pointer;
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .opt:hover:not(:disabled),
  .opt:focus-visible {
    outline: none;
    background: var(--surface-hover);
  }
  .opt:focus-visible {
    box-shadow: inset 0 0 0 1.5px var(--focus-ring);
  }
  .opt.chosen {
    background: color-mix(in oklab, var(--accent) 10%, transparent);
  }
  .names {
    display: grid;
    flex: 1;
    min-width: 0;
  }
  .name,
  .place {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .name {
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
  }
  .place {
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .rtt {
    flex: none;
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
  }
  .tick {
    flex: none;
    fill: none;
    stroke: var(--accent);
    stroke-width: 2;
    stroke-linecap: round;
    stroke-linejoin: round;
    visibility: hidden;
  }
  .chosen .tick {
    visibility: visible;
  }
  .more {
    display: grid;
    margin: 0 calc(-1 * var(--space-2));
    padding-top: var(--space-1);
    border-top: var(--border-w) solid var(--border);
  }
  .more button {
    display: flex;
    align-items: center;
    min-height: 30px;
    padding: 0 10px;
    border: 0;
    border-radius: var(--radius-md);
    background: transparent;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    text-align: start;
    cursor: pointer;
  }
  .more button:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  @media (prefers-reduced-motion: reduce) {
    .vpn-pop,
    .dot {
      animation: none;
    }
  }
</style>
