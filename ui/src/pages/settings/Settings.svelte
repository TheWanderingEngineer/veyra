<script lang="ts">
  // veyra://settings/ (section 22.8): searchable settings that apply immediately (UI-020), with deep links to
  // every section and setting (veyra://settings/#appearance, UI-022). Data and contracts: ./api.ts.
  import { onMount, tick } from 'svelte';
  import { api, isMock, type Engine, type HistorySettings, type NtpConfig, type Pref, type PrefValue, type Startup, type StartupMode, type Version } from './api';
  import { applyTheme, themeFromChange, THEMES, type ThemeName } from '../../lib/theme';

  // ------------------------------------------------------------------ search index

  const SECTIONS = [
    { id: 'profiles', title: 'Profiles' },
    { id: 'appearance', title: 'Appearance' },
    { id: 'search', title: 'Search' },
    { id: 'startup', title: 'On startup' },
    { id: 'newtab', title: 'New tab page' },
    { id: 'privacy', title: 'Privacy' },
    { id: 'shields', title: 'Shields' },
    { id: 'downloads', title: 'Downloads' },
    { id: 'memory', title: 'Memory' },
    { id: 'updates', title: 'Updates' },
    { id: 'about', title: 'About Veyra' },
  ] as const;
  type SectionId = (typeof SECTIONS)[number]['id'];

  /** Every setting row: its anchor id, section and the words the search field matches. */
  const ENTRIES: { id: string; section: SectionId; text: string }[] = [
    { id: 'profile-list', section: 'profiles', text: 'Profiles people add delete rename color avatar emoji picker startup' },
    { id: 'theme', section: 'appearance', text: 'Theme light dark system mode color scheme' },
    { id: 'search-engine', section: 'search', text: 'Search engine address bar default Brave DuckDuckGo Startpage Ecosia Google Bing' },
    { id: 'startup-mode', section: 'startup', text: 'Startup open new tab page continue where you left off restore session specific pages' },
    { id: 'ntp-style', section: 'newtab', text: 'Layout style search minimal clock' },
    { id: 'ntp-tiles', section: 'newtab', text: 'Shortcuts most visited sites tiles' },
    { id: 'ntp-clock', section: 'newtab', text: '24-hour clock time format' },
    { id: 'ntp-greeting', section: 'newtab', text: 'Greeting name' },
    { id: 'ntp-closed', section: 'newtab', text: 'Recently closed tabs windows widget' },
    { id: 'history-retention', section: 'privacy', text: 'Keep history retention days forever delete old' },
    { id: 'clear-history', section: 'privacy', text: 'Clear browsing history delete time range' },
    { id: 'clear-data', section: 'privacy', text: 'Clear cookies cache cached images files site data' },
    { id: 'excluded-sites', section: 'privacy', text: 'Sites never recorded excluded history exceptions' },
    // The Shields section is one lazily loaded block (ShieldsSection.svelte): one entry finds all of it.
    { id: 'shields-level', section: 'shields', text: 'Ads trackers blocker blocking level cookie banners filter lists tracking parameters Global Privacy Control GPC allowlist blocklist import export' },
    { id: 'download-folder', section: 'downloads', text: 'Download location folder directory save' },
    { id: 'download-ask', section: 'downloads', text: 'Ask where to save each file' },
    // MemorySection.svelte (lazy, MEM-001/MEM-002); the title adds "Memory".
    { id: 'memory', section: 'memory', text: 'Sleeping tabs RAM' },
    // Lazily loaded like Shields (UpdatesSection.svelte, UPD-001/UPD-006/UPD-008): one entry for the section.
    { id: 'updates-status', section: 'updates', text: 'Update updates automatic automatically check now channel stable dev restart server feed version release notes security' },
    { id: 'version', section: 'about', text: 'Version Veyra Chromium CEF' },
  ];

  let query = $state('');
  const words = $derived(query.toLowerCase().split(/\s+/).filter(Boolean));
  const visible = $derived.by(() => {
    const out = new Set<string>();
    for (const e of ENTRIES) {
      const title = SECTIONS.find((s) => s.id === e.section)?.title ?? '';
      const hay = `${e.text} ${title}`.toLowerCase();
      if (words.every((w) => hay.includes(w))) {
        out.add(e.id);
        out.add(e.section);
      }
    }
    return out;
  });
  const show = (id: string) => visible.has(id);

  // ------------------------------------------------------------------ state

  let prefs: Map<string, Pref> = $state.raw(new Map());
  let engines: Engine[] = $state.raw([]);
  let startup: Startup | null = $state(null);
  let history: HistorySettings | null = $state(null);
  let ntp: NtpConfig | null = $state(null);
  let version: Version | null = $state(null);
  let loadError = $state('');
  let status = $state('');
  let statusIsError = $state(false);

  const pref = (key: string) => prefs.get(key);
  const theme = $derived((pref('appearance.theme')?.value as ThemeName | undefined) ?? 'system');
  const engine = $derived(String(pref('search.engine')?.value ?? ''));
  const downloadsDir = $derived(pref('downloads.directory'));
  const downloadsAsk = $derived(pref('downloads.askWhere'));

  let statusTimer: ReturnType<typeof setTimeout> | undefined;
  function say(message: string, error = false): void {
    status = message;
    statusIsError = error;
    clearTimeout(statusTimer);
    statusTimer = setTimeout(() => (status = ''), error ? 8000 : 4000);
  }
  const message = (e: unknown) => (e instanceof Error ? e.message : String(e));

  function updatePref(key: string, value: PrefValue): void {
    const p = prefs.get(key);
    if (!p) return;
    const next = new Map(prefs);
    next.set(key, { ...p, value });
    prefs = next;
    if (key === 'appearance.theme') applyTheme(value);
  }

  async function setPref(key: string, value: PrefValue): Promise<void> {
    try {
      const r = await api.set(key, value);
      updatePref(r.key, r.value);
    } catch (e) {
      say(`Could not change the setting: ${message(e)}`, true);
    }
  }

  async function resetPref(key: string): Promise<void> {
    try {
      const r = await api.reset(key);
      updatePref(r.key, r.value);
    } catch (e) {
      say(`Could not reset the setting: ${message(e)}`, true);
    }
  }

  // ------------------------------------------------------------------ loading

  async function loadPrefs(): Promise<void> {
    try {
      const all = await api.all();
      prefs = all.prefs;
      engines = all.engines;
      const t = all.prefs.get('appearance.theme');
      if (t) applyTheme(t.value);
    } catch (e) {
      loadError = message(e);
    }
  }
  const loadStartup = () => api.startup().then((s) => (startup = s), () => (startup = null));
  const loadHistory = () => api.history().then((h) => (history = h), () => (history = null));
  const loadNtp = () => api.newtab().then((c) => (ntp = c), () => (ntp = null));
  const loadVersion = () => api.version().then((v) => (version = v), () => (version = null));

  let historyTimer: ReturnType<typeof setTimeout> | undefined;
  // The Profiles section is a lazy chunk (page JS budget), loaded with the data so deep links land right.
  let Profiles = $state.raw<typeof import('./Profiles.svelte').default | null>(null);
  const loadProfiles = async () => (Profiles = (await import('./Profiles.svelte')).default);

  async function scrollToHash(): Promise<void> {
    const id = decodeURIComponent(location.hash.slice(1));
    if (!id) return;
    await tick();
    const el = document.getElementById(id);
    if (!el) return;
    el.scrollIntoView({ block: 'start' });
    el.classList.remove('flash');
    void el.offsetWidth; // Restart the highlight animation.
    el.classList.add('flash');
  }

  onMount(() => {
    api.onEvent((e) => {
      if (e.event === 'settings.changed') {
        const t = themeFromChange(e.data);
        if (t) applyTheme(t);
        if (typeof e.data.key === 'string' && e.data.value !== undefined && e.data.value !== null) {
          updatePref(e.data.key, e.data.value as PrefValue);
        }
      } else if (e.event === 'history.changed') {
        clearTimeout(historyTimer);
        historyTimer = setTimeout(() => void loadHistory(), 200);
      } else if (e.event === 'newtab.changed' && e.data.what === 'config') {
        void loadNtp();
      }
    });
    void Promise.allSettled([loadPrefs(), loadStartup(), loadHistory(), loadNtp(), loadVersion(), loadProfiles(), loadMemory()]).then(scrollToHash);
  });

  // ------------------------------------------------------------------ startup

  let newPage = $state('');

  async function setStartupMode(mode: StartupMode): Promise<void> {
    if (!startup) return;
    const previous = startup.mode;
    startup.mode = mode;
    try {
      await api.setStartup(mode);
    } catch (e) {
      startup.mode = previous;
      say(`Could not change the startup setting: ${message(e)}`, true);
    }
  }

  async function savePages(pages: string[]): Promise<boolean> {
    if (!startup) return false;
    try {
      await api.setStartup(startup.mode, pages);
      startup.pages = pages;
      return true;
    } catch (e) {
      say(`Could not save the startup pages: ${message(e)}`, true);
      return false;
    }
  }

  async function addPage(e: SubmitEvent): Promise<void> {
    e.preventDefault();
    if (!startup) return;
    let url = newPage.trim();
    if (!url) return;
    if (!url.includes('://')) url = `https://${url}`;
    if (startup.pages.includes(url)) return;
    if (startup.pages.length >= 20) {
      say('At most 20 startup pages.', true);
      return;
    }
    if (await savePages([...startup.pages, url])) newPage = '';
  }

  // ------------------------------------------------------------------ new tab page

  async function setNtp(partial: Record<string, unknown>): Promise<void> {
    try {
      ntp = await api.setNewtab(partial);
    } catch (e) {
      say(`Could not change the new tab page: ${message(e)}`, true);
      void loadNtp();
    }
  }

  let greetingTimer: ReturnType<typeof setTimeout> | undefined;
  function onGreetingInput(value: string): void {
    clearTimeout(greetingTimer);
    greetingTimer = setTimeout(() => void setNtp({ greetingName: value }), 400);
  }

  // ------------------------------------------------------------------ privacy

  const RETENTION = [
    { days: 30, label: '30 days' },
    { days: 90, label: '90 days' },
    { days: 365, label: '1 year' },
    { days: 0, label: 'Forever' },
  ];

  async function setRetention(days: number): Promise<void> {
    try {
      await api.setRetention(days);
      if (history) history.retentionDays = days;
    } catch (e) {
      say(`Could not change history retention: ${message(e)}`, true);
    }
  }

  let newHost = $state('');
  async function addExcluded(e: SubmitEvent): Promise<void> {
    e.preventDefault();
    const host = newHost.trim();
    if (!host) return;
    try {
      await api.excludeHost(host);
      newHost = '';
      say(`${host} will not be recorded`);
      await loadHistory();
    } catch (err) {
      say(`Could not add the site: ${message(err)}`, true);
    }
  }
  async function removeExcluded(host: string): Promise<void> {
    try {
      await api.includeHost(host);
      say(`${host} will be recorded again`);
      await loadHistory();
    } catch (e) {
      say(`Could not remove the site: ${message(e)}`, true);
    }
  }

  // The confirmation dialog loads on first use (keeps the page's JS budget).
  let ClearDialog = $state.raw<typeof import('./ClearDialog.svelte').default | null>(null);
  let pending: 'history' | 'data' | null = $state(null);

  async function ask(kind: 'history' | 'data'): Promise<void> {
    try {
      ClearDialog ??= (await import('./ClearDialog.svelte')).default;
      pending = kind;
    } catch (e) {
      say(`Failed: ${message(e)}`, true);
    }
  }

  function onDialogClose(result: string | null, error: boolean): void {
    pending = null;
    if (result) say(result, error);
  }

  // ------------------------------------------------------------------ shields

  // The whole section is a lazily loaded chunk (page JS budget): ShieldsSection.svelte.
  let Shields = $state.raw<typeof import('./ShieldsSection.svelte').default | null>(null);
  void import('./ShieldsSection.svelte').then((m) => (Shields = m.default));
  let Updates = $state.raw<typeof import('./UpdatesSection.svelte').default | null>(null);
  void import('./UpdatesSection.svelte').then((m) => (Updates = m.default));
  // Memory (MemorySection.svelte) is a lazy chunk like Profiles, loaded with the data for deep links.
  let Memory = $state.raw<typeof import('./MemorySection.svelte').default | null>(null);
  const loadMemory = () => import('./MemorySection.svelte').then((m) => (Memory = m.default));

  // ------------------------------------------------------------------ keyboard

  const searchField = () => document.getElementById('settings-search') as HTMLInputElement;
  function onPageKeydown(e: KeyboardEvent): void {
    const inField = e.target instanceof HTMLInputElement || e.target instanceof HTMLSelectElement;
    if (((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'f') || (e.key === '/' && !inField)) {
      e.preventDefault();
      searchField().focus();
      searchField().select();
    } else if (e.key === 'Escape' && e.target === searchField() && query) {
      query = '';
    }
  }

  const THEME_LABELS: Record<ThemeName, string> = { system: 'System', light: 'Light', dark: 'Dark' };
  const nothingFound = $derived(words.length > 0 && visible.size === 0);
</script>

<svelte:window onkeydown={onPageKeydown} onhashchange={scrollToHash} />

<header>
  <div class="bar">
    <h1>Settings</h1>
    <label class="search">
      <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true" focusable="false"><path d="M11 5a6 6 0 1 0 0 12a6 6 0 1 0 0-12z" /><path d="M15.5 15.5L20 20" /></svg>
      <input
        id="settings-search"
        value={query}
        oninput={(e) => (query = e.currentTarget.value)}
        type="search"
        placeholder="Search settings"
        aria-label="Search settings"
        autocomplete="off"
        spellcheck="false"
      />
    </label>
  </div>
</header>

<div class="layout">
  <nav aria-label="Settings sections">
    <ul>
      {#each SECTIONS as s (s.id)}
        {#if show(s.id)}<li><a href="#{s.id}">{s.title}</a></li>{/if}
      {/each}
    </ul>
  </nav>

  <main>
    {#if isMock}<p class="note">Development mock: changes are not saved.</p>{/if}
    {#if loadError}<p class="note warning" role="alert">Settings could not be loaded: {loadError}</p>{/if}
    {#if nothingFound}<p class="empty">No settings match “{query.trim()}”.</p>{/if}

    <!-- ============================================================ Profiles: the whole section is Profiles.svelte -->
    {#if Profiles && show('profiles')}<Profiles {say} />{/if}

    <!-- ============================================================ Appearance -->
    {#if show('appearance')}
      <section id="appearance" aria-labelledby="appearance-title">
        <h2 id="appearance-title">Appearance</h2>
        <div class="card">
          {#if show('theme')}
            <div class="row column" id="theme">
              <div class="text">
                <span class="label" id="theme-label">Theme</span>
                <span class="hint">System follows your Windows or macOS setting. Applies to Veyra, its pages and websites.</span>
              </div>
              <div class="themes" role="radiogroup" aria-labelledby="theme-label">
                {#each THEMES as t (t)}
                  <label class="theme-option" class:selected={theme === t}>
                    <input type="radio" name="theme" value={t} checked={theme === t} disabled={!pref('appearance.theme')} onchange={() => setPref('appearance.theme', t)} />
                    <span class="preview" aria-hidden="true">
                      {#each t === 'system' ? ['light', 'dark'] : [t] as v (v)}
                        <span class="pv preview-{v}"><span class="pv-side"></span><span class="pv-main"><span></span><span></span></span></span>
                      {/each}
                    </span>
                    <span>{THEME_LABELS[t]}</span>
                  </label>
                {/each}
              </div>
            </div>
          {/if}
        </div>
      </section>
    {/if}

    <!-- ============================================================ Search -->
    {#if show('search')}
      <section id="search" aria-labelledby="search-title">
        <h2 id="search-title">Search</h2>
        <div class="card">
          {#if show('search-engine')}
            <div class="row" id="search-engine">
              <div class="text">
                <label class="label" for="engine-select">Search engine</label>
                <span class="hint">Used for searches from the address bar and the new tab page.</span>
              </div>
              <select id="engine-select" disabled={!pref('search.engine') || engines.length === 0} onchange={(e) => setPref('search.engine', e.currentTarget.value)}>
                {#each engines as en (en.id)}<option value={en.id} selected={en.id === engine}>{en.name}</option>{/each}
              </select>
            </div>
          {/if}
        </div>
      </section>
    {/if}

    <!-- ============================================================ Startup -->
    {#if show('startup')}
      <section id="startup" aria-labelledby="startup-title">
        <h2 id="startup-title">On startup</h2>
        <div class="card">
          {#if show('startup-mode')}
            <div class="row column" id="startup-mode">
              {#if startup}
                <fieldset>
                  <legend class="sr-only">When Veyra starts</legend>
                  {#each [['newtab', 'Open the new tab page'], ['restore', 'Continue where you left off'], ['pages', 'Open specific pages']] as [mode, label] (mode)}
                    <label class="radio"><input type="radio" name="startup" checked={startup.mode === mode} onchange={() => setStartupMode(mode as StartupMode)} /> {label}</label>
                  {/each}
                </fieldset>
                {#if startup.mode === 'pages'}
                  <div class="pages">
                    {#if startup.pages.length === 0}<p class="hint">No pages yet: the new tab page opens instead.</p>{/if}
                    <ul class="list">
                      {#each startup.pages as page (page)}
                        <li>
                          <span class="mono">{page}</span>
                          <button class="link-button" type="button" aria-label="Remove {page}" onclick={() => startup && savePages(startup.pages.filter((p) => p !== page))}>Remove</button>
                        </li>
                      {/each}
                    </ul>
                    <form class="add" onsubmit={addPage}>
                      <input type="text" value={newPage} oninput={(e) => (newPage = e.currentTarget.value)} placeholder="https://example.com" aria-label="Page to open on startup" spellcheck="false" autocomplete="off" />
                      <button class="button" type="submit" disabled={!newPage.trim()}>Add page</button>
                    </form>
                  </div>
                {/if}
              {:else}
                <p class="hint">Startup options are not available.</p>
              {/if}
            </div>
          {/if}
        </div>
      </section>
    {/if}

    <!-- ============================================================ New tab page -->
    {#if show('newtab')}
      <section id="newtab" aria-labelledby="newtab-title">
        <h2 id="newtab-title">New tab page</h2>
        <div class="card">
          {#if !ntp}
            <div class="row"><p class="hint">New tab page options are not available.</p></div>
          {:else}
            {#if show('ntp-style')}
              <div class="row" id="ntp-style">
                <div class="text"><label class="label" for="ntp-style-select">Layout</label></div>
                <select id="ntp-style-select" onchange={(e) => setNtp({ style: e.currentTarget.value })}>
                  <option value="search" selected={ntp.style === 'search'}>Search</option>
                  <option value="minimal" selected={ntp.style === 'minimal'}>Minimal</option>
                  <option value="clock" selected={ntp.style === 'clock'}>Clock</option>
                </select>
              </div>
            {/if}
            {#if show('ntp-tiles') && ntp.style !== 'minimal'}
              {@const style = ntp.style}
              <div class="row" id="ntp-tiles">
                <div class="text">
                  <label class="label" for="ntp-shortcuts">Show shortcuts</label>
                  <span class="hint">For the {style === 'clock' ? 'Clock' : 'Search'} layout.</span>
                </div>
                <input id="ntp-shortcuts" class="switch" type="checkbox" role="switch" checked={ntp.tiles[style].shortcuts} onchange={(e) => setNtp({ [style]: { shortcuts: e.currentTarget.checked } })} />
              </div>
              <div class="row">
                <div class="text"><label class="label" for="ntp-topsites">Fill free tiles with most visited sites</label></div>
                <input id="ntp-topsites" class="switch" type="checkbox" role="switch" checked={ntp.tiles[style].topSites} onchange={(e) => setNtp({ [style]: { topSites: e.currentTarget.checked } })} />
              </div>
            {/if}
            {#if show('ntp-clock')}
              <div class="row" id="ntp-clock">
                <div class="text"><label class="label" for="ntp-24h">24-hour clock</label></div>
                <input id="ntp-24h" class="switch" type="checkbox" role="switch" checked={ntp.clock24h} onchange={(e) => setNtp({ clock24h: e.currentTarget.checked })} />
              </div>
            {/if}
            {#if show('ntp-greeting')}
              <div class="row" id="ntp-greeting">
                <div class="text">
                  <label class="label" for="ntp-name">Name in the greeting</label>
                  <span class="hint">Stays on this device.</span>
                </div>
                <input id="ntp-name" class="field" type="text" maxlength="40" value={ntp.greetingName} placeholder="Optional" autocomplete="off" oninput={(e) => onGreetingInput(e.currentTarget.value)} />
              </div>
            {/if}
            {#if show('ntp-closed')}
              <div class="row" id="ntp-closed">
                <div class="text"><label class="label" for="ntp-recent">Show recently closed tabs</label></div>
                <input id="ntp-recent" class="switch" type="checkbox" role="switch" checked={ntp.recentlyClosed} onchange={(e) => setNtp({ recentlyClosed: e.currentTarget.checked })} />
              </div>
            {/if}
          {/if}
        </div>
      </section>
    {/if}

    <!-- ============================================================ Privacy -->
    {#if show('privacy')}
      <section id="privacy" aria-labelledby="privacy-title">
        <h2 id="privacy-title">Privacy</h2>
        <div class="card">
          {#if show('history-retention')}
            <div class="row" id="history-retention">
              <div class="text">
                <label class="label" for="retention">Keep browsing history for</label>
                <span class="hint">Older visits are deleted automatically.</span>
              </div>
              <select id="retention" disabled={!history} onchange={(e) => setRetention(Number(e.currentTarget.value))}>
                {#each RETENTION as r (r.days)}<option value={r.days} selected={(history?.retentionDays ?? 365) === r.days}>{r.label}</option>{/each}
                {#if history && !RETENTION.some((r) => r.days === history?.retentionDays)}
                  <option value={history.retentionDays} selected>{history.retentionDays} days</option>
                {/if}
              </select>
            </div>
          {/if}
          {#if show('clear-history')}
            <div class="row" id="clear-history">
              <div class="text">
                <span class="label">Clear browsing history</span>
                <span class="hint">Choose a time range. Cookies and cache stay.</span>
              </div>
              <button class="button" type="button" onclick={() => ask('history')}>Clear history…</button>
            </div>
          {/if}
          {#if show('clear-data')}
            <div class="row" id="clear-data">
              <div class="text">
                <span class="label">Clear cookies and cache</span>
                <span class="hint">Signs you out of most websites.</span>
              </div>
              <button class="button" type="button" onclick={() => ask('data')}>Clear data…</button>
            </div>
          {/if}
          {#if show('excluded-sites')}
            <div class="row column" id="excluded-sites">
              <div class="text">
                <span class="label">Sites never recorded in history</span>
                <span class="hint">Includes their subdomains.</span>
              </div>
              {#if history}
                {#if history.excludedHosts.length > 0}
                  <ul class="list">
                    {#each history.excludedHosts as host (host)}
                      <li>
                        <span>{host}</span>
                        <button class="link-button" type="button" aria-label="Record {host} again" onclick={() => removeExcluded(host)}>Remove</button>
                      </li>
                    {/each}
                  </ul>
                {/if}
                <form class="add" onsubmit={addExcluded}>
                  <input type="text" value={newHost} oninput={(e) => (newHost = e.currentTarget.value)} placeholder="example.com" aria-label="Site to never record" spellcheck="false" autocomplete="off" />
                  <button class="button" type="submit" disabled={!newHost.trim()}>Add site</button>
                </form>
              {:else}
                <p class="hint">History settings are not available.</p>
              {/if}
            </div>
          {/if}
        </div>
      </section>
    {/if}

    <!-- ============================================================ Shields (lazily loaded) -->
    {#if show('shields')}
      <section id="shields" aria-labelledby="shields-title">
        <h2 id="shields-title">Shields</h2>
        {#if Shields}<Shields />{/if}
      </section>
    {/if}

    <!-- ============================================================ Downloads -->
    {#if show('downloads')}
      <section id="downloads" aria-labelledby="downloads-title">
        <h2 id="downloads-title">Downloads</h2>
        <div class="card">
          {#if !downloadsDir && !downloadsAsk}
            <div class="row"><p class="hint">Download options are not available in this build.</p></div>
          {/if}
          {#if downloadsDir && show('download-folder')}
            <div class="row" id="download-folder">
              <div class="text">
                <span class="label">Location</span>
                <span class="hint mono">{downloadsDir.value === '' ? 'Default Downloads folder' : String(downloadsDir.value)}</span>
              </div>
              {#if downloadsDir.value !== ''}
                <button class="button" type="button" onclick={() => resetPref('downloads.directory')}>Use default</button>
              {/if}
            </div>
          {/if}
          {#if downloadsAsk && show('download-ask')}
            <div class="row" id="download-ask">
              <div class="text"><label class="label" for="dl-ask">Ask where to save each file</label></div>
              <input id="dl-ask" class="switch" type="checkbox" role="switch" checked={downloadsAsk.value === true} disabled={!downloadsAsk.editable} onchange={(e) => setPref('downloads.askWhere', e.currentTarget.checked)} />
            </div>
          {/if}
        </div>
      </section>
    {/if}

    <!-- ============================================================ Memory: the whole section is MemorySection.svelte -->
    {#if Memory && show('memory')}<Memory {say} />{/if}

    <!-- ============================================================ Updates (lazily loaded) -->
    {#if show('updates')}
      <section id="updates" aria-labelledby="updates-title">
        <h2 id="updates-title">Updates</h2>
        {#if Updates}<Updates {say} />{/if}
      </section>
    {/if}

    <!-- ============================================================ About -->
    {#if show('about')}
      <section id="about" aria-labelledby="about-title">
        <h2 id="about-title">About Veyra</h2>
        <div class="card">
          <div class="row" id="version">
            <div class="text">
              <span class="label">Veyra {version?.veyra ?? ''}</span>
              {#if version}<span class="hint">Chromium {version.chromium} · CEF {version.cef}</span>{/if}
            </div>
          </div>
        </div>
      </section>
    {/if}
  </main>
</div>

{#if ClearDialog && pending}
  <ClearDialog kind={pending} onclose={onDialogClose} />
{/if}

{#if status}
  <p class="toast" class:error={statusIsError}>{status}</p>
{/if}
<p class="sr-only" role="status" aria-live="polite">{status}</p>

<style>
  header {
    position: sticky;
    top: 0;
    z-index: 2;
    background: color-mix(in oklab, var(--bg) 92%, transparent);
    backdrop-filter: blur(8px);
    border-bottom: var(--border-w) solid var(--border);
  }
  .bar {
    display: flex;
    align-items: center;
    gap: var(--space-4);
    max-width: 960px;
    height: 64px;
    margin: 0 auto;
    padding: 0 var(--space-6);
  }
  h1 {
    width: 180px;
    flex: none;
    margin: 0;
    font-size: 20px;
    font-weight: var(--weight-semibold);
  }
  .search {
    display: flex;
    flex: 1;
    align-items: center;
    gap: var(--space-2);
    max-width: 560px;
    height: 36px;
    padding: 0 var(--space-3);
    border-radius: var(--radius-full);
    background: var(--surface-hover);
    color: var(--text-secondary);
  }
  .search:focus-within {
    background: var(--surface);
    box-shadow:
      inset 0 0 0 var(--border-w) var(--border-strong),
      0 0 0 var(--focus-w) var(--focus-ring);
  }
  .search input {
    flex: 1;
    min-width: 0;
    border: 0;
    outline: none;
    background: transparent;
    color: var(--text-primary);
  }
  .icon {
    flex: none;
    fill: none;
    stroke: currentColor;
    stroke-width: 1.75;
    stroke-linecap: round;
    stroke-linejoin: round;
  }

  .layout {
    display: flex;
    gap: var(--space-4);
    max-width: 960px;
    margin: 0 auto;
    padding: 0 var(--space-6) var(--space-6);
  }
  nav {
    position: sticky;
    top: 64px;
    align-self: flex-start;
    width: 180px;
    flex: none;
    padding-top: var(--space-5);
  }
  nav ul {
    margin: 0;
    padding: 0;
    list-style: none;
  }
  nav a {
    display: block;
    padding: 6px var(--space-3);
    border-radius: var(--radius-md);
    color: var(--text-secondary);
    text-decoration: none;
  }
  nav a:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  main {
    flex: 1;
    min-width: 0;
    max-width: 680px;
    /* Room below the last section so a deep link can scroll any section to the top. */
    padding-bottom: 40vh;
  }

  section {
    margin: var(--space-5) 0;
    scroll-margin-top: 76px;
  }
  h2 {
    margin: 0 0 var(--space-2);
    font-size: var(--text-md);
    font-weight: var(--weight-semibold);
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
    padding: var(--space-3) var(--space-4);
    scroll-margin-top: 76px;
  }
  .row + .row {
    border-top: var(--border-w) solid var(--border);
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
  .note,
  .empty,
  :global(.hint) {
    margin: 0;
    color: var(--text-secondary);
  }
  :global(.hint) {
    font-size: var(--text-sm);
  }
  .note {
    margin-top: var(--space-4);
  }
  .note.warning {
    color: var(--warning);
  }
  .empty {
    padding: var(--space-6) 0;
    text-align: center;
  }
  .mono {
    overflow-wrap: anywhere;
  }
  :global(.flash) {
    animation: flash 1.6s var(--ease-standard);
  }
  @keyframes flash {
    0%,
    40% {
      background-color: var(--tab-active);
    }
  }

  /* Controls */
  select,
  .field,
  .add input {
    height: var(--control-h);
    padding: 0 var(--space-3);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    background: var(--surface);
  }
  select {
    min-width: 180px;
  }
  .field {
    width: 220px;
  }
  :global(.button) {
    height: var(--control-h);
    padding: 0 var(--space-3);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    background: var(--surface);
    white-space: nowrap;
  }
  :global(.button:hover:not(:disabled)) {
    background: var(--surface-hover);
  }
  :global(.button.danger) {
    border-color: transparent;
    background: var(--accent);
    color: var(--accent-text);
  }
  :global(.button:disabled) {
    color: var(--text-disabled);
  }
  :global(.button.danger:disabled) {
    opacity: 0.5;
  }
  .link-button {
    padding: 2px var(--space-1);
    border: 0;
    border-radius: var(--radius-sm);
    background: none;
    color: var(--accent);
    font-size: var(--text-sm);
  }
  .link-button:hover {
    text-decoration: underline;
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
  .switch:disabled {
    opacity: 0.5;
  }

  :global(fieldset) {
    margin: 0;
    padding: 0;
    border: 0;
  }
  :global(legend) {
    margin-bottom: var(--space-2);
    color: var(--text-secondary);
  }
  :global(.radio) {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    min-height: 30px;
  }
  :global(input[type='radio']),
  :global(input[type='checkbox']:not(.switch)) {
    accent-color: var(--accent);
  }

  /* Theme cards */
  .themes {
    display: grid;
    grid-template-columns: repeat(3, minmax(0, 1fr));
    gap: var(--space-3);
  }
  .theme-option {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    padding: var(--space-2);
    border-radius: var(--radius-lg);
    box-shadow: inset 0 0 0 var(--border-w) var(--border-strong);
    text-align: center;
  }
  .theme-option:hover {
    background: var(--surface-hover);
  }
  .theme-option.selected {
    box-shadow: inset 0 0 0 var(--focus-w) var(--accent);
  }
  .theme-option:has(:focus-visible) {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 2px;
  }
  .theme-option input {
    position: absolute;
    opacity: 0;
    pointer-events: none;
  }
  .preview {
    position: relative;
    height: 56px;
    overflow: hidden;
    border-radius: var(--radius-md);
  }
  .preview::after {
    content: '';
    position: absolute;
    inset: 0;
    border-radius: inherit;
    box-shadow: inset 0 0 0 var(--border-w) rgb(128 128 140 / 0.35);
  }
  .pv {
    position: absolute;
    inset: 0;
    display: flex;
  }
  /* System: the dark preview over the light one, cut diagonally. */
  .pv + .pv {
    clip-path: polygon(60% 0, 100% 0, 100% 100%, 40% 100%);
  }
  .pv-side {
    width: 28%;
  }
  .pv-main {
    display: flex;
    flex: 1;
    flex-direction: column;
    gap: 6px;
    padding: 10px;
  }
  .pv-main span {
    height: 6px;
    border-radius: 3px;
  }
  .pv-main span:last-child {
    width: 60%;
  }
  /* Fixed brand colors: a preview shows its theme whatever the current one is. */
  .preview-light {
    background: #ffffff;
  }
  .preview-light .pv-side {
    background: #f7f7fa;
    box-shadow: inset -1px 0 rgb(19 18 26 / 0.1);
  }
  .preview-light .pv-main span {
    background: #4b3fd1;
  }
  .preview-light .pv-main span:last-child {
    background: rgb(19 18 26 / 0.16);
  }
  .preview-dark {
    background: #1d1c27;
  }
  .preview-dark .pv-side {
    background: #13121a;
  }
  .preview-dark .pv-main span {
    background: #a49bff;
  }
  .preview-dark .pv-main span:last-child {
    background: rgb(247 247 250 / 0.18);
  }

  /* Lists (startup pages, excluded sites) */
  .list {
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .list li {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-3);
    min-height: 32px;
    border-bottom: var(--border-w) solid var(--border);
  }
  .add {
    display: flex;
    gap: var(--space-2);
  }
  .add input {
    flex: 1;
    min-width: 0;
  }
  .pages {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
  }

  /* ClearDialog.svelte (loaded on first use, unscoped markup). */
  :global(.st-dialog) {
    width: min(420px, calc(100vw - 32px));
    padding: var(--space-5);
    border: 0;
    border-radius: var(--radius-lg);
    background: var(--surface);
    color: var(--text-primary);
    box-shadow:
      inset 0 0 0 var(--border-w) var(--border-strong),
      0 16px 48px rgb(0 0 0 / 0.25);
  }
  :global(.st-dialog::backdrop) {
    background: rgb(0 0 0 / 0.35);
  }
  :global(.st-dialog h2) {
    margin: 0 0 var(--space-3);
    font-size: 16px;
    font-weight: var(--weight-semibold);
    outline: none;
  }
  :global(.st-dialog .actions) {
    display: flex;
    justify-content: flex-end;
    gap: var(--space-2);
    margin-top: var(--space-4);
  }

  .toast {
    position: fixed;
    bottom: var(--space-5);
    left: 50%;
    max-width: min(560px, calc(100vw - 32px));
    margin: 0;
    padding: var(--space-2) var(--space-4);
    transform: translateX(-50%);
    border-radius: var(--radius-md);
    background: var(--text-primary);
    color: var(--bg);
    font-size: var(--text-md);
    box-shadow: 0 8px 24px rgb(0 0 0 / 0.2);
  }
  .toast.error {
    background: var(--warning);
    color: var(--surface);
  }
  .sr-only {
    position: absolute;
    width: 1px;
    height: 1px;
    overflow: hidden;
    clip-path: inset(50%);
    white-space: nowrap;
  }

  @media (max-width: 760px) {
    nav {
      display: none;
    }
    h1 {
      width: auto;
    }
    .row:not(.column) {
      flex-wrap: wrap;
    }
  }
  @media (max-width: 480px) {
    .themes {
      grid-template-columns: 1fr;
    }
  }
</style>
