<script lang="ts">
  // A widget's settings (WRK-005): a sheet at the window's inline end. Every change applies at once (and can be undone
  // on the page with Ctrl/Cmd+Z); text fields apply when they are left or Enter is pressed. Live widgets name where
  // they connect. "Watch a page" has its own part (WatchSetup.svelte, a further lazy chunk: loading the page and
  // picking what to watch).
  import { onMount, type Component } from 'svelte';
  import WIcon from './WIcon.svelte';
  import './icons-more';
  import KIcon from './KIcon.svelte';
  import { newId, SPECS, type Cfg, type Widget, type WidgetType } from './model';
  import { webUrl, timeZone } from './schema';
  import { ABOUT } from './about';
  import { CURRENCIES, geocodeUrl, parseGeocode, type Place } from './services';
  import { FEED_PRESETS } from './feed';
  import { fetchJson, FetchError, hostOf } from './live';

  let {
    widget,
    update,
    rename,
    onremove,
    onclose,
  }: {
    widget: Widget;
    update: (patch: Cfg, undo?: boolean) => void;
    rename: (name: string) => void;
    onremove: () => void;
    onclose: () => void;
  } = $props();

  let dialog: HTMLDialogElement;
  const type = $derived(widget.type as WidgetType);
  const spec = $derived(SPECS[type]);
  const c = $derived(widget.cfg);
  // eslint-disable-next-line @typescript-eslint/no-explicit-any
  let WatchSetup = $state.raw<Component<any> | null>(null);

  onMount(() => {
    dialog.showModal();
    if (widget.type === 'watch') void import('./WatchSetup.svelte').then((m) => (WatchSetup = m.default));
  });

  const val = (e: Event) => (e.currentTarget as HTMLInputElement).value;
  const checked = (e: Event) => (e.currentTarget as HTMLInputElement).checked;
  const onEnter = (e: KeyboardEvent) => e.key === 'Enter' && (e.currentTarget as HTMLInputElement).blur();
  const arr = <T,>(v: unknown) => (Array.isArray(v) ? (v as T[]) : []);
  const s = (v: unknown) => (typeof v === 'string' ? v : '');
  const n = (v: unknown, d: number) => (typeof v === 'number' ? v : d);

  // ---------------------------------------------------------------- clock
  const zones = (() => {
    try {
      return (Intl as unknown as { supportedValuesOf(k: string): string[] }).supportedValuesOf('timeZone');
    } catch {
      return [] as string[];
    }
  })();
  const zoneLabel = (tz: string) => tz.split('/').pop()!.replace(/_/g, ' ');
  type Zone = { label: string; tz: string };
  function setZone(i: number, patch: Partial<Zone>) {
    const list = arr<Zone>(c.zones).map((z, k) => (k === i ? { ...z, ...patch } : z));
    update({ zones: list });
  }
  let newZone = $state('');
  function addZone() {
    const tz = timeZone(newZone.trim());
    if (!tz || arr<Zone>(c.zones).length >= 8) return;
    update({ zones: [...arr<Zone>(c.zones), { label: zoneLabel(tz), tz }] });
    newZone = '';
  }

  // ---------------------------------------------------------------- countdown
  const datePart = $derived(s(c.target).slice(0, 10));
  const timePart = $derived(s(c.target).slice(11, 16) || '00:00');

  // ---------------------------------------------------------------- links
  type Link = { id: string; url: string; title: string; icon: string };
  let linkUrl = $state('');
  let linkTitle = $state('');
  let linkError = $state('');
  function addLink(e: Event) {
    e.preventDefault();
    const url = webUrl(linkUrl);
    if (!url) {
      linkError = 'Type a web address, like example.com';
      return;
    }
    linkError = '';
    update({ items: [...arr<Link>(c.items), { id: newId(), url, title: linkTitle.trim() || hostOf(url), icon: '' }] });
    linkUrl = '';
    linkTitle = '';
  }
  function setLink(i: number, patch: Partial<Link>) {
    update({ items: arr<Link>(c.items).map((l, k) => (k === i ? { ...l, ...patch } : l)) });
  }
  function moveLink(i: number, by: number) {
    const list = [...arr<Link>(c.items)];
    const j = i + by;
    if (j < 0 || j >= list.length) return;
    [list[i], list[j]] = [list[j]!, list[i]!];
    update({ items: list });
  }

  // ---------------------------------------------------------------- feed
  type Source = 'url' | 'subreddit' | 'youtube' | 'github';
  let source = $state<Source>('url');
  let sourceText = $state('');
  $effect(() => {
    // Show the address as typed or as a preset's own input.
    const url = s(c.url);
    const r = /reddit\.com\/r\/([^/]+)\//.exec(url);
    const y = /youtube\.com\/feeds\/videos\.xml\?channel_id=([\w-]+)/.exec(url);
    const g = /github\.com\/([^/]+\/[^/]+)\/releases\.atom$/.exec(url);
    source = r ? 'subreddit' : y ? 'youtube' : g ? 'github' : 'url';
    sourceText = r ? decodeURIComponent(r[1]!) : y ? y[1]! : g ? g[1]! : url;
  });
  function applySource() {
    const t = sourceText.trim();
    if (!t) return;
    const url =
      source === 'subreddit' ? FEED_PRESETS.subreddit(t) : source === 'youtube' ? FEED_PRESETS.youtube(t) : source === 'github' ? FEED_PRESETS.github(t) : webUrl(t);
    if (url && url !== c.url) update({ url, feedUrl: '', images: source === 'youtube' ? true : c.images });
  }

  // ---------------------------------------------------------------- weather
  let placeQuery = $state('');
  let places = $state.raw<Place[]>([]);
  let placeError = $state('');
  let searching = $state(false);
  async function findPlace(e: Event) {
    e.preventDefault();
    if (!placeQuery.trim()) return;
    searching = true;
    placeError = '';
    try {
      const { value } = await fetchJson(geocodeUrl(placeQuery, navigator.language.slice(0, 2)));
      places = parseGeocode(value);
      if (!places.length) placeError = 'No place with that name.';
    } catch (err) {
      placeError = err instanceof FetchError ? `Could not search: ${err.message}` : 'Could not search.';
    } finally {
      searching = false;
    }
  }

  // ---------------------------------------------------------------- currency / crypto
  function toggleTarget(code: string) {
    const list = arr<string>(c.targets);
    update({ targets: list.includes(code) ? list.filter((x) => x !== code) : [...list, code].slice(0, 8) });
  }
  let coinText = $state('');
  function addCoins(e: Event) {
    e.preventDefault();
    const add = coinText
      .toUpperCase()
      .split(/[\s,]+/)
      .filter((x) => /^[A-Z0-9]{2,10}$/.test(x));
    if (add.length) update({ coins: [...new Set([...arr<string>(c.coins), ...add])].slice(0, 8) });
    coinText = '';
  }
  const FIATS = ['USD', 'EUR', 'GBP', 'JPY', 'CHF', 'CAD', 'AUD', 'CNY', 'INR', 'BRL', 'KRW', 'SGD', 'SEK', 'NOK', 'PLN', 'TRY', 'MXN'];
  const REFRESH = [1, 5, 10, 15, 30, 60, 180, 720, 1440];
  const refreshLabel = (m: number) => (m < 60 ? `Every ${m} min` : m < 1440 ? `Every ${m / 60} h` : 'Once a day');

  // ---------------------------------------------------------------- json
  let jsonPreview = $state.raw<unknown>(undefined);
  let jsonError = $state('');
  async function loadJson() {
    jsonError = '';
    jsonPreview = undefined;
    if (!c.url) return;
    try {
      jsonPreview = (await fetchJson(s(c.url))).value;
    } catch (err) {
      jsonError = err instanceof Error ? err.message : String(err);
    }
  }
  /** Leaves of a JSON value (path -> short text), breadth first, at most 60. */
  function leaves(v: unknown): { path: string; text: string }[] {
    const out: { path: string; text: string }[] = [];
    const queue: [string, unknown][] = [['', v]];
    while (queue.length && out.length < 60) {
      const [p, x] = queue.shift()!;
      if (x !== null && typeof x === 'object') {
        const entries = Array.isArray(x) ? x.slice(0, 5).map((y, i) => [`${p}[${i}]`, y] as [string, unknown]) : Object.entries(x).slice(0, 40).map(([k, y]) => [/^[A-Za-z_$][\w$]*$/.test(k) ? (p ? `${p}.${k}` : k) : `${p}['${k.replace(/'/g, '')}']`, y] as [string, unknown]);
        queue.push(...entries);
      } else {
        out.push({ path: p, text: String(x).slice(0, 60) });
      }
    }
    return out;
  }
</script>

<dialog bind:this={dialog} class="sheet" aria-labelledby="settings-title" onclose={onclose} onclick={(e) => e.target === dialog && dialog.close()}>
  <div class="inner">
    <div class="shead">
      <span class="ic"><KIcon name={type} size={18} /></span>
      <h1 id="settings-title">{spec.name}</h1>
      <button type="button" class="button ghost square" aria-label="Close" onclick={() => dialog.close()}><WIcon name="close" size={18} /></button>
    </div>

    <div class="scroll">
      <label class="row">
        <span>Name</span>
        <input class="field" placeholder={spec.name} value={widget.title} maxlength="60" dir="auto" onchange={(e) => rename(val(e))} onkeydown={onEnter} />
      </label>

      {#if type === 'clock'}
        <fieldset class="row">
          <legend>Look</legend>
          <div class="seg">
            {#each [['digital', 'Digital'], ['analog', 'Analog']] as [v, label] (v)}
              <button type="button" aria-pressed={c.style === v} onclick={() => update({ style: v })}>{label}</button>
            {/each}
          </div>
        </fieldset>
        <fieldset class="row">
          <legend>Hours</legend>
          <div class="seg">
            {#each [['auto', 'Like this computer'], ['24', '24-hour'], ['12', '12-hour']] as [v, label] (v)}
              <button type="button" aria-pressed={c.hour12 === v} onclick={() => update({ hour12: v })}>{label}</button>
            {/each}
          </div>
        </fieldset>
        <label class="check"><input type="checkbox" checked={!!c.seconds} onchange={(e) => update({ seconds: checked(e) })} /> Show seconds</label>
        <label class="row">
          <span>Time zone</span>
          <input class="field" list="dash-zones" placeholder="This computer's" value={s(c.tz)} onchange={(e) => update({ tz: timeZone(val(e).trim()) })} onkeydown={onEnter} />
        </label>
        <div class="row">
          <span>Other places</span>
          {#each arr<Zone>(c.zones) as z, i (i)}
            <div class="pair">
              <input class="field" aria-label="Name of the place" value={z.label} maxlength="40" dir="auto" onchange={(e) => setZone(i, { label: val(e) })} onkeydown={onEnter} />
              <input class="field" aria-label="Time zone" list="dash-zones" value={z.tz} onchange={(e) => timeZone(val(e).trim()) && setZone(i, { tz: timeZone(val(e).trim()) })} onkeydown={onEnter} />
              <button type="button" class="button ghost square" aria-label="Remove {z.label}" onclick={() => update({ zones: arr<Zone>(c.zones).filter((_, k) => k !== i) })}><WIcon name="close" size={16} /></button>
            </div>
          {/each}
          {#if arr<Zone>(c.zones).length < 8}
            <form class="pair" onsubmit={(e) => (e.preventDefault(), addZone())}>
              <input class="field" list="dash-zones" placeholder="Add a time zone, e.g. Europe/Paris" aria-label="Add a time zone" bind:value={newZone} />
              <button type="submit" class="button">Add</button>
            </form>
          {/if}
        </div>
        <datalist id="dash-zones">{#each zones as z (z)}<option value={z}></option>{/each}</datalist>
      {:else if type === 'calendar'}
        <fieldset class="row">
          <legend>Weeks start on</legend>
          <div class="seg">
            {#each [['auto', 'Automatic'], ['mon', 'Monday'], ['sun', 'Sunday'], ['sat', 'Saturday']] as [v, label] (v)}
              <button type="button" aria-pressed={c.weekStart === v} onclick={() => update({ weekStart: v })}>{label}</button>
            {/each}
          </div>
        </fieldset>
      {:else if type === 'countdown'}
        <label class="row">
          <span>What for</span>
          <input class="field" value={s(c.label)} maxlength="80" placeholder="Holidays, launch, birthday…" dir="auto" onchange={(e) => update({ label: val(e) })} onkeydown={onEnter} />
        </label>
        <div class="pair">
          <label class="row grow"><span>Date</span><input class="field" type="date" value={datePart} onchange={(e) => val(e) && update({ target: `${val(e)}T${timePart}` })} /></label>
          <label class="row"><span>Time</span><input class="field" type="time" value={timePart} onchange={(e) => datePart && update({ target: `${datePart}T${val(e) || '00:00'}` })} /></label>
        </div>
      {:else if type === 'todo'}
        <label class="check"><input type="checkbox" checked={!!c.hideDone} onchange={(e) => update({ hideDone: checked(e) })} /> Hide finished items</label>
        <button type="button" class="button" disabled={!arr<{ done: boolean }>(c.items).some((i) => i.done)} onclick={() => update({ items: arr<{ done: boolean }>(c.items).filter((i) => !i.done) })}>
          Clear finished items
        </button>
      {:else if type === 'links'}
        <div class="row">
          <span>Links</span>
          {#each arr<Link>(c.items) as l, i (l.id)}
            <div class="pair link">
              <input class="field" aria-label="Name" value={l.title} maxlength="80" dir="auto" onchange={(e) => setLink(i, { title: val(e) })} onkeydown={onEnter} />
              <input class="field" aria-label="Address" value={l.url} onchange={(e) => webUrl(val(e)) && setLink(i, { url: webUrl(val(e)), icon: '' })} onkeydown={onEnter} />
              <button type="button" class="button ghost square" aria-label="Move {l.title} up" disabled={i === 0} onclick={() => moveLink(i, -1)}><WIcon name="up" size={15} /></button>
              <button type="button" class="button ghost square" aria-label="Remove {l.title}" onclick={() => update({ items: arr<Link>(c.items).filter((_, k) => k !== i) })}><WIcon name="close" size={15} /></button>
            </div>
          {:else}
            <p class="quiet">No links yet.</p>
          {/each}
        </div>
        <form class="row" onsubmit={addLink}>
          <span>Add a link</span>
          <div class="pair">
            <input class="field" placeholder="example.com" aria-label="Address" bind:value={linkUrl} aria-invalid={!!linkError} />
            <input class="field" placeholder="Name (optional)" aria-label="Name" bind:value={linkTitle} dir="auto" />
            <button type="submit" class="button">Add</button>
          </div>
          {#if linkError}<small class="error">{linkError}</small>{/if}
        </form>
        <label class="check"><input type="checkbox" checked={!!c.icons} onchange={(e) => update({ icons: checked(e) })} /> Show site icons</label>
        <p class="quiet">Each site's icon is fetched once from the site itself and kept with the dashboard.</p>
      {:else if type === 'watch'}
        {#if WatchSetup}
          <WatchSetup cfg={c} {update} />
        {:else}
          <div class="skeleton"></div>
        {/if}
      {:else if type === 'feed'}
        <fieldset class="row">
          <legend>Source</legend>
          <div class="seg">
            {#each [['url', 'Site or feed'], ['subreddit', 'Subreddit'], ['youtube', 'YouTube'], ['github', 'GitHub']] as [v, label] (v)}
              <button type="button" aria-pressed={source === v} onclick={() => ((source = v as Source), (sourceText = ''))}>{label}</button>
            {/each}
          </div>
        </fieldset>
        <form class="pair" onsubmit={(e) => (e.preventDefault(), applySource())}>
          <input
            class="field grow"
            aria-label="Source"
            placeholder={source === 'url' ? 'A site (its feed is found) or a feed address' : source === 'subreddit' ? 'Subreddit name, e.g. aww' : source === 'youtube' ? 'Channel ID, e.g. UC… (from the channel address)' : 'owner/repository'}
            bind:value={sourceText}
            onblur={applySource}
          />
          <button type="submit" class="button">Use</button>
        </form>
        {#if c.feedUrl && c.feedUrl !== c.url}<p class="quiet">Feed found: {c.feedUrl}</p>{/if}
        <label class="row">
          <span>Items shown</span>
          <input class="field narrow" type="number" min="1" max="20" value={n(c.count, 6)} onchange={(e) => update({ count: Math.min(20, Math.max(1, Number(val(e)) || 6)) })} />
        </label>
        <label class="check"><input type="checkbox" checked={!!c.images} onchange={(e) => update({ images: checked(e) })} /> Show pictures (fetched from the feed's sites)</label>
        <label class="row">
          <span>Refresh</span>
          <select class="field" value={n(c.refreshMin, 30)} onchange={(e) => update({ refreshMin: Number(val(e)) })}>
            {#each REFRESH.filter((m) => m >= 5) as m (m)}<option value={m}>{refreshLabel(m)}</option>{/each}
          </select>
        </label>
      {:else if type === 'json'}
        <label class="row">
          <span>Address of the JSON</span>
          <input class="field" value={s(c.url)} placeholder="https://api.example.com/price" onchange={(e) => update({ url: webUrl(val(e)) })} onkeydown={onEnter} />
        </label>
        <div class="row">
          <span>Value</span>
          <div class="pair">
            <input class="field grow" value={s(c.path)} placeholder="data.price or items[0].name" aria-label="Path to the value" onchange={(e) => update({ path: val(e).trim() })} onkeydown={onEnter} />
            <button type="button" class="button" disabled={!c.url} onclick={loadJson}>Browse</button>
          </div>
          {#if jsonError}<small class="error">{jsonError}</small>{/if}
          {#if jsonPreview !== undefined}
            <ul class="tree" aria-label="Values in the answer">
              {#each leaves(jsonPreview) as leaf (leaf.path)}
                <li><button type="button" aria-pressed={leaf.path === c.path} onclick={() => update({ path: leaf.path })}><code>{leaf.path || '(the whole answer)'}</code><span>{leaf.text}</span></button></li>
              {/each}
            </ul>
          {/if}
        </div>
        <div class="pair">
          <label class="row"><span>Before</span><input class="field narrow" value={s(c.prefix)} maxlength="12" placeholder="$" onchange={(e) => update({ prefix: val(e) })} /></label>
          <label class="row"><span>After</span><input class="field narrow" value={s(c.suffix)} maxlength="12" placeholder="stars" onchange={(e) => update({ suffix: val(e) })} /></label>
          <label class="row">
            <span>Decimals</span>
            <select class="field" value={n(c.decimals, -1)} onchange={(e) => update({ decimals: Number(val(e)) })}>
              <option value={-1}>As given</option>
              {#each [0, 1, 2, 3, 4] as d (d)}<option value={d}>{d}</option>{/each}
            </select>
          </label>
        </div>
        <p class="quiet">Ideas: a GitHub project's stars (api.github.com/repos/owner/name, value stargazers_count), your own server's status, any public API without a key.</p>
        <label class="row">
          <span>Refresh</span>
          <select class="field" value={n(c.refreshMin, 10)} onchange={(e) => update({ refreshMin: Number(val(e)) })}>
            {#each REFRESH as m (m)}<option value={m}>{refreshLabel(m)}</option>{/each}
          </select>
        </label>
      {:else if type === 'weather'}
        <form class="row" onsubmit={findPlace}>
          <span>Place</span>
          <div class="pair">
            <input class="field grow" placeholder={(c.place as Place | null)?.name ?? 'City, e.g. Lisbon'} aria-label="Search a place" bind:value={placeQuery} />
            <button type="submit" class="button" disabled={searching}>{searching ? 'Searching…' : 'Search'}</button>
          </div>
          {#if placeError}<small class="error">{placeError}</small>{/if}
        </form>
        {#if places.length}
          <ul class="places">
            {#each places as p (`${p.lat},${p.lon}`)}
              <li>
                <button type="button" onclick={() => (update({ place: p }), (places = []), (placeQuery = ''))}>
                  <strong>{p.name}</strong><span>{p.region}</span>
                </button>
              </li>
            {/each}
          </ul>
        {:else if c.place}
          <p class="quiet">Showing {(c.place as Place).name}{(c.place as Place).region ? `, ${(c.place as Place).region}` : ''}.</p>
        {/if}
        <fieldset class="row">
          <legend>Units</legend>
          <div class="seg">
            <button type="button" aria-pressed={c.units === 'metric'} onclick={() => update({ units: 'metric' })}>°C, km/h</button>
            <button type="button" aria-pressed={c.units === 'imperial'} onclick={() => update({ units: 'imperial' })}>°F, mph</button>
          </div>
        </fieldset>
        <fieldset class="row">
          <legend>Forecast</legend>
          <div class="seg">
            <button type="button" aria-pressed={c.show === 'hours'} onclick={() => update({ show: 'hours' })}>Next hours</button>
            <button type="button" aria-pressed={c.show === 'days'} onclick={() => update({ show: 'days' })}>Next days</button>
          </div>
        </fieldset>
      {:else if type === 'currency'}
        <div class="pair">
          <label class="row">
            <span>Amount</span>
            <input class="field narrow" type="number" min="0" step="any" value={n(c.amount, 1)} onchange={(e) => Number(val(e)) > 0 && update({ amount: Number(val(e)) })} />
          </label>
          <label class="row">
            <span>From</span>
            <select class="field" value={s(c.base)} onchange={(e) => update({ base: val(e), targets: arr<string>(c.targets).filter((t) => t !== val(e)) })}>
              {#each CURRENCIES as code (code)}<option value={code}>{code}</option>{/each}
            </select>
          </label>
        </div>
        <fieldset class="row">
          <legend>To (up to 8)</legend>
          <div class="chips">
            {#each CURRENCIES.filter((x) => x !== c.base) as code (code)}
              <button type="button" class="chip" aria-pressed={arr<string>(c.targets).includes(code)} onclick={() => toggleTarget(code)}>{code}</button>
            {/each}
          </div>
        </fieldset>
      {:else if type === 'crypto'}
        <div class="row">
          <span>Coins</span>
          <div class="chips">
            {#each arr<string>(c.coins) as coin (coin)}
              <button type="button" class="chip" aria-pressed="true" aria-label="Remove {coin}" onclick={() => update({ coins: arr<string>(c.coins).filter((x) => x !== coin) })}>{coin} <WIcon name="close" size={12} /></button>
            {/each}
          </div>
          <form class="pair" onsubmit={addCoins}>
            <input class="field grow" placeholder="Add: BTC, ETH, SOL…" aria-label="Add coins" bind:value={coinText} />
            <button type="submit" class="button">Add</button>
          </form>
        </div>
        <label class="row">
          <span>Currency</span>
          <select class="field" value={s(c.fiat)} onchange={(e) => update({ fiat: val(e) })}>
            {#each FIATS as f (f)}<option value={f}>{f}</option>{/each}
          </select>
        </label>
        <label class="row">
          <span>Refresh</span>
          <select class="field" value={n(c.refreshMin, 5)} onchange={(e) => update({ refreshMin: Number(val(e)) })}>
            {#each REFRESH as m (m)}<option value={m}>{refreshLabel(m)}</option>{/each}
          </select>
        </label>
        <p class="quiet">Prices are shown as information only.</p>
      {:else if type === 'readinglist'}
        <label class="row">
          <span>Items shown</span>
          <input class="field narrow" type="number" min="1" max="20" value={n(c.count, 6)} onchange={(e) => update({ count: Math.min(20, Math.max(1, Number(val(e)) || 6)) })} />
        </label>
      {/if}

      {#if ABOUT[type].hosts}
        <p class="privacy">Connects to {ABOUT[type].hosts?.join(' and ')}, without cookies.</p>
      {:else if spec.live}
        <p class="privacy">Veyra fetches only the address you give here, without cookies, at most once a minute.</p>
      {/if}
    </div>

    <div class="sfoot">
      <button type="button" class="button ghost danger-text" onclick={onremove}><WIcon name="trash" size={16} /> Remove widget</button>
      <button type="button" class="button primary" onclick={() => dialog.close()}>Done</button>
    </div>
  </div>
</dialog>

<style>
  .sheet {
    width: min(440px, calc(100vw - 24px));
    height: calc(100vh - 24px);
    max-height: none;
    margin: 12px;
    margin-inline-start: auto;
    padding: 0;
    border: 0;
  }
  .inner {
    display: flex;
    flex-direction: column;
    height: 100%;
  }
  .shead,
  .sfoot {
    display: flex;
    flex: none;
    align-items: center;
    gap: var(--space-3);
    padding: 14px 14px 14px 20px;
  }
  .shead {
    border-bottom: var(--border-w) solid var(--border);
  }
  .sfoot {
    justify-content: space-between;
    border-top: var(--border-w) solid var(--border);
  }
  .ic {
    display: grid;
    place-items: center;
    width: 32px;
    height: 32px;
    border-radius: 10px;
    background: color-mix(in oklab, var(--accent) 13%, transparent);
    color: var(--accent);
  }
  h1 {
    flex: 1;
    margin: 0;
    font-size: var(--text-lg);
  }
  .square {
    width: var(--control-h);
    padding: 0;
  }
  .scroll {
    display: grid;
    align-content: start;
    gap: 18px;
    flex: 1;
    overflow-y: auto;
    padding: 18px 20px 24px;
  }
  .row {
    display: grid;
    gap: 6px;
    min-width: 0;
    margin: 0;
    padding: 0;
    border: 0;
  }
  .row > span,
  legend {
    padding: 0;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
  }
  legend {
    margin-bottom: 6px;
  }
  .pair {
    display: flex;
    gap: var(--space-2);
    align-items: end;
  }
  .pair > :global(*) {
    min-width: 0;
  }
  .pair .field {
    flex: 1;
  }
  .grow {
    flex: 1;
  }
  .narrow {
    width: 96px;
    flex: none !important;
  }
  .link .field:first-child {
    flex: 0.7;
  }
  .check {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    font-size: var(--text-md);
  }
  .check input {
    width: 16px;
    height: 16px;
    accent-color: var(--accent);
  }
  .seg {
    display: inline-flex;
    flex-wrap: wrap;
    gap: 2px;
    padding: 2px;
    border-radius: var(--radius-md);
    background: var(--surface-hover);
  }
  .seg button {
    height: 28px;
    padding: 0 12px;
    border: 0;
    border-radius: calc(var(--radius-md) - 2px);
    background: transparent;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    cursor: pointer;
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .seg button[aria-pressed='true'] {
    background: var(--surface-raised);
    box-shadow: var(--rim), 0 1px 2px light-dark(rgb(19 18 26 / 0.08), rgb(0 0 0 / 0.3));
    color: var(--text-primary);
    font-weight: var(--weight-medium);
  }
  .chips {
    display: flex;
    flex-wrap: wrap;
    gap: 6px;
  }
  .chip {
    display: inline-flex;
    align-items: center;
    gap: 4px;
    height: 28px;
    padding: 0 10px;
    border: 0;
    border-radius: var(--radius-full);
    background: var(--surface-hover);
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
    cursor: pointer;
  }
  .chip[aria-pressed='true'] {
    background: color-mix(in oklab, var(--accent) 18%, transparent);
    color: var(--text-primary);
    box-shadow: inset 0 0 0 1px color-mix(in oklab, var(--accent) 45%, transparent);
  }
  .quiet {
    margin: 0;
    color: var(--text-tertiary);
    font-size: var(--text-sm);
    overflow-wrap: anywhere;
  }
  .error {
    color: var(--warning);
  }
  .privacy {
    margin: 4px 0 0;
    padding: 10px 12px;
    border-radius: var(--radius-md);
    background: var(--surface-hover);
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .tree,
  .places {
    display: grid;
    gap: 2px;
    max-height: 240px;
    margin: 0;
    padding: 4px;
    overflow-y: auto;
    border-radius: var(--radius-md);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    list-style: none;
  }
  .tree button,
  .places button {
    display: flex;
    justify-content: space-between;
    gap: var(--space-3);
    width: 100%;
    padding: 6px 8px;
    border: 0;
    border-radius: var(--radius-sm);
    background: none;
    color: inherit;
    text-align: start;
    cursor: pointer;
  }
  .tree button:hover,
  .places button:hover,
  .tree button[aria-pressed='true'] {
    background: var(--surface-hover);
  }
  .tree code {
    overflow: hidden;
    font-family: var(--font-mono);
    font-size: var(--text-xs);
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .tree span,
  .places span {
    flex: none;
    max-width: 45%;
    overflow: hidden;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .danger-text:hover {
    color: var(--danger);
  }
  .skeleton {
    height: 160px;
    border-radius: var(--radius-lg);
    background: var(--skeleton);
  }
</style>
