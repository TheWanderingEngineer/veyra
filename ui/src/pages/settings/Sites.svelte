<script lang="ts">
  // veyra://settings/site/ (all sites with data or exceptions, default permissions) and
  // veyra://settings/site/<origin> (one site's permissions, cookie rule, cookies and storage): PERM-003, PERM-006,
  // PERM-007, SEC-023. A lazily loaded route of the settings document (main.ts). Shields keeps its own per-site
  // controls (Shields section, sidebar panel); this page links there instead of duplicating them.
  // Data layer: ./privacyApi.ts (docs/bridge/privacy.md).
  import { onMount, tick } from 'svelte';
  import { api, isMock } from './api';
  import { applyTheme, themeFromChange } from '../../lib/theme';
  import { toast } from '../../lib/toast';
  import StatePanel from '../../components/feedback/StatePanel.svelte';
  import Select from '../../lib/controls/Select.svelte';
  import { GLYPH } from '../../components/feedback/glyphs';
  import {
    formatBytes,
    go,
    PERMISSION_HINTS,
    PERMISSION_LABELS,
    privacy,
    RULE_LABELS,
    sitePath,
    VALUE_LABELS,
    type CookieRule,
    type Permission,
    type PermValue,
    type SiteDetails,
    type SiteSummary,
  } from './privacyApi';

  const message = (e: unknown) => (e instanceof Error ? e.message : String(e));

  /** The origin in the path (veyra://settings/site/<origin>), '' for the list. */
  const origin = (() => {
    const rest = location.pathname.replace(/^\/site\/?/, '');
    try {
      return decodeURIComponent(rest);
    } catch {
      return rest;
    }
  })();

  /** Why the list or the site could not be loaded. Results and failures of changes are toasts (UI-031). */
  let error = $state('');
  const say = (text: string, isError = false) => void toast(text, isError ? { kind: 'error' } : undefined);

  // ------------------------------------------------------------------ list

  let sites = $state.raw<SiteSummary[] | null>(null);
  let totalCookies = $state(0);
  let defaults = $state.raw<Permission[] | null>(null);
  let filter = $state('');
  let confirmAll = $state(false);
  const shown = $derived((sites ?? []).filter((s) => !filter.trim() || s.site.includes(filter.trim().toLowerCase())));

  async function loadList(): Promise<void> {
    try {
      const [list, defs] = await Promise.all([privacy.sites(), privacy.defaults()]);
      sites = list.sites;
      totalCookies = list.totalCookies;
      defaults = defs;
      error = '';
    } catch (e) {
      error = message(e);
    }
  }

  async function setDefault(name: string, value: PermValue): Promise<void> {
    try {
      await privacy.setDefault(name, value);
      defaults = await privacy.defaults();
    } catch (e) {
      say(`Could not change the default: ${message(e)}`, true);
    }
  }

  async function clearSite(s: SiteSummary): Promise<void> {
    try {
      await privacy.clearSite(s.origin);
      say(`Data of ${s.site} deleted`);
      await loadList();
    } catch (e) {
      say(`Could not delete the data: ${message(e)}`, true);
    }
  }

  async function clearAll(): Promise<void> {
    if (!confirmAll) {
      confirmAll = true;
      return;
    }
    confirmAll = false;
    try {
      await privacy.clearAll();
      say('All cookies and site data deleted');
      await loadList();
    } catch (e) {
      say(`Could not delete the data: ${message(e)}`, true);
    }
  }

  // ------------------------------------------------------------------ one site

  let site = $state.raw<SiteDetails | null>(null);

  async function loadSite(): Promise<void> {
    try {
      site = await privacy.site(origin);
      error = '';
    } catch (e) {
      error = message(e);
    }
  }

  async function setPermission(name: string, value: PermValue): Promise<void> {
    try {
      await privacy.setPermission(origin, name, value);
      await loadSite();
    } catch (e) {
      say(`Could not change the permission: ${message(e)}`, true);
    }
  }

  async function setRule(rule: CookieRule): Promise<void> {
    if (!site) return;
    try {
      await privacy.setCookies(site.site, rule);
      await loadSite();
    } catch (e) {
      say(`Could not change the cookie setting: ${message(e)}`, true);
    }
  }

  async function clearThisSite(): Promise<void> {
    try {
      await privacy.clearSite(origin);
      say('Cookies and site data deleted');
      await loadSite();
    } catch (e) {
      say(`Could not delete the data: ${message(e)}`, true);
    }
  }

  async function resetThisSite(): Promise<void> {
    try {
      await privacy.resetSite(origin);
      say('Permissions reset');
      await loadSite();
    } catch (e) {
      say(`Could not reset the site: ${message(e)}`, true);
    }
  }

  const choices = (p: Permission): PermValue[] => (p.canAsk ? ['allow', 'block', 'ask'] : ['allow', 'block']);
  const expiry = (ms: number) => (ms > 0 ? new Date(ms).toLocaleDateString() : '');

  const load = () => (origin ? loadSite() : loadList());

  onMount(() => {
    document.title = origin ? `Site settings - ${origin}` : 'Site settings';
    // The page's single event subscription (shared with the settings route).
    api.onEvent((e) => {
      if (e.event === 'settings.changed') {
        const t = themeFromChange(e.data);
        if (t) applyTheme(t);
      } else if (e.event === 'privacy.changed') {
        void load();
      }
    });
    // Deep links within the page: #site-data, #sites, #defaults.
    void load().then(async () => {
      await tick();
      if (location.hash) document.getElementById(location.hash.slice(1))?.scrollIntoView({ block: 'start' });
    });
  });
</script>

<header>
  <div class="bar">
    <button class="back" type="button" onclick={() => go(origin ? '/site/' : '/#privacy')} aria-label={origin ? 'All sites' : 'Back to settings'}>
      <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true" focusable="false"><path d="M15 6l-6 6l6 6" /></svg>
    </button>
    <h1>{origin ? 'Site settings' : 'All sites'}</h1>
  </div>
</header>

<main>
  {#if isMock}<p class="hint">Development mock: changes are not saved.</p>{/if}
  <!-- A failed refresh over data already shown; a first load that failed is the error state below (UI-009). -->
  {#if error && (origin ? site : sites)}<p class="hint error" role="alert">{error}</p>{/if}

  {#if origin}
    {#if site}
      <h2 class="mono">{site.origin}</h2>

      <h3>Permissions</h3>
      <div class="card">
        {#each site.permissions as p (p.name)}
          <div class="row">
            <div class="text">
              <label class="label" for="perm-{p.name}">{PERMISSION_LABELS[p.name] ?? p.name}</label>
              {#if p.value === 'default'}<span class="hint">Default: {VALUE_LABELS[p.effective]}</span>{/if}
              {#if PERMISSION_HINTS[p.name]}<span class="hint">{PERMISSION_HINTS[p.name]}</span>{/if}
              {#if p.value === 'block' && p.effective === 'allow'}<span class="hint">Not in effect while the default allows it.</span>{/if}
            </div>
            <Select
              id="perm-{p.name}"
              value={p.value as string}
              options={[
                { value: 'default', label: `Default (${VALUE_LABELS[p.default]})` },
                ...choices(p).map((v) => ({ value: v as string, label: VALUE_LABELS[v] })),
              ]}
              onchange={(v) => setPermission(p.name, v as PermValue)}
            />
          </div>
        {/each}
        <div class="row">
          <div class="text">
            <span class="label">Shields</span>
            <span class="hint">Ad and tracker blocking for this site is set in Shields.</span>
          </div>
          <button class="button" type="button" onclick={() => go('/#shields')}>Shields settings</button>
        </div>
        <div class="row">
          <div class="text"><span class="label">Reset permissions</span></div>
          <button class="button" type="button" onclick={resetThisSite}>Reset</button>
        </div>
      </div>

      <h3 id="site-data">Cookies and site data</h3>
      <div class="card">
        <div class="row">
          <div class="text">
            <label class="label" for="cookie-rule">Cookies</label>
            <span class="hint">For {site.site} and its subdomains.{site.thirdPartyCookiesBlocked ? ' Third-party cookies are blocked by default.' : ''}</span>
          </div>
          <Select
            id="cookie-rule"
            value={site.cookieRule as string}
            options={Object.entries(RULE_LABELS).map(([id, label]) => ({ value: id, label }))}
            onchange={(v) => setRule(v as CookieRule)}
          />
        </div>
        <div class="row">
          <div class="text">
            <span class="label">Stored data</span>
            <span class="hint">{site.cookieCount} {site.cookieCount === 1 ? 'cookie' : 'cookies'} · {formatBytes(site.storageUsage)} of other storage for {site.origin}</span>
          </div>
          <button class="button" type="button" disabled={site.cookieCount === 0 && site.storageUsage <= 0} onclick={clearThisSite}>Delete data</button>
        </div>
        {#if site.cookies.length > 0}
          <div class="row column">
            <ul class="list cookies" aria-label="Cookies">
              {#each site.cookies as c, i (i)}
                <li>
                  <span class="mono">{c.name}</span>
                  <span class="hint">{c.domain}{c.path !== '/' ? c.path : ''} · {c.session ? 'session' : `until ${expiry(c.expires)}`}{c.secure ? ' · secure' : ''}{c.httpOnly ? ' · HttpOnly' : ''}{c.sameSite !== 'unspecified' ? ` · SameSite=${c.sameSite}` : ''}</span>
                </li>
              {/each}
            </ul>
            {#if site.cookieCount > site.cookies.length}<p class="hint">and {site.cookieCount - site.cookies.length} more</p>{/if}
          </div>
        {/if}
      </div>
    {:else if error}
      <StatePanel kind="error" glyph={GLYPH.sites} title="The settings of {origin} could not be loaded" text={error} action={{ label: 'Try again', run: load }} />
    {:else}
      <StatePanel kind="loading" />
    {/if}
  {:else}
    <h3 id="sites">Sites with data or exceptions</h3>
    <div class="card">
      <div class="row">
        <input class="field" type="search" placeholder="Filter sites" aria-label="Filter sites" value={filter} oninput={(e) => (filter = e.currentTarget.value)} />
        <button class="button" type="button" disabled={!sites || totalCookies === 0} onclick={clearAll}>{confirmAll ? 'Click again to delete all' : 'Delete all data'}</button>
      </div>
      {#if !sites}
        <div class="row">
          {#if error}
            <StatePanel compact kind="error" title="Sites could not be loaded: {error}" action={{ label: 'Try again', run: load }} />
          {:else}
            <StatePanel compact kind="loading" />
          {/if}
        </div>
      {:else if shown.length === 0}
        <div class="row">
          {#if sites.length === 0}
            <StatePanel compact glyph={GLYPH.sites} title="No site has stored cookies or has exceptions." />
          {:else}
            <StatePanel compact glyph={GLYPH.search} title="No site matches “{filter.trim()}”." />
          {/if}
        </div>
      {/if}
      {#each shown as s (s.site)}
        <div class="row">
          <div class="text">
            <span class="label">{s.site}</span>
            <span class="hint">
              {s.cookies} {s.cookies === 1 ? 'cookie' : 'cookies'}{s.permissions > 0 ? ` · ${s.permissions} ${s.permissions === 1 ? 'permission' : 'permissions'} changed` : ''}{s.cookieRule !== 'default' ? ` · ${RULE_LABELS[s.cookieRule]}` : ''}
            </span>
          </div>
          {#if s.cookies > 0}<button class="link-button" type="button" aria-label="Delete the data of {s.site}" onclick={() => clearSite(s)}>Delete data</button>{/if}
          <button class="button" type="button" onclick={() => go(sitePath(s.origin))}>Details</button>
        </div>
      {/each}
    </div>
    <p class="hint note">Sites that store only local storage or databases without cookies are not listed; open a site's details to see and delete them.</p>

    <h3 id="defaults">Default behavior</h3>
    <div class="card">
      {#if defaults}
        {#each defaults as p (p.name)}
          <div class="row">
            <div class="text">
              <label class="label" for="def-{p.name}">{PERMISSION_LABELS[p.name] ?? p.name}</label>
              {#if PERMISSION_HINTS[p.name]}<span class="hint">{PERMISSION_HINTS[p.name]}</span>{/if}
            </div>
            <Select
              id="def-{p.name}"
              value={p.value as string}
              options={choices(p).map((v) => ({ value: v as string, label: VALUE_LABELS[v] }))}
              onchange={(v) => setDefault(p.name, v as PermValue)}
            />
          </div>
        {/each}
      {:else if !error}
        <div class="row"><StatePanel compact kind="loading" /></div>
      {/if}
    </div>
  {/if}
</main>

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
    gap: var(--space-3);
    max-width: 800px;
    height: 64px;
    margin: 0 auto;
    padding: 0 var(--space-6);
  }
  h1 {
    margin: 0;
    font-size: var(--text-3xl);
    font-weight: var(--weight-semibold);
  }
  h2 {
    margin: var(--space-6) 0 0;
    font-size: var(--text-2xl);
    font-weight: var(--weight-semibold);
  }
  .back {
    display: grid;
    place-items: center;
    width: 32px;
    height: 32px;
    border: 0;
    border-radius: var(--radius-md);
    background: none;
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .back:hover {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  .back:active {
    background: var(--surface-pressed);
    scale: 0.94;
  }
  .icon {
    fill: none;
    stroke: currentColor;
    stroke-width: 1.75;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  main {
    max-width: 800px;
    margin: 0 auto;
    padding: 0 var(--space-6) var(--space-6);
  }
  .cookies li {
    flex-wrap: wrap;
    justify-content: flex-start;
    padding: var(--space-1) 0;
  }
  .note {
    margin-top: var(--space-3);
  }
</style>
