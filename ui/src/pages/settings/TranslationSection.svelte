<script lang="ts">
  // Translation section of veyra://settings/#translation (TRN-003): quick translate of selected text, page
  // translation, the on-device language files (TRN-009) and the optional AI provider (TRN-002, TRN-010). A lazy
  // chunk (sections.ts) using the shared row markup (settings.css) and controls (src/lib/controls/).
  // Contract: docs/bridge/translate.md; data layer: translateApi.ts.
  import { onMount } from 'svelte';
  import type { SectionProps } from './sections';
  import { onPageEvent } from './api';
  import {
    megabytes,
    parseModels,
    parseSettings,
    translateApi,
    type ConfigPatch,
    type ModelPair,
    type Provider,
    type TranslateSettings,
  } from './translateApi';
  import StatePanel from '../../components/feedback/StatePanel.svelte';
  import Select from '../../lib/controls/Select.svelte';
  import Segmented from '../../lib/controls/Segmented.svelte';
  import Slider from '../../lib/controls/Slider.svelte';
  import Switch from '../../lib/controls/Switch.svelte';

  let { say, show }: SectionProps = $props();

  let s = $state.raw<TranslateSettings | null>(null);
  let failed = $state(false);
  let keyInput = $state('');
  let siteInput = $state('');
  let baseInput = $state<string | null>(null);
  let modelInput = $state<string | null>(null);
  let testing = $state(false);
  let testResult = $state('');
  let liveDelay = $state<number | null>(null);
  const message = (e: unknown) => (e instanceof Error ? e.message : String(e));
  const isMac = typeof navigator !== 'undefined' && /Mac/.test(navigator.platform);

  async function load(): Promise<void> {
    try {
      s = await translateApi.get();
      failed = false;
    } catch {
      failed = true;
    }
  }

  onMount(() => {
    void load();
    return onPageEvent((e) => {
      try {
        if (e.event === 'translate.config') s = parseSettings(e.data);
        else if (e.event === 'translate.models' && s) s = { ...s, models: parseModels(e.data) };
      } catch {
        /* Malformed event: keep the current state. */
      }
    });
  });

  async function update(patch: ConfigPatch): Promise<boolean> {
    try {
      s = await translateApi.set(patch);
      return true;
    } catch (e) {
      say(`Could not change the setting: ${message(e)}`, true);
      return false;
    }
  }

  const name = (code: string) => s?.languages.find((l) => l.code === code)?.name ?? code;
  const langOptions = $derived((s?.languages ?? []).map((l) => ({ value: l.code, label: l.native && l.native !== l.name ? `${l.name} — ${l.native}` : l.name })));

  const MODES = [
    { value: 'auto', label: 'As soon as I select text' },
    { value: 'modifier', label: 'When I hold a key while selecting' },
    { value: 'button', label: 'Show a small Translate button' },
    { value: 'off', label: 'Off (menu and shortcut only)' },
  ] as const;
  const MODIFIERS = [
    { value: 'alt', label: isMac ? 'Option' : 'Alt' },
    { value: 'ctrl', label: isMac ? 'Control' : 'Ctrl' },
    { value: 'shift', label: 'Shift' },
  ] as const;
  const CLAUDE_MODELS = [
    { value: 'claude-sonnet-5-5', label: 'Claude Sonnet 5.5 (best quality)' },
    { value: 'claude-haiku-5-5', label: 'Claude Haiku 5.5 (faster)' },
  ];

  // --- lists (always / never languages, never sites)
  async function addLang(list: 'always' | 'never', code: string): Promise<boolean> {
    if (!s || !code) return false;
    const cur = s.config.page[list];
    if (cur.includes(code)) return false;
    const other = list === 'always' ? 'never' : 'always';
    await update({ page: { [list]: [...cur, code], [other]: s.config.page[other].filter((c) => c !== code) } });
    return false;
  }
  function removeLang(list: 'always' | 'never', code: string): void {
    if (s) void update({ page: { [list]: s.config.page[list].filter((c) => c !== code) } });
  }
  async function addSite(): Promise<void> {
    const site = siteInput.trim().toLowerCase();
    if (!s || !site) return;
    if (await update({ page: { neverSites: [...s.config.page.neverSites, site] } })) siteInput = '';
  }
  function removeSite(site: string): void {
    if (s) void update({ page: { neverSites: s.config.page.neverSites.filter((x) => x !== site) } });
  }

  // --- models
  function pairState(p: ModelPair): string {
    if (p.state === 'ready') return 'On this device';
    if (p.state === 'failed') return `Download failed: ${p.error || 'unknown error'}`;
    if (p.state === 'verifying') return 'Checking…';
    if (p.state === 'queued') return 'Waiting…';
    if (p.state === 'downloading') return `Downloading… ${Math.round((100 * p.received) / Math.max(1, p.bytes))}%`;
    return `${megabytes(p.bytes + (s && s.models.engine.state !== 'ready' ? s.models.engine.bytes : 0))} download`;
  }
  async function download(id: string): Promise<void> {
    try {
      const models = await translateApi.download(id);
      if (s) s = { ...s, models };
    } catch (e) {
      say(`Could not start the download: ${message(e)}`, true);
    }
  }
  async function remove(p: ModelPair): Promise<void> {
    try {
      const models = await translateApi.remove(p.id);
      if (s) s = { ...s, models };
      say(`${name(p.from)} → ${name(p.to)} removed from this device`);
    } catch (e) {
      say(`Could not remove the files: ${message(e)}`, true);
    }
  }

  // --- AI provider
  async function saveKey(provider: Provider): Promise<void> {
    const key = keyInput.trim();
    if (!key) return;
    try {
      s = await translateApi.setKey(provider, key);
      keyInput = '';
      say('API key saved in this computer’s keystore');
    } catch (e) {
      say(`Could not save the key: ${message(e)}`, true);
    }
  }
  async function clearKey(provider: Provider): Promise<void> {
    try {
      s = await translateApi.clearKey(provider);
      say('API key removed');
    } catch (e) {
      say(`Could not remove the key: ${message(e)}`, true);
    }
  }
  async function test(): Promise<void> {
    testing = true;
    testResult = '';
    try {
      const r = await translateApi.test();
      testResult = `“bank” → ${r.meaning || '?'} · ${r.translation} (${(r.ms / 1000).toFixed(1)} s)`;
    } catch (e) {
      testResult = `Failed: ${message(e)}`;
    } finally {
      testing = false;
    }
  }
</script>

{#if failed}
  <div class="card"><div class="row"><StatePanel compact kind="error" title="Translation settings are not available." action={{ label: 'Try again', run: load }} /></div></div>
{:else if !s}
  <div class="card"><div class="row"><StatePanel compact kind="loading" /></div></div>
{:else}
  {@const c = s.config}
  {@const ai = c.engines.ai}
  {#if show('translate-selection')}
    <h3>Selected text</h3>
    <div class="card" id="translate-selection">
      <div class="row">
        <div class="text">
          <label class="label" for="trn-mode">Translate selected text</label>
          <span class="hint">A small card next to the selection shows what a word means in its sentence, and the whole sentence. Also in the right-click menu and with {isMac ? '⌘⇧U' : 'Ctrl+Shift+U'}.</span>
        </div>
        <Select id="trn-mode" value={c.selection.mode} options={MODES} onchange={(mode) => update({ selection: { mode } })} />
      </div>
      {#if c.selection.mode === 'auto'}
        <div class="row">
          <div class="text">
            <label class="label" for="trn-delay">Wait before showing</label>
            <span class="hint">{liveDelay ?? c.selection.delayMs} ms after the selection stops changing.</span>
          </div>
          <Slider id="trn-delay" min={0} max={1500} step={50} value={liveDelay ?? c.selection.delayMs} valuetext="{liveDelay ?? c.selection.delayMs} ms"
            oninput={(e) => (liveDelay = e.currentTarget.valueAsNumber)}
            onchange={async (e) => { await update({ selection: { delayMs: e.currentTarget.valueAsNumber } }); liveDelay = null; }} />
        </div>
      {:else if c.selection.mode === 'modifier'}
        <div class="row">
          <div class="text"><label class="label" for="trn-mod">Key to hold</label></div>
          <Select id="trn-mod" value={c.selection.modifier} options={MODIFIERS} onchange={(modifier) => update({ selection: { modifier } })} />
        </div>
      {/if}
      <div class="row">
        <div class="text">
          <label class="label" for="trn-from">Text in</label>
          <span class="hint">Selections in other languages are left alone (the menu translates any language).</span>
        </div>
        <Select id="trn-from" value={c.selection.from} options={langOptions} onchange={(from) => update({ selection: { from } })} />
      </div>
      <div class="row">
        <div class="text"><label class="label" for="trn-to">Translates into</label></div>
        <Select id="trn-to" value={c.selection.to} options={langOptions} onchange={(to) => update({ selection: { to } })} />
      </div>
      <div class="row">
        <div class="text">
          <label class="label" for="trn-both">Both ways</label>
          <span class="hint">Text in {name(c.selection.to)} translates into {name(c.selection.from)}.</span>
        </div>
        <Switch id="trn-both" checked={c.selection.both} onchange={(e) => update({ selection: { both: e.currentTarget.checked } })} />
      </div>
      <div class="row">
        <div class="text">
          <label class="label" for="trn-speak">Listen button</label>
          <span class="hint">Reads the selected words aloud with your system’s voices.</span>
        </div>
        <Switch id="trn-speak" checked={c.selection.speak} onchange={(e) => update({ selection: { speak: e.currentTarget.checked } })} />
      </div>
    </div>
  {/if}

  {#if show('translate-pages')}
    <h3>Pages</h3>
    <div class="card" id="translate-pages">
      <div class="row">
        <div class="text">
          <label class="label" for="trn-target">Translate pages into</label>
          <span class="hint">{isMac ? '⌘⇧Y' : 'Ctrl+Shift+Y'} translates the page or shows the original again.</span>
        </div>
        <Select id="trn-target" value={c.page.target} options={langOptions} onchange={(target) => update({ page: { target } })} />
      </div>
      <div class="row">
        <div class="text">
          <label class="label" for="trn-offer">Offer to translate</label>
          <span class="hint">A quiet button in the sidebar when a page is in another language.</span>
        </div>
        <Switch id="trn-offer" checked={c.page.offer} onchange={(e) => update({ page: { offer: e.currentTarget.checked } })} />
      </div>
      {#each [['always', 'Always translate', 'Pages in these languages are translated as they open.'], ['never', 'Never offer for', 'No offer for pages in these languages.']] as const as [list, title, hint] (list)}
        <div class="row column">
          <div class="text"><span class="label" id="trn-{list}-l">{title}</span><span class="hint">{hint}</span></div>
          {#if c.page[list].length}
            <ul class="list" aria-labelledby="trn-{list}-l">
              {#each c.page[list] as code (code)}
                <li><span>{name(code)}</span><button class="link-button" type="button" onclick={() => removeLang(list, code)} aria-label="Remove {name(code)}">Remove</button></li>
              {/each}
            </ul>
          {/if}
          <div class="add">
            <Select value="" placeholder="Add a language…" label="Add a language to {title}" options={langOptions.filter((o) => !c.page[list].includes(o.value))} onchange={(code) => addLang(list, code)} />
          </div>
        </div>
      {/each}
      <div class="row column">
        <div class="text"><span class="label" id="trn-sites-l">Never translate these sites</span><span class="hint">Subdomains included.</span></div>
        {#if c.page.neverSites.length}
          <ul class="list" aria-labelledby="trn-sites-l">
            {#each c.page.neverSites as site (site)}
              <li><span class="mono">{site}</span><button class="link-button" type="button" onclick={() => removeSite(site)} aria-label="Remove {site}">Remove</button></li>
            {/each}
          </ul>
        {/if}
        <form class="add" onsubmit={(e) => { e.preventDefault(); void addSite(); }}>
          <input class="field" type="text" bind:value={siteInput} placeholder="example.com" spellcheck="false" autocomplete="off" aria-label="Site" maxlength="253" />
          <button class="button" type="submit" disabled={!siteInput.trim()}>Add</button>
        </form>
      </div>
    </div>
  {/if}

  {#if show('translate-models')}
    <h3>On this device</h3>
    <div class="card" id="translate-models">
      <div class="row">
        <div class="text">
          <span class="label">Private, offline translation</span>
          <span class="hint">Mozilla’s Firefox Translations models run inside Veyra: your text never leaves this computer. Each language pair is a one-time download, kept until you remove it.</span>
          {#if !s.models.available}<span class="hint warn">Downloads are not available in this build (no update server).</span>{/if}
        </div>
      </div>
      {#each s.models.pairs as p (p.id)}
        <div class="row">
          <div class="text">
            <span class="label">{name(p.from)} → {name(p.to)}</span>
            <span class="hint" class:warn={p.state === 'failed'}>{pairState(p)}</span>
          </div>
          {#if p.state === 'ready'}
            <button class="button small" type="button" onclick={() => remove(p)}>Remove</button>
          {:else if p.state === 'none' || p.state === 'failed'}
            <button class="button small" type="button" disabled={!s.models.available} onclick={() => download(p.id)}>{p.state === 'failed' ? 'Try again' : 'Download'}</button>
          {:else}
            <button class="button small" type="button" onclick={() => remove(p)}>Cancel</button>
          {/if}
        </div>
      {/each}
    </div>
  {/if}

  {#if show('translate-ai')}
    <h3>AI provider</h3>
    <div class="card" id="translate-ai">
      <div class="row">
        <div class="text">
          <label class="label" for="trn-ai">Use an AI provider</label>
          <span class="hint">Optional, for languages this device cannot translate yet or for the most natural wording. When it is used, the text you translate is sent to the provider (the card and the sidebar say so). Never used in private windows.</span>
        </div>
        <Switch id="trn-ai" checked={ai.enabled} onchange={(e) => update({ engines: { ai: { enabled: e.currentTarget.checked } } })} />
      </div>
      {#if ai.enabled}
        <div class="row">
          <div class="text"><span class="label" id="trn-order-l">Which first</span><span class="hint">The other one is used when the first cannot translate.</span></div>
          <Segmented name="trn-order" labelledby="trn-order-l" value={c.engines.order[0] === 'ai' ? 'ai' : 'local'}
            options={[['local', 'This device'], ['ai', 'AI provider']] as const}
            onchange={(first) => update({ engines: { order: first === 'ai' ? ['ai', 'local'] : ['local', 'ai'] } })} />
        </div>
        <div class="row">
          <div class="text"><span class="label" id="trn-prov-l">Provider</span></div>
          <Segmented name="trn-prov" labelledby="trn-prov-l" value={ai.provider}
            options={[['anthropic', 'Anthropic (Claude)'], ['openai', 'OpenAI-compatible']] as const}
            onchange={(provider) => { keyInput = ''; void update({ engines: { ai: { provider } } }); }} />
        </div>
        {#if ai.provider === 'anthropic'}
          <div class="row">
            <div class="text"><label class="label" for="trn-model">Model</label></div>
            <Select id="trn-model" value={ai.anthropicModel} options={CLAUDE_MODELS.some((m) => m.value === ai.anthropicModel) ? CLAUDE_MODELS : [...CLAUDE_MODELS, { value: ai.anthropicModel, label: ai.anthropicModel }]}
              onchange={(anthropicModel) => update({ engines: { ai: { anthropicModel } } })} />
          </div>
        {:else}
          <div class="row">
            <div class="text">
              <label class="label" for="trn-base">Server address</label>
              <span class="hint">An https:// address, or http:// on this computer or your network (Ollama: http://localhost:11434/v1).</span>
            </div>
            <input id="trn-base" class="field" type="url" spellcheck="false" autocomplete="off" placeholder="http://localhost:11434/v1"
              value={baseInput ?? ai.openaiBase} oninput={(e) => (baseInput = e.currentTarget.value)}
              onchange={async (e) => { if (await update({ engines: { ai: { openaiBase: e.currentTarget.value.trim() } } })) baseInput = null; }} />
          </div>
          <div class="row">
            <div class="text"><label class="label" for="trn-omodel">Model</label></div>
            <input id="trn-omodel" class="field" type="text" spellcheck="false" autocomplete="off" placeholder="llama3.1:8b"
              value={modelInput ?? ai.openaiModel} oninput={(e) => (modelInput = e.currentTarget.value)}
              onchange={async (e) => { if (await update({ engines: { ai: { openaiModel: e.currentTarget.value.trim() } } })) modelInput = null; }} />
          </div>
        {/if}
        <div class="row">
          <div class="text">
            <label class="label" for="trn-key">API key</label>
            <span class="hint">
              {#if s.keys[ai.provider]}A key is saved in this computer’s keystore (never in settings, sync or logs).{:else if ai.provider === 'openai'}Not needed for a server on this computer.{:else}From console.anthropic.com. Stored in this computer’s keystore only.{/if}
            </span>
          </div>
          <form class="add" onsubmit={(e) => { e.preventDefault(); void saveKey(ai.provider); }}>
            <input id="trn-key" class="field" type="password" bind:value={keyInput} placeholder={s.keys[ai.provider] ? 'Replace the key' : 'Paste the key'} autocomplete="off" spellcheck="false" maxlength="512" />
            <button class="button" type="submit" disabled={!keyInput.trim()}>Save</button>
            {#if s.keys[ai.provider]}<button class="button" type="button" onclick={() => clearKey(ai.provider)}>Remove</button>{/if}
          </form>
        </div>
        <div class="row">
          <div class="text">
            <span class="label">Try it</span>
            <span class="hint" aria-live="polite">{testResult || 'Translates one short sentence with the provider.'}</span>
          </div>
          <button class="button small" type="button" disabled={testing || !s.aiReady} onclick={test}>{testing ? 'Translating…' : 'Test'}</button>
        </div>
      {/if}
    </div>
  {/if}
{/if}
