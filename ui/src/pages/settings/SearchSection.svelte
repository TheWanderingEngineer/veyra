<script lang="ts">
  // The Search section of veyra://settings/ (OMN-005, OMN-006, OMN-007, INC-005): default engine, search
  // suggestions (normal and private windows), and every engine with its keyword, custom engines included. Lazily
  // loaded by Settings.svelte, which owns the <section> and its heading; search.changed arrives through
  // onPageEvent. Data layer: ./searchApi.ts.
  import { onMount } from 'svelte';
  import { onPageEvent } from './api';
  import { KEYWORD_RULE, search, urlProblem, type Engine, type EngineInput, type SearchSettings } from './searchApi';
  import StatePanel from '../../components/feedback/StatePanel.svelte';

  let { say }: { say: (message: string, error?: boolean) => void } = $props();

  let s = $state.raw<SearchSettings | null>(null);
  let failed = $state(false);
  /** Keyword fields while edited: engine id -> text. */
  let keywordDrafts: Record<string, string> = $state({});
  let keywordErrors: Record<string, string> = $state({});
  /** The add/edit form: null closed, '' adding, else the custom engine id being edited. */
  let editing: string | null = $state(null);
  let form: EngineInput = $state({ name: '', keyword: '', url: '', suggestUrl: '' });
  let formError = $state('');
  let saving = $state(false);

  const message = (e: unknown) => (e instanceof Error ? e.message : String(e));
  const general = $derived(s?.engines.filter((e) => e.builtin && !e.siteSearch) ?? []);
  const sites = $derived(s?.engines.filter((e) => e.builtin && e.siteSearch) ?? []);
  const custom = $derived(s?.engines.filter((e) => !e.builtin) ?? []);
  const defaultEngine = $derived(s?.engines.find((e) => e.id === s?.defaultId));

  async function load(): Promise<void> {
    try {
      s = await search.get();
      failed = false;
    } catch {
      failed = s === null;
    }
  }

  onMount(() => {
    void load();
    return onPageEvent((e) => {
      if (e.event === 'search.changed') void load();
    });
  });

  async function apply(change: Promise<SearchSettings>, failure: string): Promise<boolean> {
    try {
      s = await change;
      return true;
    } catch (e) {
      say(`${failure}: ${message(e)}`, true);
      return false;
    }
  }

  async function saveKeyword(engine: Engine): Promise<void> {
    const draft = keywordDrafts[engine.id];
    if (draft === undefined) return;
    const k = draft.trim().toLowerCase();
    if (k === engine.keyword) {
      delete keywordDrafts[engine.id];
      delete keywordErrors[engine.id];
      return;
    }
    if (k && !KEYWORD_RULE.test(k)) {
      keywordErrors[engine.id] = 'Letters, digits, ".", "-" or "_" only (up to 32).';
      return;
    }
    try {
      s = await search.setKeyword(engine.id, k);
      delete keywordDrafts[engine.id];
      delete keywordErrors[engine.id];
    } catch (e) {
      keywordErrors[engine.id] = message(e).replace(/^keyword: /, '');
    }
  }

  function openForm(engine?: Engine): void {
    editing = engine ? engine.id : '';
    form = engine
      ? { name: engine.name, keyword: engine.keyword, url: engine.url, suggestUrl: engine.suggestUrl }
      : { name: '', keyword: '', url: '', suggestUrl: '' };
    formError = '';
  }

  async function submit(e: SubmitEvent): Promise<void> {
    e.preventDefault();
    if (editing === null) return;
    const k = form.keyword.trim().toLowerCase();
    formError = !form.name.trim()
      ? 'Enter a name.'
      : k && !KEYWORD_RULE.test(k)
        ? 'Keyword: letters, digits, ".", "-" or "_" only (up to 32).'
        : urlProblem(form.url) || (urlProblem(form.suggestUrl, true) && `Suggestions: ${urlProblem(form.suggestUrl, true)}`);
    if (formError) return;
    saving = true;
    try {
      const input = { ...form, keyword: k };
      await (editing ? search.update(editing, input) : search.add(input));
      editing = null;
      await load();
      say('Search engine saved.');
    } catch (err) {
      formError = message(err);
    } finally {
      saving = false;
    }
  }

  async function remove(engine: Engine): Promise<void> {
    if (await apply(search.remove(engine.id), 'Could not remove the search engine')) say(`Removed ${engine.name}.`);
  }
</script>

{#snippet engineRow(engine: Engine)}
  <div class="row engine" data-engine={engine.id}>
    <div class="text">
      <span class="label">
        {engine.name}
        {#if engine.id === s?.defaultId}<span class="badge">Default</span>{/if}
        {#if engine.suggestUrl}<span class="badge" title="Has a suggestion address">Suggestions</span>{/if}
      </span>
      <span class="hint url" title={engine.url}>{engine.url.replace('{q}', '%s')}</span>
      {#if keywordErrors[engine.id]}<span class="hint error" role="alert">{keywordErrors[engine.id]}</span>{/if}
    </div>
    <input
      class="field keyword"
      type="text"
      aria-label="Keyword for {engine.name}"
      placeholder="No keyword"
      maxlength="32"
      autocomplete="off"
      spellcheck="false"
      value={keywordDrafts[engine.id] ?? engine.keyword}
      oninput={(e) => (keywordDrafts[engine.id] = e.currentTarget.value)}
      onchange={() => saveKeyword(engine)}
      onkeydown={(e) => e.key === 'Enter' && saveKeyword(engine)}
    />
    {#if !engine.builtin}
      <button class="button" type="button" onclick={() => openForm(engine)}>Edit</button>
      <button class="button" type="button" onclick={() => remove(engine)}>Remove</button>
    {/if}
  </div>
{/snippet}

{#if !s}
  <div class="card">
    <div class="row">
      {#if failed}
        <StatePanel compact kind="error" title="Search settings are not available." action={{ label: 'Try again', run: load }} />
      {:else}
        <StatePanel compact kind="loading" />
      {/if}
    </div>
  </div>
{:else}
  <div class="card">
    <div class="row" id="search-engine">
      <div class="text">
        <label class="label" for="engine-select">Search engine</label>
        <span class="hint">Used for searches from the address bar and the new tab page.</span>
      </div>
      <select id="engine-select" onchange={(e) => apply(search.setDefault(e.currentTarget.value), 'Could not change the search engine')}>
        {#each [...general, ...sites, ...custom] as en (en.id)}<option value={en.id} selected={en.id === s.defaultId}>{en.name}</option>{/each}
      </select>
    </div>
    <label class="row" id="search-suggest">
      <span class="text">
        <span class="label">Show search suggestions</span>
        <span class="hint">
          {#if defaultEngine?.suggestUrl}
            While you type in the address bar, the text is sent to {defaultEngine.name} for suggestions, without cookies.
            Web addresses are never sent.
          {:else}
            {defaultEngine?.name ?? 'This engine'} offers no suggestions, so nothing is sent.
          {/if}
        </span>
      </span>
      <input class="switch" type="checkbox" role="switch" checked={s.suggest.enabled} onchange={(e) => apply(search.setSuggest({ enabled: e.currentTarget.checked }), 'Could not change the setting')} />
    </label>
    <label class="row" id="search-suggest-private">
      <span class="text">
        <span class="label">Search suggestions in private windows</span>
        <span class="hint">Off unless you turn it on here.</span>
      </span>
      <input class="switch" type="checkbox" role="switch" checked={s.suggest.private} onchange={(e) => apply(search.setSuggest({ private: e.currentTarget.checked }), 'Could not change the setting')} />
    </label>
  </div>

  <h3 id="search-engines">Search engines and keywords</h3>
  <p class="hint intro">
    Type a keyword and a space or Tab to search that engine from the address bar, for example <kbd>yt</kbd> <kbd>cats</kbd>.
    Bookmarks can have keywords too (bookmark manager).
  </p>
  <div class="card">
    {#each general as engine (engine.id)}{@render engineRow(engine)}{/each}
  </div>
  <h3>Site search</h3>
  <div class="card">
    {#each sites as engine (engine.id)}{@render engineRow(engine)}{/each}
  </div>
  <h3>Your search engines</h3>
  <div class="card">
    {#each custom as engine (engine.id)}{@render engineRow(engine)}{/each}
    {#if editing !== null}
      <form class="row column" onsubmit={submit} aria-label={editing ? 'Edit search engine' : 'Add search engine'}>
        <div class="grid">
          <label>Name <input class="field" type="text" maxlength="64" bind:value={form.name} /></label>
          <label>Keyword <input class="field" type="text" maxlength="32" placeholder="Optional" autocomplete="off" spellcheck="false" bind:value={form.keyword} /></label>
          <label class="wide">Search address, with %s for the search words <input class="field" type="url" maxlength="2048" placeholder="https://example.com/search?q=%s" spellcheck="false" bind:value={form.url} /></label>
          <label class="wide">Suggestion address (optional, OpenSearch JSON) <input class="field" type="url" maxlength="2048" placeholder="https://example.com/suggest?q=%s" spellcheck="false" bind:value={form.suggestUrl} /></label>
        </div>
        {#if formError}<p class="hint error" role="alert">{formError}</p>{/if}
        <div class="actions">
          <button class="button danger" type="submit" disabled={saving}>{editing ? 'Save' : 'Add'}</button>
          <button class="button" type="button" onclick={() => (editing = null)}>Cancel</button>
        </div>
      </form>
    {:else}
      <div class="row">
        <span class="text"><span class="hint">{custom.length ? `${custom.length} of ${s.maxCustom}` : 'Add any search engine that has a search address.'}</span></span>
        <button class="button" type="button" disabled={custom.length >= s.maxCustom} onclick={() => openForm()}>Add search engine</button>
      </div>
    {/if}
  </div>
{/if}

<style>
  /* Mirrors the card/row/switch styles of Settings.svelte (scoped there). */
  h3 {
    margin: var(--space-4) 0 var(--space-2);
    font-size: var(--text-sm);
    font-weight: var(--weight-semibold);
    color: var(--text-secondary);
    scroll-margin-top: 76px;
  }
  .intro {
    margin: 0 0 var(--space-2);
  }
  .card {
    border-radius: var(--radius-lg);
    background: var(--surface);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    overflow: hidden;
  }
  .row {
    display: flex;
    align-items: center;
    gap: var(--space-4);
    min-height: 52px;
    margin: 0;
    padding: var(--space-3) var(--space-4);
    scroll-margin-top: 76px;
  }
  .row + .row {
    border-top: var(--border-w) solid var(--border);
  }
  .row.engine {
    gap: var(--space-2);
    min-height: 48px;
  }
  .row.column {
    flex-direction: column;
    align-items: stretch;
    gap: var(--space-3);
  }
  .text {
    display: flex;
    flex: 1;
    flex-direction: column;
    gap: 2px;
    min-width: 0;
  }
  .label {
    font-weight: var(--weight-medium);
  }
  .url {
    overflow: hidden;
    font-size: var(--text-xs);
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .hint.error {
    color: var(--warning);
  }
  .badge {
    display: inline-block;
    margin-left: var(--space-1);
    padding: 0 6px;
    border-radius: var(--radius-full);
    background: var(--surface-hover);
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
    vertical-align: 1px;
  }
  .field {
    height: var(--control-h);
    padding: 0 var(--space-2);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    background: var(--surface);
  }
  .keyword {
    flex: none;
    width: 110px;
    font-family: var(--font-mono);
  }
  select {
    min-width: 180px;
  }
  .grid {
    display: grid;
    grid-template-columns: 1fr 1fr;
    gap: var(--space-3);
  }
  .grid label {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    font-size: var(--text-sm);
    color: var(--text-secondary);
  }
  .grid .wide {
    grid-column: 1 / -1;
  }
  .grid .field {
    width: 100%;
    color: var(--text-primary);
  }
  .actions {
    display: flex;
    gap: var(--space-2);
  }
  kbd {
    padding: 0 4px;
    border-radius: var(--radius-sm);
    box-shadow: inset 0 0 0 var(--border-w) var(--border-strong);
    font-family: var(--font-mono);
    font-size: var(--text-xs);
  }
  .switch {
    appearance: none;
    position: relative;
    flex: none;
    width: 36px;
    height: 20px;
    margin: 0;
    border-radius: var(--radius-full);
    background: var(--border-strong);
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .switch::after {
    content: '';
    position: absolute;
    top: 2px;
    left: 2px;
    width: 16px;
    height: 16px;
    border-radius: 50%;
    background: var(--surface);
    box-shadow: 0 1px 2px rgb(0 0 0 / 0.25);
    transition: transform var(--motion-standard) var(--ease-standard);
  }
  .switch:checked {
    background: var(--accent);
  }
  .switch:checked::after {
    transform: translateX(16px);
  }
</style>
