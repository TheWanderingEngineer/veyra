<script lang="ts">
  // The Shields section of veyra://settings/ (SHLD-001..SHLD-005, PRIV-012, PRIV-013): global level, tracking
  // parameters, GPC, filter lists, site lists and import/export. Lazily loaded (sections.ts); Settings.svelte draws
  // the <section> and its heading; SHLD-007: custom rules and the elements hidden with the element picker; events arrive through onPageEvent; SHLD-002 lists added by address; SEC-023 sites allowed to open pop-ups. Data layer: ./shieldsApi.ts.
  import { onMount } from 'svelte';
  import Radio from '../../lib/controls/Radio.svelte';
  import Select from '../../lib/controls/Select.svelte';
  import Switch from '../../lib/controls/Switch.svelte';
  import { onPageEvent } from './api';
  import {
    parseRules,
    parseSettings,
    rulesBySite,
    shields,
    shieldsRules,
    type Level,
    type RuleError,
    type ShieldsRules,
    type ShieldsSettings,
    type FingerprintLevel,
    type Toggle,
  } from './shieldsApi';
  import { toast } from '../../lib/toast';
  import StatePanel from '../../components/feedback/StatePanel.svelte';

  const LEVELS: { id: Level; label: string; hint: string }[] = [
    { id: 'off', label: 'Off', hint: 'Nothing is blocked.' },
    {
      id: 'standard',
      label: 'Standard',
      hint: 'Blocks ads, trackers and cookie banners; avoids rules that often break sites (third-party requests only).',
    },
    { id: 'aggressive', label: 'Aggressive', hint: 'Also blocks first-party trackers and annoyances (may break some sites).' },
  ];
  const TOGGLES: { key: Toggle; label: string; hint: string }[] = [
    { key: 'stripTrackingParams', label: 'Remove tracking parameters from links', hint: 'For example utm_source and fbclid.' },
    { key: 'gpc', label: 'Send Global Privacy Control signal', hint: 'Tells websites not to sell or share your data.' },
    { key: 'autoUpdate', label: 'Update filter lists automatically', hint: 'Applies to every profile.' },
  ];
  // PRIV-018.
  const FINGERPRINTING: { value: FingerprintLevel; label: string }[] = [
    { value: 'standard', label: 'Standard' },
    { value: 'off', label: 'Off' },
  ];

  const SITE_LISTS = [
    { id: 'allow', title: 'Sites with Shields off', hint: 'Nothing is blocked on these sites.', add: 'Turn off for site' },
    { id: 'block', title: 'Always blocked', hint: 'Requests to these hosts and their subdomains are always blocked.', add: 'Block host' },
  ] as const;

  let s: ShieldsSettings | null = $state.raw(null);
  let failed = $state(false);
  let drafts = $state({ allow: '', block: '' });
  let rejected = $state({ allow: [] as string[], block: [] as string[] });
  let exported = $state('');
  let importText = $state('');
  let exportField: HTMLTextAreaElement | undefined = $state();
  // SHLD-007: custom rules (draft = the text in the editor) and picked elements.
  let rules = $state.raw<ShieldsRules | null>(null);
  let draft = $state('');
  let draftErrors = $state.raw<RuleError[]>([]);
  let savingRules = $state(false);
  let rulesField: HTMLTextAreaElement | undefined = $state();
  const rulesDirty = $derived(rules !== null && draft !== rules.customRules);
  const picked = $derived(rulesBySite(rules?.pickerRules ?? []));
  let validateTimer: ReturnType<typeof setTimeout> | undefined;

  const message = (e: unknown) => (e instanceof Error ? e.message : String(e));
  /** Results and failures: a toast (UI-031). */
  const say = (text: string, error = false) => void toast(text, error ? { kind: 'error' } : undefined);

  async function load(): Promise<void> {
    try {
      s = await shields.get();
      failed = false;
    } catch {
      failed = s === null;
    }
  }

  /**
   * Runs a change that replies with the new settings; shows `error` on failure. `revert` puts a control the user
   * changed back (its value did not change in the state, so Svelte would not touch it).
   */
  async function apply(change: () => Promise<ShieldsSettings>, error: string, revert?: () => void): Promise<void> {
    try {
      s = await change();
    } catch (e) {
      revert?.();
      say(`${error}: ${message(e)}`, true);
      void load();
    }
  }

  function toggle(input: HTMLInputElement, change: (on: boolean) => Promise<ShieldsSettings>, error: string): void {
    void apply(() => change(input.checked), error, () => (input.checked = !input.checked));
  }

  function setLevel(level: Level): void {
    void apply(() => shields.setLevel(level), 'Could not change the level', () => {
      for (const r of document.querySelectorAll<HTMLInputElement>('input[name="shields-level"]')) r.checked = r.value === s?.level;
    });
  }

  async function loadRules(): Promise<void> {
    try {
      const r = await shieldsRules.get();
      rules = r;
      draft = r.customRules;
      draftErrors = r.errors;
    } catch {
      /* Not available (older browser side): the cards stay hidden. */
    }
  }

  /** A newer rules state (reply or event); keeps an unsaved draft. */
  function takeRules(r: ShieldsRules): void {
    const keep = rules !== null && draft !== rules.customRules;
    rules = r;
    if (!keep) {
      draft = r.customRules;
      draftErrors = r.errors;
    }
  }

  function draftChanged(): void {
    clearTimeout(validateTimer);
    const text = draft;
    validateTimer = setTimeout(async () => {
      try {
        const errors = await shieldsRules.validate(text);
        if (draft === text) draftErrors = errors;
      } catch {
        /* Keep the last result. */
      }
    }, 400);
  }

  async function saveRules(e: SubmitEvent): Promise<void> {
    e.preventDefault();
    savingRules = true;
    try {
      const r = await shieldsRules.set(draft);
      rules = r;
      draft = r.customRules;
      draftErrors = r.errors;
      const n = r.errors.length;
      say(n ? `Rules saved; ${n} line${n === 1 ? '' : 's'} will be ignored` : 'Rules saved');
    } catch (err) {
      say(`Could not save the rules: ${message(err)}`, true);
    } finally {
      savingRules = false;
    }
  }

  async function unhide(rule: string): Promise<void> {
    try {
      takeRules(await shieldsRules.removePicked(rule));
      say('The element is shown again');
    } catch (err) {
      say(`Could not undo: ${message(err)}`, true);
    }
  }

  /** Selects a line of the rules editor (from the error list). */
  function goToLine(line: number): void {
    if (!rulesField) return;
    const lines = rulesField.value.split('\n');
    const start = lines.slice(0, line - 1).reduce((n, l) => n + l.length + 1, 0);
    rulesField.focus();
    rulesField.setSelectionRange(start, start + (lines[line - 1]?.length ?? 0));
  }

  onMount(() => {
    void load();
    void loadRules();
    const off = onPageEvent((e) => {
      try {
        if (e.event === 'shields.settingsChanged') s = parseSettings(e.data);
        else if (e.event === 'shields.rulesChanged') takeRules(parseRules(e.data));
      } catch {
        /* Malformed event: keep the current state. */
      }
    });
    return () => {
      clearTimeout(validateTimer);
      off();
    };
  });

  // Progress normally arrives as shields.settingsChanged; poll as a fallback while an update runs.
  $effect(() => {
    if (!s?.updating) return;
    const t = setInterval(() => void load(), 3000);
    return () => clearInterval(t);
  });

  async function updateNow(): Promise<void> {
    try {
      await shields.updateLists();
      if (s) s = { ...s, updating: true };
    } catch (e) {
      say(`Could not start the update: ${message(e)}`, true);
    }
  }

  const listOf = (id: 'allow' | 'block') => (s ? (id === 'allow' ? s.allowlist : s.blocklist) : []);

  async function saveSiteList(id: 'allow' | 'block', entries: string[]): Promise<boolean> {
    try {
      const r = await shields.setSiteList(id, entries);
      s = r.settings;
      rejected[id] = r.rejected;
      return true;
    } catch (e) {
      say(`Could not save the list: ${message(e)}`, true);
      return false;
    }
  }

  async function addHost(e: SubmitEvent, id: 'allow' | 'block'): Promise<void> {
    e.preventDefault();
    const entries = drafts[id]
      .split(/[\s,]+/)
      .map((h) => h.trim().toLowerCase())
      .filter(Boolean);
    const current = listOf(id);
    const added = entries.filter((h) => !current.includes(h));
    if (added.length === 0) {
      drafts[id] = '';
      return;
    }
    // Keep only the rejected entries in the field, so they can be corrected.
    if (await saveSiteList(id, [...current, ...added])) drafts[id] = rejected[id].join(' ');
  }

  async function doExport(): Promise<void> {
    try {
      exported = await shields.exportText();
    } catch (e) {
      say(`Could not export: ${message(e)}`, true);
    }
  }

  async function copy(): Promise<void> {
    try {
      await navigator.clipboard.writeText(exported);
      say('Copied to the clipboard');
    } catch {
      exportField?.focus();
      exportField?.select();
      say('Press Ctrl+C to copy the selected text');
    }
  }

  async function doImport(e: SubmitEvent): Promise<void> {
    e.preventDefault();
    try {
      const r = await shields.importText(importText);
      s = r.settings;
      importText = '';
      const { allow, block, sites } = r.imported;
      say(`Imported ${allow} sites with Shields off, ${block} blocked hosts and ${sites} site levels`);
    } catch (err) {
      say(`Could not import: ${message(err)}`, true);
    }
  }

  // SHLD-002: lists added by address, and a few well-known ones (official addresses; nothing is bundled).
  const SUGGESTED = [
    { name: 'uBlock filters – Badware risks', hint: 'sites that push malware or scams', url: 'https://ublockorigin.github.io/uAssets/filters/badware.txt' },
    { name: 'uBlock filters – Annoyances', hint: 'pop-overs, newsletters, sticky banners', url: 'https://ublockorigin.github.io/uAssets/filters/annoyances-others.txt' },
    { name: 'AdGuard Base', hint: 'ads EasyList misses', url: 'https://filters.adtidy.org/extension/ublock/filters/2_without_easylist.txt' },
    { name: 'Liste AR', hint: 'ads on Arabic sites', url: 'https://easylist-downloads.adblockplus.org/liste_ar.txt' },
    { name: "Fanboy's Social Blocking List", hint: 'social media buttons and widgets', url: 'https://easylist.to/easylist/fanboy-social.txt' },
  ];
  let listUrl = $state('');
  let addingList = $state(false);
  const suggestions = $derived(SUGGESTED.filter((sg) => !s?.userLists.some((l) => l.url === sg.url)));
  const hostOf = (url: string) => {
    try {
      return new URL(url).hostname;
    } catch {
      return url;
    }
  };

  async function addList(e: SubmitEvent | null, url = listUrl.trim()): Promise<void> {
    e?.preventDefault();
    if (!url) return;
    addingList = true;
    try {
      s = (await shields.addList(url)).settings;
      if (url === listUrl.trim()) listUrl = '';
      say('List added; downloading it');
    } catch (err) {
      say(`Could not add the list: ${message(err)}`, true);
    } finally {
      addingList = false;
    }
  }

  function when(ms: number): string {
    if (!ms) return 'never';
    const d = Date.now() - ms;
    if (d < 0) return new Date(ms).toLocaleDateString();
    if (d < 60_000) return 'just now';
    if (d < 3_600_000) return `${Math.floor(d / 60_000)} min ago`;
    if (d < 86_400_000) return `${Math.floor(d / 3_600_000)} h ago`;
    return new Date(ms).toLocaleDateString();
  }
</script>

{#if !s}
  <div class="card">
    <div class="row">
      {#if failed}
        <StatePanel compact kind="error" title="Shields are not available." action={{ label: 'Try again', run: load }} />
      {:else}
        <StatePanel compact kind="loading" />
      {/if}
    </div>
  </div>
{:else}
  {@const st = s}
  <div class="card">
    <div class="row column" id="shields-level">
      <fieldset>
        <legend>Blocking level</legend>
        {#each LEVELS as l (l.id)}
          <label class="choice">
            <Radio name="shields-level" value={l.id} checked={st.level === l.id} onchange={() => setLevel(l.id)} />
            <span class="text">
              <span class="label">{l.label}</span>
              <span class="hint">{l.hint}</span>
            </span>
          </label>
        {/each}
      </fieldset>
      <p class="hint">Private windows always use at least Standard.</p>
    </div>
  </div>

  <h3>Protections</h3>
  <div class="card">
    {#each TOGGLES as t (t.key)}
      <div class="row">
        <div class="text">
          <label class="label" for="sh-{t.key}">{t.label}</label>
          <span class="hint">{t.hint}</span>
        </div>
        <Switch
          id="sh-{t.key}"
          checked={st[t.key]}
          onchange={(e) => toggle(e.currentTarget, (on) => shields.setToggle(t.key, on), 'Could not change the setting')}
        />
      </div>
    {/each}
    <div class="row" id="shields-fingerprint">
      <div class="text">
        <label class="label" for="sh-fingerprint">Fingerprint protection</label>
        <span class="hint">
          Sites get slightly different canvas, WebGL and audio readouts and fewer hardware details, different for each
          site and each time Veyra starts, so they cannot recognize you by your device. Turn it off for one site from
          the Shields button if the site misbehaves.
        </span>
      </div>
      <Select
        id="sh-fingerprint"
        value={st.fingerprinting}
        options={FINGERPRINTING}
        onchange={async (v) => {
          try {
            s = await shields.setFingerprinting(v);
            return true;
          } catch (e) {
            say(`Could not change fingerprint protection: ${message(e)}`, true);
            return false;
          }
        }}
      />
    </div>
    {#if st.fingerprintAllow.length > 0}
      <div class="row column">
        <div class="text">
          <span class="label">Sites without fingerprint protection</span>
        </div>
        <ul class="list">
          {#each st.fingerprintAllow as host (host)}
            <li>
              <span class="mono">{host}</span>
              <button class="link-button" type="button" aria-label="Protect {host} again" onclick={() => apply(() => shields.setFingerprintSite(host, true), 'Could not change the site')}>Remove</button>
            </li>
          {/each}
        </ul>
      </div>
    {/if}
  </div>

  <h3 id="shields-lists">Filter lists</h3>
  <div class="card">
    {#each st.lists as l (l.id)}
      <div class="row">
        <div class="text">
          <span class="label">
            <label for="sh-list-{l.id}">{l.name}</label>
            {#if l.level === 'aggressive'}<span class="badge">Aggressive</span>{/if}
          </span>
          <span class="hint">
            {#if l.status === 'updating'}
              Updating…
            {:else if l.source === 'bundled'}
              Bundled snapshot{l.updated ? ` from ${new Date(l.updated).toLocaleDateString()}` : ''}
            {:else}
              Updated {when(l.updated)}
            {/if}
            {#if l.license}· {l.license}{/if}
          </span>
          {#if l.status === 'error' && l.error}<span class="hint error">Last update failed: {l.error}</span>{/if}
        </div>
        <Switch
          id="sh-list-{l.id}"
          checked={l.enabled}
          onchange={(e) => toggle(e.currentTarget, (on) => shields.setList(l.id, on), `Could not change ${l.name}`)}
        />
      </div>
    {:else}
      <div class="row"><p class="hint">No filter lists.</p></div>
    {/each}
    <div class="row">
      <div class="text">
        <span class="hint">{st.updating ? 'Checking for updates…' : `Last checked: ${when(st.lastCheck)}`}</span>
      </div>
      <button class="button" type="button" disabled={st.updating} onclick={updateNow}>Update now</button>
    </div>
  </div>

  <h3 id="shields-userlists">Lists you added</h3>
  <div class="card">
    {#each st.userLists as l (l.id)}
      <div class="row">
        <div class="text">
          <span class="label"><label for="sh-ul-{l.id}">{l.title || hostOf(l.url)}</label></span>
          <span class="hint mono clip" title={l.url}>{l.url}</span>
          <span class="hint">
            {#if l.status === 'updating'}
              Downloading…
            {:else if l.updated}
              {l.rules.toLocaleString()} {l.rules === 1 ? 'rule' : 'rules'} · updated {when(l.updated)}
            {:else}
              Not downloaded yet
            {/if}
          </span>
          {#if l.status === 'error' && l.error}
            <span class="hint error">Download failed: {l.error}{l.updated ? ' (the last good copy stays in use)' : ''}</span>
          {/if}
          <span class="add">
            <button class="link-button" type="button" disabled={l.status === 'updating'} aria-label="Update {l.title || l.url} now" onclick={() => apply(() => shields.refreshList(l.id), 'Could not update the list')}>Update</button>
            <button class="link-button" type="button" aria-label="Remove {l.title || l.url}" onclick={() => apply(() => shields.removeList(l.id), 'Could not remove the list')}>Remove</button>
          </span>
        </div>
        <Switch
          id="sh-ul-{l.id}"
          checked={l.enabled}
          onchange={(e) => toggle(e.currentTarget, (on) => shields.setList(l.id, on), 'Could not change the list')}
        />
      </div>
    {/each}
    <form class="row column" onsubmit={addList}>
      <div class="text">
        <label class="label" for="sh-ul-add">Add a filter list</label>
        <span class="hint">
          The https:// address of a list in Adblock Plus / uBlock Origin format. Veyra downloads it from that address only,
          then once a day. Only add lists you trust: a list can block or hide anything.
        </span>
      </div>
      <div class="add">
        <input class="field" id="sh-ul-add" type="url" bind:value={listUrl} placeholder="https://example.com/filters.txt" spellcheck="false" autocomplete="off" disabled={st.userLists.length >= st.maxUserLists} />
        <button class="button" type="submit" disabled={!listUrl.trim() || addingList || st.userLists.length >= st.maxUserLists}>Add list</button>
      </div>
      {#if st.userLists.length >= st.maxUserLists}<p class="hint">At most {st.maxUserLists} lists can be added.</p>{/if}
      {#if suggestions.length > 0 && st.userLists.length < st.maxUserLists}
        <div class="text">
          <span class="hint">Well-known lists (from their official addresses):</span>
        </div>
        <ul class="list">
          {#each suggestions as sg (sg.url)}
            <li>
              <span class="text"><span>{sg.name}</span> <span class="hint">{sg.hint}</span></span>
              <button class="link-button" type="button" disabled={addingList} aria-label="Add {sg.name}" onclick={() => addList(null, sg.url)}>Add</button>
            </li>
          {/each}
        </ul>
      {/if}
    </form>
  </div>

  <h3 id="shields-sites">Sites</h3>
  <div class="card">
    {#each SITE_LISTS as sl (sl.id)}
      {@const hosts = sl.id === 'allow' ? st.allowlist : st.blocklist}
      <div class="row column">
        <div class="text">
          <span class="label">{sl.title}</span>
          <span class="hint">{sl.hint}</span>
        </div>
        {#if hosts.length > 0}
          <ul class="list">
            {#each hosts as host (host)}
              <li>
                <span class="mono">{host}</span>
                <button class="link-button" type="button" aria-label="Remove {host} from {sl.title}" onclick={() => saveSiteList(sl.id, hosts.filter((h) => h !== host))}>Remove</button>
              </li>
            {/each}
          </ul>
        {/if}
        <form class="add" onsubmit={(e) => addHost(e, sl.id)}>
          <input class="field" type="text" bind:value={drafts[sl.id]} placeholder="example.com" aria-label="{sl.title}: host to add" spellcheck="false" autocomplete="off" />
          <button class="button" type="submit" disabled={!drafts[sl.id].trim()}>{sl.add}</button>
        </form>
        {#if rejected[sl.id].length > 0}
          <p class="hint error" role="alert">Not a host name: {rejected[sl.id].join(', ')}</p>
        {/if}
      </div>
    {/each}
    <div class="row column">
      <div class="text">
        <span class="label">Sites with their own level</span>
        <span class="hint">Set from the Shields button in the sidebar.</span>
      </div>
      {#if st.siteLevels.length > 0}
        <ul class="list">
          {#each st.siteLevels as sl (sl.host)}
            <li>
              <span class="mono">{sl.host} <span class="badge">{sl.level === 'aggressive' ? 'Aggressive' : 'Standard'}</span></span>
              <button
                class="link-button"
                type="button"
                aria-label="Use the default level for {sl.host}"
                onclick={() => apply(() => shields.setSite(sl.host, { level: 'default' }), 'Could not reset the site level')}>Use default</button
              >
            </li>
          {/each}
        </ul>
      {:else}
        <p class="hint">None.</p>
      {/if}
    </div>
    <div class="row column" id="shields-popups">
      <div class="text">
        <span class="label">Sites that may open pop-ups</span>
        <span class="hint">Shields block pop-ups and new tabs you did not ask for. Allow a site from the Shields button in the sidebar.</span>
      </div>
      {#if st.popupAllow.length > 0}
        <ul class="list">
          {#each st.popupAllow as host (host)}
            <li>
              <span class="mono">{host}</span>
              <button class="link-button" type="button" aria-label="Block pop-ups on {host} again" onclick={() => apply(() => shields.setPopups(host, false), 'Could not change the site')}>Remove</button>
            </li>
          {/each}
        </ul>
      {:else}
        <p class="hint">None.</p>
      {/if}
    </div>
  </div>

  {#if rules}
    {@const r = rules}
    <h3 id="shields-rules">Custom rules</h3>
    <div class="card">
      <form class="row column" onsubmit={saveRules}>
        <div class="text">
          <label class="label" for="sh-rules">Your own filter rules</label>
          <span class="hint" id="sh-rules-hint">
            One rule per line, in Adblock Plus / uBlock Origin syntax: <span class="mono">||ads.example^</span> blocks a host,
            <span class="mono">example.com##.banner</span> hides elements, <span class="mono">!</span> starts a comment. Synced
            with your other settings.
          </span>
        </div>
        <textarea
          class="field"
          id="sh-rules"
          rows="8"
          maxlength={r.maxCustomBytes}
          spellcheck="false"
          autocomplete="off"
          aria-describedby="sh-rules-hint sh-rules-errors"
          aria-invalid={draftErrors.length > 0}
          bind:value={draft}
          bind:this={rulesField}
          oninput={draftChanged}
        ></textarea>
        <div id="sh-rules-errors" aria-live="polite">
          {#if draftErrors.length > 0}
            <p class="hint error">
              {draftErrors.length === 1
                ? 'This line is not a valid rule and will be ignored:'
                : `These ${draftErrors.length} lines are not valid rules and will be ignored:`}
            </p>
            <ul class="list errors">
              {#each draftErrors.slice(0, 50) as e (e.line)}
                <li>
                  <button class="link-button" type="button" onclick={() => goToLine(e.line)}>Line {e.line}</button>
                  <span class="hint error">{e.message}</span>
                  <span class="mono clip">{e.text}</span>
                </li>
              {/each}
            </ul>
          {/if}
        </div>
        <div class="add">
          <button class="button" type="submit" disabled={!rulesDirty || savingRules}>Save rules</button>
          {#if rulesDirty}
            <button class="button" type="button" onclick={() => ((draft = r.customRules), (draftErrors = r.errors))}>Discard changes</button>
          {/if}
        </div>
      </form>
    </div>

    <h3 id="shields-hidden">Hidden elements</h3>
    <div class="card">
      <div class="row column">
        <div class="text">
          <span class="label">Elements you hid</span>
          <span class="hint">Hide an element with "Hide element…" in the page's right-click menu or in the Shields panel.</span>
        </div>
        {#each picked as g (g.site)}
          <div class="site">
            <span class="label mono">{g.site}</span>
            <ul class="list">
              {#each g.rules as p (p.rule)}
                <li>
                  <span class="mono clip">{p.selector}</span>
                  <button class="link-button" type="button" aria-label="Show {p.selector} on {g.site} again" onclick={() => unhide(p.rule)}>Undo</button>
                </li>
              {/each}
            </ul>
          </div>
        {:else}
          <p class="hint">None.</p>
        {/each}
      </div>
    </div>
  {/if}

  <h3 id="shields-backup">Import and export</h3>
  <div class="card">
    <div class="row column">
      <div class="text">
        <span class="label">Export site lists</span>
        <span class="hint">Sites with Shields off, blocked hosts and site levels as text.</span>
      </div>
      {#if exported}
        <textarea class="field" readonly rows="5" aria-label="Exported Shields settings" value={exported} bind:this={exportField}></textarea>
      {/if}
      <div class="add">
        <button class="button" type="button" onclick={doExport}>{exported ? 'Export again' : 'Export'}</button>
        {#if exported}<button class="button" type="button" onclick={copy}>Copy</button>{/if}
      </div>
    </div>
    <form class="row column" onsubmit={doImport}>
      <div class="text">
        <label class="label" for="sh-import">Import site lists</label>
        <span class="hint">Paste an export. Entries are added to the current lists.</span>
      </div>
      <textarea class="field" id="sh-import" rows="4" maxlength="1048576" spellcheck="false" bind:value={importText}></textarea>
      <div class="add">
        <button class="button" type="submit" disabled={!importText.trim()}>Import</button>
      </div>
    </form>
  </div>
{/if}

<style>
  /* Cards, rows, lists, badges and controls: settings.css. */
  textarea {
    padding: var(--space-2) var(--space-3);
    font-family: var(--font-mono);
    font-size: var(--text-sm);
    resize: vertical;
  }
  .errors li {
    gap: var(--space-2);
    justify-content: flex-start;
  }
  .clip {
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .site + .site {
    margin-block-start: var(--space-3);
  }
</style>
