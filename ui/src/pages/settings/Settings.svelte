<script lang="ts">
  // veyra://settings/ (section 22.8): searchable settings that apply immediately (UI-020), with deep links to
  // every section and setting (veyra://settings/#appearance, UI-022). Data and contracts: ./api.ts.
  import { onMount, tick } from 'svelte';
  import { api, isMock, type NtpConfig, type Pref, type PrefValue, type Startup, type StartupMode, type Version } from './api';
  import { applyTheme, themeFromChange, THEMES, type ThemeName } from '../../lib/theme';
  import StatePanel from '../../components/feedback/StatePanel.svelte';

  // ------------------------------------------------------------------ search index

  const SECTIONS = [
    { id: 'profiles', title: 'Profiles' },
    { id: 'appearance', title: 'Appearance' },
    { id: 'search', title: 'Search' },
    { id: 'default', title: 'Default browser' },
    { id: 'startup', title: 'On startup' },
    { id: 'newtab', title: 'New tab page' },
    { id: 'privacy', title: 'Privacy and security' },
    { id: 'shields', title: 'Shields' },
    { id: 'downloads', title: 'Downloads' },
    { id: 'memory', title: 'Memory' },
    { id: 'ambient', title: 'Ambient sounds' },
    { id: 'updates', title: 'Updates' },
    { id: 'system', title: 'System' },
    { id: 'about', title: 'About Veyra' },
  ] as const;
  type SectionId = (typeof SECTIONS)[number]['id'];

  /** Every setting row: its anchor id, section and the words the search field matches. */
  const ENTRIES: { id: string; section: SectionId; text: string }[] = [
    { id: 'profile-list', section: 'profiles', text: 'Profiles people add delete rename color avatar emoji picker startup' },
    { id: 'theme', section: 'appearance', text: 'Theme light dark system mode color scheme' },
    { id: 'bookmarks-bar', section: 'appearance', text: 'Show bookmarks bar toolbar favorites Ctrl+Shift+B' },
    // Lazily loaded (SearchSection.svelte): one entry for the section.
    { id: 'search-engine', section: 'search', text: 'Search engine address bar default Brave DuckDuckGo Startpage Ecosia Kagi Google Bing suggestions private keyword shortcut site YouTube Wikipedia GitHub custom add' },
    // DefaultSection.svelte (lazy, ONB-002): the title adds "Default browser".
    { id: 'default', section: 'default', text: '' },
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
    // The rows of the section live in the lazily loaded PrivacySection.svelte.
    { id: 'third-party-cookies', section: 'privacy', text: 'Block third-party cookies tracking exceptions allowed sites' },
    { id: 'site-settings', section: 'privacy', text: 'Site settings permissions camera microphone location notifications pop-ups popups JavaScript cookies site data storage' },
    { id: 'referrer', section: 'privacy', text: 'Referrer referer header other sites' },
    { id: 'webrtc', section: 'privacy', text: 'WebRTC IP address local network leak' },
    { id: 'secure-dns', section: 'privacy', text: 'Secure DNS over HTTPS DoH Cloudflare Quad9 Mullvad NextDNS' },
    // The Shields section is one lazily loaded block (ShieldsSection.svelte): one entry finds all of it.
    { id: 'shields-level', section: 'shields', text: 'Ads trackers blocker blocking level cookie banners filter lists tracking parameters Global Privacy Control GPC allowlist blocklist import export' },
    { id: 'download-folder', section: 'downloads', text: 'Download location folder directory save' },
    { id: 'download-ask', section: 'downloads', text: 'Ask where to save each file' },
    // MemorySection.svelte (lazy, MEM-001/MEM-002); the title adds "Memory".
    { id: 'memory', section: 'memory', text: 'Sleeping tabs RAM' },
    // AmbientSection.svelte (lazy, AMB-*): one entry for the section.
    { id: 'ambient', section: 'ambient', text: 'Sound music noise rain focus sleep mixer mix fade timer ducking lower pause tab plays footer button' },
    // Lazily loaded like Shields (UpdatesSection.svelte, UPD-001/UPD-006/UPD-008): one entry for the section.
    { id: 'updates-status', section: 'updates', text: 'Update updates automatic automatically check now channel stable dev restart server feed version release notes security' },
    // SystemSection.svelte (lazy, REL-002/003/005/007, SES-005, SES-010).
    { id: 'system', section: 'system', text: 'Backups crash logs hardware acceleration graphics GPU' },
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
  let startup: Startup | null = $state(null);
  let ntp: NtpConfig | null = $state(null);
  let version: Version | null = $state(null);
  let loadError = $state('');
  /** True once prefs, startup and new tab options answered (UI-009: "not available" only after that, not while loading). */
  let settled = $state(false);

  const pref = (key: string) => prefs.get(key);
  const theme = $derived((pref('appearance.theme')?.value as ThemeName | undefined) ?? 'system');
  const downloadsDir = $derived(pref('downloads.directory'));
  const downloadsAsk = $derived(pref('downloads.askWhere'));
  const bookmarksBar = $derived(pref('bookmarks.showBar'));

  /**
   * Results and failures of changes, for this page and its sections: a toast (UI-031, lib/toast.ts). Imported on
   * first use (page JS budget); the lazily loaded sections that import it already have it by then.
   */
  function say(message: string, error = false): void {
    void import('../../lib/toast').then((t) => t.toast(message, error ? { kind: 'error' } : undefined));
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
      const t = all.prefs.get('appearance.theme');
      if (t) applyTheme(t.value);
      loadError = '';
    } catch (e) {
      loadError = message(e);
    }
  }
  const loadStartup = () => api.startup().then((s) => (startup = s), () => (startup = null));
  const loadNtp = () => api.newtab().then((c) => (ntp = c), () => (ntp = null));
  const loadBase = () => Promise.allSettled([loadPrefs(), loadStartup(), loadNtp()]).then(() => (settled = true));
  const loadVersion = () => api.version().then((v) => (version = v), () => (version = null));

  // The Profiles section is a lazy chunk (page JS budget), loaded with the data so deep links land right.
  let Profiles = $state.raw<typeof import('./Profiles.svelte').default | null>(null);
  const loadProfiles = async () => (Profiles = (await import('./Profiles.svelte')).default);
  // Same for the rows of the Privacy and security section (PrivacySection.svelte).
  let Privacy = $state.raw<typeof import('./PrivacySection.svelte').default | null>(null);
  const loadPrivacy = async () => (Privacy = (await import('./PrivacySection.svelte')).default);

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
      } else if (e.event === 'newtab.changed' && e.data.what === 'config') {
        void loadNtp();
      }
    });
    void Promise.allSettled([loadBase(), loadVersion(), loadProfiles(), loadPrivacy(), loadMemory()]).then(scrollToHash);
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

  // ------------------------------------------------------------------ shields

  // The whole section is a lazily loaded chunk (page JS budget): ShieldsSection.svelte.
  let Shields = $state.raw<typeof import('./ShieldsSection.svelte').default | null>(null);
  void import('./ShieldsSection.svelte').then((m) => (Shields = m.default));
  let Updates = $state.raw<typeof import('./UpdatesSection.svelte').default | null>(null);
  void import('./UpdatesSection.svelte').then((m) => (Updates = m.default));
  // Search engines, keywords and suggestions (OMN-005/006/007): SearchSection.svelte.
  let Search = $state.raw<typeof import('./SearchSection.svelte').default | null>(null);
  void import('./SearchSection.svelte').then((m) => (Search = m.default));
  // Memory (MemorySection.svelte) is a lazy chunk like Profiles, loaded with the data for deep links.
  // System (SystemSection.svelte) comes in the same chunk (./lazySections.ts): one import, less page JS.
  let Memory = $state.raw<typeof import('./MemorySection.svelte').default | null>(null);
  let System = $state.raw<typeof import('./SystemSection.svelte').default | null>(null);
  const loadMemory = () => import('./lazySections').then((m) => ((Memory = m.Memory), (System = m.System)));
  // Default browser (ONB-002): DefaultSection.svelte renders its own section (styles: #default below).
  let Default = $state.raw<typeof import('./DefaultSection.svelte').default | null>(null);
  // Ambient sounds (AMB-*): AmbientSection.svelte renders its own section and scrolls to #ambient itself.
  let Ambient = $state.raw<typeof import('./AmbientSection.svelte').default | null>(null);
  void import('./AmbientSection.svelte').then((m) => (Ambient = m.default));
  void import('./DefaultSection.svelte').then((m) => (Default = m.default));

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
    {#if loadError}
      <div class="card note">
        <div class="row"><StatePanel compact kind="error" title="Settings could not be loaded: {loadError}" action={{ label: 'Try again', run: loadBase }} /></div>
      </div>
    {/if}
    {#if nothingFound}<StatePanel glyph="M11 5a6 6 0 1 0 0 12a6 6 0 1 0 0-12zM15.5 15.5L20 20" title="No settings match “{query.trim()}”" text="Try another word, such as theme, cookies or downloads." />{/if}
    <!-- UI-009: a lazily loaded section shows a (delayed) loading row, not an empty space under its heading. -->
    {#snippet pending()}<div class="card"><div class="row"><StatePanel kind="loading" compact /></div></div>{/snippet}
    {#snippet unavailable(title: string, retry?: () => unknown)}
      {#if settled}
        <StatePanel compact kind="error" {title} action={retry && { label: 'Try again', run: retry }} />
      {:else}
        <StatePanel compact kind="loading" />
      {/if}
    {/snippet}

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
          <!-- TB-004: the bookmarks bar above the page (also Ctrl+Shift+B), per profile. -->
          {#if bookmarksBar && show('bookmarks-bar')}
            <div class="row" id="bookmarks-bar">
              <div class="text">
                <label class="label" for="bm-bar">Show bookmarks bar</label>
                <span class="hint">The Bookmarks bar folder above the page. Ctrl+Shift+B shows or hides it.</span>
              </div>
              <input id="bm-bar" class="switch" type="checkbox" role="switch" checked={bookmarksBar.value === true} disabled={!bookmarksBar.editable} onchange={(e) => setPref('bookmarks.showBar', e.currentTarget.checked)} />
            </div>
          {/if}
        </div>
      </section>
    {/if}

    <!-- ============================================================ Search -->
    {#if show('search')}
      <section id="search" aria-labelledby="search-title">
        <h2 id="search-title">Search</h2>
        {#if Search}<Search {say} />{:else}{@render pending()}{/if}
      </section>
    {/if}

    <!-- ============================================================ Default browser: DefaultSection.svelte -->
    <!-- Nothing until the chunk is loaded (a null component renders nothing). -->
    <Default {show} />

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
                {@render unavailable('Startup options are not available.', loadStartup)}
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
            <div class="row">{@render unavailable('New tab page options are not available.', loadNtp)}</div>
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

    <!-- ============================================================ Privacy and security: rows in PrivacySection.svelte -->
    {#if show('privacy')}
      <section id="privacy" aria-labelledby="privacy-title">
        <h2 id="privacy-title">Privacy and security</h2>
        {#if Privacy}<Privacy {say} {show} />{:else}{@render pending()}{/if}
      </section>
    {/if}

    <!-- ============================================================ Shields (lazily loaded) -->
    {#if show('shields')}
      <section id="shields" aria-labelledby="shields-title">
        <h2 id="shields-title">Shields</h2>
        {#if Shields}<Shields />{:else}{@render pending()}{/if}
      </section>
    {/if}

    <!-- ============================================================ Downloads -->
    {#if show('downloads')}
      <section id="downloads" aria-labelledby="downloads-title">
        <h2 id="downloads-title">Downloads</h2>
        <div class="card">
          {#if !downloadsDir && !downloadsAsk}
            <div class="row">{@render unavailable('Download options are not available in this build.')}</div>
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
    {#if Ambient && show('ambient')}<Ambient {say} />{/if}

    <!-- ============================================================ Updates (lazily loaded) -->
    {#if show('updates')}
      <section id="updates" aria-labelledby="updates-title">
        <h2 id="updates-title">Updates</h2>
        {#if Updates}<Updates {say} />{:else}{@render pending()}{/if}
      </section>
    {/if}

    {#if show('system')}<System {say} />{/if}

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
    font-size: var(--text-3xl);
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

  /* :global(#default ...): DefaultSection.svelte, a lazy chunk without styles of its own (page JS budget). */
  section,
  :global(#default) {
    margin: var(--space-5) 0;
    scroll-margin-top: 76px;
  }
  h2,
  :global(#default h2) {
    margin: 0 0 var(--space-2);
    font-size: var(--text-md);
    font-weight: var(--weight-semibold);
  }
  .card,
  :global(#default .card) {
    border-radius: var(--radius-lg);
    background: var(--surface);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    overflow: hidden;
  }
  .row,
  :global(#default .row) {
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
  .text,
  :global(#default .text) {
    display: flex;
    flex: 1;
    flex-direction: column;
    gap: 2px;
    min-width: 0;
  }
  .label,
  :global(#default .label) {
    font-weight: var(--weight-medium);
  }
  .note,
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
  :global(#default .error) {
    color: var(--warning);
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
    font-size: var(--text-xl);
    font-weight: var(--weight-semibold);
    outline: none;
  }
  :global(.st-dialog .actions) {
    display: flex;
    justify-content: flex-end;
    gap: var(--space-2);
    margin-top: var(--space-4);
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
