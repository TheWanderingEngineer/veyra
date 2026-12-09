<script lang="ts">
  // "Watch a page" settings (WRK-005): load the page (the browser fetches its HTML without running it), then choose
  // the part: find it by the text you see, click it in the page's copy, or type a CSS selector. The result shows at
  // once; then how to show it (text, number, picture) and when to send a notice (any change, below, above, contains).
  import { onMount, untrack } from 'svelte';
  import WIcon from './WIcon.svelte';
  import type { Cfg } from './model';
  import { webUrl } from './schema';
  import { extract, findByText, parseHtml, previewOf, selectorIn, textOf, type Mode } from './pagepart';
  import { fetchWeb, hostOf } from './live';

  let { cfg, update }: { cfg: Cfg; update: (patch: Cfg, undo?: boolean) => void } = $props();

  const s = (v: unknown) => (typeof v === 'string' ? v : '');
  // The form starts from the saved settings (then owns its fields).
  let address = $state(untrack(() => s(cfg.url)));
  let doc = $state.raw<Document | null>(null);
  let base = $state('');
  let loading = $state(false);
  let error = $state('');
  let size = $state(0);
  let how = $state<'text' | 'pick' | 'selector'>('text');
  let findText = $state('');
  let selector = $state(untrack(() => s(cfg.selector)));
  let pane = $state<HTMLDivElement | null>(null);
  const map = new WeakMap<Element, Element>();

  const mode = $derived((cfg.mode as Mode) ?? 'text');
  const result = $derived(doc && selector ? extract(doc, selector, mode, base) : null);
  const hits = $derived(doc && how === 'text' && findText.trim().length >= 2 ? findByText(doc, findText) : []);

  async function load(e?: Event) {
    e?.preventDefault();
    const url = webUrl(address);
    if (!url) {
      error = 'Type a web address, like example.com/product';
      return;
    }
    address = url;
    if (url !== cfg.url) update({ url });
    loading = true;
    error = '';
    try {
      const f = await fetchWeb(url, 'text');
      doc = parseHtml(f.body);
      base = f.url;
      size = f.body.length;
    } catch (err) {
      doc = null;
      error = err instanceof Error ? err.message : String(err);
    } finally {
      loading = false;
    }
  }

  onMount(() => {
    if (cfg.url) void load();
  });

  // The page's copy for picking: rebuilt when the page loads or the picker opens.
  $effect(() => {
    if (!pane || !doc || how !== 'pick') return;
    pane.replaceChildren(previewOf(doc, map));
    if (selector) {
      // Show the current choice.
      const cur = (() => {
        try {
          return doc.querySelector(selector);
        } catch {
          return null;
        }
      })();
      for (const el of pane.querySelectorAll('*')) {
        if (map.get(el) === cur) {
          el.classList.add('pv-on');
          el.scrollIntoView({ block: 'center' });
          break;
        }
      }
    }
  });

  function choose(el: Element) {
    if (!doc) return;
    selector = selectorIn(doc, el);
    update({ selector });
  }

  let hovered: Element | null = null;
  function over(e: MouseEvent) {
    hovered?.classList.remove('pv-hover');
    hovered = e.target instanceof Element && e.target !== pane ? e.target : null;
    hovered?.classList.add('pv-hover');
  }
  function pick(e: MouseEvent) {
    const t = e.target instanceof Element ? e.target : null;
    const src = t ? map.get(t) : undefined;
    if (!src) return;
    pane?.querySelectorAll('.pv-on').forEach((x) => x.classList.remove('pv-on'));
    t!.classList.add('pv-on');
    choose(src);
  }
  function pickKey(e: KeyboardEvent) {
    // Keyboard: Enter picks the hovered element (the picker is a pointer tool; "Find text" and "Selector" are the
    // keyboard ways).
    if (e.key === 'Enter' && hovered) pick({ target: hovered } as unknown as MouseEvent);
  }

  const RULES = [
    ['off', 'Never'],
    ['change', 'When it changes'],
    ['below', 'When it drops below'],
    ['above', 'When it rises above'],
    ['contains', 'When it contains'],
  ] as const;
  const REFRESH = [1, 5, 15, 30, 60, 180, 720, 1440];
  const refreshLabel = (m: number) => (m < 60 ? `Every ${m} min` : m < 1440 ? `Every ${m / 60} h` : 'Once a day');
</script>

<form class="row" onsubmit={load}>
  <span>Page address</span>
  <div class="pair">
    <input class="field grow" placeholder="example.com/product" aria-label="Page address" bind:value={address} />
    <button type="submit" class="button" disabled={loading}>{loading ? 'Loadingâ€¦' : doc ? 'Reload' : 'Load'}</button>
  </div>
  {#if error}<small class="error" role="alert">{error}</small>{/if}
  {#if doc}<small class="quiet">Loaded {hostOf(base)} ({Math.round(size / 1024)} KB), as Veyra sees it without running the page's scripts.</small>{/if}
</form>

{#if doc}
  <fieldset class="row">
    <legend>Choose the part to watch</legend>
    <div class="seg">
      <button type="button" aria-pressed={how === 'text'} onclick={() => (how = 'text')}>Find text</button>
      <button type="button" aria-pressed={how === 'pick'} onclick={() => (how = 'pick')}><WIcon name="pick" size={14} /> Pick on the page</button>
      <button type="button" aria-pressed={how === 'selector'} onclick={() => (how = 'selector')}>Selector</button>
    </div>
  </fieldset>

  {#if how === 'text'}
    <label class="row">
      <span>Text you see on the page (a price, a titleâ€¦)</span>
      <input class="field" placeholder="19.99" bind:value={findText} dir="auto" />
    </label>
    {#if hits.length}
      <ul class="hits">
        {#each hits as el, i (i)}
          {@const sel = selectorIn(doc, el)}
          <li><button type="button" aria-pressed={sel === selector} onclick={() => choose(el)}><span dir="auto">{textOf(el).slice(0, 120)}</span><code>{sel}</code></button></li>
        {/each}
      </ul>
    {:else if findText.trim().length >= 2}
      <p class="quiet">Not in the page's HTML. The site may draw that part with scripts, which Veyra does not run: try another part, or the site's feed or API.</p>
    {/if}
  {:else if how === 'pick'}
    <p class="quiet">Click the part to watch. This is the page's text without its design.</p>
    <!-- svelte-ignore a11y_click_events_have_key_events, a11y_no_static_element_interactions -->
    <div class="pv" bind:this={pane} onmouseover={over} onfocus={() => {}} onclick={pick} onkeydown={pickKey}></div>
  {:else}
    <label class="row">
      <span>CSS selector</span>
      <input class="field mono" value={selector} placeholder="#price, .product .amount" spellcheck="false" onchange={(e) => ((selector = (e.currentTarget as HTMLInputElement).value.trim()), update({ selector }))} />
    </label>
  {/if}
{/if}

{#if selector}
  <div class="result" class:none={doc && !result}>
    {#if !doc}
      <span class="quiet">Watching <code>{selector}</code></span>
    {:else if result}
      <span class="label">Shows</span>
      <strong dir="auto">{result.value}</strong>
      {#if result.count > 1}<small class="quiet">The first of {result.count} matches.</small>{/if}
    {:else}
      <span class="quiet">Nothing on the page matches <code>{selector}</code>{mode !== 'text' ? ` as a ${mode === 'number' ? 'number' : 'picture'}` : ''}.</span>
    {/if}
  </div>
{/if}

<fieldset class="row">
  <legend>Show it as</legend>
  <div class="seg">
    <button type="button" aria-pressed={mode === 'text'} onclick={() => update({ mode: 'text' })}>Text</button>
    <button type="button" aria-pressed={mode === 'number'} onclick={() => update({ mode: 'number' })}>Number</button>
    <button type="button" aria-pressed={mode === 'image'} onclick={() => update({ mode: 'image' })}>Picture</button>
  </div>
</fieldset>

<div class="row">
  <span>Send a notice</span>
  <div class="pair">
    <select class="field grow" aria-label="When to send a notice" value={s(cfg.notify) || 'off'} onchange={(e) => update({ notify: (e.currentTarget as HTMLSelectElement).value })}>
      {#each RULES as [v, label] (v)}<option value={v}>{label}</option>{/each}
    </select>
    {#if cfg.notify === 'below' || cfg.notify === 'above' || cfg.notify === 'contains'}
      <input
        class="field narrow"
        aria-label={cfg.notify === 'contains' ? 'Text' : 'Limit'}
        placeholder={cfg.notify === 'contains' ? 'In stock' : '20'}
        value={s(cfg.threshold)}
        onchange={(e) => update({ threshold: (e.currentTarget as HTMLInputElement).value })}
      />
    {/if}
  </div>
  {#if cfg.notify !== 'off'}
    <small class="quiet">A line in the window's notice bar. To keep checking while you look at other tabs, this dashboard's tab stays awake and checks every 15 minutes.</small>
  {/if}
</div>

<label class="row">
  <span>Check</span>
  <select class="field" value={typeof cfg.refreshMin === 'number' ? cfg.refreshMin : 15} onchange={(e) => update({ refreshMin: Number((e.currentTarget as HTMLSelectElement).value) })}>
    {#each REFRESH as m (m)}<option value={m}>{refreshLabel(m)}</option>{/each}
  </select>
</label>

<style>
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
  }
  .grow {
    flex: 1;
    min-width: 0;
  }
  .narrow {
    width: 110px;
  }
  .mono,
  code {
    font-family: var(--font-mono);
    font-size: var(--text-xs);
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
    display: inline-flex;
    align-items: center;
    gap: 5px;
    height: 28px;
    padding: 0 12px;
    border: 0;
    border-radius: calc(var(--radius-md) - 2px);
    background: transparent;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    cursor: pointer;
  }
  .seg button[aria-pressed='true'] {
    background: var(--surface-raised);
    box-shadow: var(--rim), 0 1px 2px light-dark(rgb(19 18 26 / 0.08), rgb(0 0 0 / 0.3));
    color: var(--text-primary);
    font-weight: var(--weight-medium);
  }
  .quiet {
    margin: 0;
    color: var(--text-tertiary);
    font-size: var(--text-sm);
    overflow-wrap: anywhere;
  }
  .error {
    color: var(--warning);
    overflow-wrap: anywhere;
  }
  .hits {
    display: grid;
    gap: 2px;
    margin: 0;
    padding: 4px;
    border-radius: var(--radius-md);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    list-style: none;
  }
  .hits button {
    display: grid;
    gap: 2px;
    width: 100%;
    padding: 6px 8px;
    border: 0;
    border-radius: var(--radius-sm);
    background: none;
    color: inherit;
    text-align: start;
    cursor: pointer;
  }
  .hits button:hover,
  .hits button[aria-pressed='true'] {
    background: var(--surface-hover);
  }
  .hits code {
    overflow: hidden;
    color: var(--text-tertiary);
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  /* The page's copy: plain text and boxes, the element under the pointer outlined. */
  .pv {
    max-height: 340px;
    padding: 10px 12px;
    overflow: auto;
    border-radius: var(--radius-md);
    background: var(--bg);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    font-size: var(--text-sm);
    line-height: 1.45;
    cursor: crosshair;
    overflow-wrap: anywhere;
  }
  .pv :global(*) {
    margin: 0;
    padding: 0;
    font-size: inherit;
    border-radius: 3px;
  }
  .pv :global(:is(div, p, li, tr, h1, h2, h3, h4, h5, h6, section, article, header, footer, nav, aside, table, ul, ol)) {
    display: block;
    margin: 2px 0;
  }
  .pv :global(:is(h1, h2, h3)) {
    font-weight: var(--weight-semibold);
  }
  .pv :global(.pv-img) {
    display: inline-block;
    padding: 0 6px;
    background: var(--surface-hover);
    color: var(--text-tertiary);
    font-size: var(--text-xs);
  }
  .pv :global(.pv-a) {
    color: var(--accent);
  }
  .pv :global(.pv-hover) {
    outline: 1.5px solid color-mix(in oklab, var(--accent) 70%, transparent);
    background: color-mix(in oklab, var(--accent) 8%, transparent);
  }
  .pv :global(.pv-on) {
    outline: 2px solid var(--accent);
    background: color-mix(in oklab, var(--accent) 16%, transparent);
  }
  .result {
    display: grid;
    gap: 4px;
    padding: 12px 14px;
    border-radius: var(--radius-md);
    background: color-mix(in oklab, var(--accent) 8%, var(--surface));
    box-shadow: inset 0 0 0 var(--border-w) color-mix(in oklab, var(--accent) 30%, var(--border));
  }
  .result.none {
    background: color-mix(in oklab, var(--warning) 8%, var(--surface));
    box-shadow: inset 0 0 0 var(--border-w) color-mix(in oklab, var(--warning) 30%, var(--border));
  }
  .result .label {
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .result strong {
    font-size: var(--text-lg);
    overflow-wrap: anywhere;
  }
</style>
