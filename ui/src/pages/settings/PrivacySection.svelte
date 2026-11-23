<script lang="ts">
  // The "Privacy and security" section of veyra://settings/, lazily loaded by Settings.svelte (which owns the
  // <section>, its heading and the search index): browsing history and data (HIS-*, HIS-003), third-party cookies
  // and their per-site exceptions (PRIV-010, PERM-006), the entry to site settings and site data (PERM-003,
  // PERM-007, veyra://settings/site/), referrer trimming (PRIV-014), WebRTC IP handling (PRIV-015) and secure DNS
  // (SEC-022). Data layers: ./api.ts (history, clear data) and ./privacyApi.ts.
  import { onMount } from 'svelte';
  import './panel.css';
  import { api, onPageEvent, type HistorySettings } from './api';
  import { go, privacy, type DnsMode, type PrivacySettings, type ReferrerPolicy, type WebRtcPolicy } from './privacyApi';
  import StatePanel from '../../components/feedback/StatePanel.svelte';

  let { say, show }: { say: (message: string, error?: boolean) => void; show: (id: string) => boolean } = $props();

  const message = (e: unknown) => (e instanceof Error ? e.message : String(e));

  // ------------------------------------------------------------------ history and browsing data

  let hist: HistorySettings | null = $state(null);
  /** False until history.settings answered (UI-009: loading, not "not available", meanwhile). */
  let histDone = $state(false);
  const loadHistory = () =>
    api.history().then(
      (h) => (hist = h),
      () => (hist = null),
    ).finally(() => (histDone = true));

  const RETENTION = [
    { days: 30, label: '30 days' },
    { days: 90, label: '90 days' },
    { days: 365, label: '1 year' },
    { days: 0, label: 'Forever' },
  ];

  async function setRetention(days: number): Promise<void> {
    try {
      await api.setRetention(days);
      if (hist) hist.retentionDays = days;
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

  // The confirmation dialog loads on first use.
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

  // ------------------------------------------------------------------ privacy defaults

  let s = $state.raw<PrivacySettings | null>(null);
  const loadPrivacy = () => privacy.settings().then((v) => (s = v), () => (s = null));

  async function apply(run: () => Promise<PrivacySettings>, failure: string): Promise<boolean> {
    try {
      s = await run();
      return true;
    } catch (e) {
      say(`${failure}: ${message(e)}`, true);
      void loadPrivacy();
      return false;
    }
  }

  let newException = $state('');
  async function addException(e: SubmitEvent): Promise<void> {
    e.preventDefault();
    const site = newException.trim();
    if (!site) return;
    try {
      await privacy.setCookies(site, 'allow');
      newException = '';
      await loadPrivacy();
    } catch (err) {
      say(`Could not add the site: ${message(err)}`, true);
    }
  }
  async function removeException(site: string): Promise<void> {
    try {
      await privacy.setCookies(site, 'default');
      await loadPrivacy();
    } catch (e) {
      say(`Could not remove the site: ${message(e)}`, true);
    }
  }

  const REFERRER: { id: ReferrerPolicy; label: string }[] = [
    { id: 'trim', label: 'Origin only for other sites' },
    { id: 'strict', label: 'Never send to other sites' },
    { id: 'chromium', label: 'Let pages decide (Chromium default)' },
  ];
  const WEBRTC: { id: WebRtcPolicy; label: string }[] = [
    { id: 'public-only', label: 'Hide local addresses' },
    { id: 'default', label: 'Hide local addresses with mDNS (Chromium default)' },
    { id: 'proxy-only', label: 'Use a proxy only (may break calls)' },
  ];
  const DNS_MODES: { id: DnsMode; label: string }[] = [
    { id: 'automatic', label: 'Automatic: use your DNS provider securely when it supports it' },
    { id: 'secure', label: 'Always secure, with a provider you choose' },
    { id: 'off', label: 'Off: use your system DNS' },
  ];

  // Secure DNS form (applied with Save in "secure" mode, immediately otherwise).
  let dnsProvider = $state('cloudflare');
  let dnsCustom = $state('');
  let dnsSecure = $state(false);
  $effect(() => {
    if (!s) return;
    dnsSecure = s.dns.mode === 'secure';
    if (s.dns.provider) dnsProvider = s.dns.provider;
    dnsCustom = s.dns.custom;
  });
  const needsCustom = $derived(dnsProvider === 'nextdns' || dnsProvider === 'custom');

  async function setDnsMode(mode: DnsMode): Promise<void> {
    if (mode === 'secure') {
      dnsSecure = true; // Waits for a provider and Save.
      return;
    }
    dnsSecure = false;
    if (await apply(() => privacy.setDns(mode), 'Could not change secure DNS')) say('Secure DNS changed');
  }
  async function saveDns(e: SubmitEvent): Promise<void> {
    e.preventDefault();
    if (await apply(() => privacy.setDns('secure', dnsProvider, dnsCustom.trim()), 'Could not change secure DNS')) {
      say('Secure DNS changed');
    }
  }

  let historyTimer: ReturnType<typeof setTimeout> | undefined;
  onMount(() => {
    void loadHistory();
    void loadPrivacy();
    const stop = onPageEvent((e) => {
      if (e.event === 'history.changed') {
        // Bursts of visits: reload once.
        clearTimeout(historyTimer);
        historyTimer = setTimeout(() => void loadHistory(), 200);
      } else if (e.event === 'privacy.changed') {
        void loadPrivacy();
      }
    });
    return () => {
      clearTimeout(historyTimer);
      stop();
    };
  });
</script>

<div class="pv">
  <div class="card">
    {#if show('history-retention')}
      <div class="row" id="history-retention">
        <div class="text">
          <label class="label" for="retention">Keep browsing history for</label>
          <span class="hint">Older visits are deleted automatically.</span>
        </div>
        <select id="retention" disabled={!hist} onchange={(e) => setRetention(Number(e.currentTarget.value))}>
          {#each RETENTION as r (r.days)}<option value={r.days} selected={(hist?.retentionDays ?? 365) === r.days}>{r.label}</option>{/each}
          {#if hist && !RETENTION.some((r) => r.days === hist?.retentionDays)}
            <option value={hist.retentionDays} selected>{hist.retentionDays} days</option>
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
        {#if hist}
          {#if hist.excludedHosts.length > 0}
            <ul class="list">
              {#each hist.excludedHosts as host (host)}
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
        {:else if histDone}
          <StatePanel compact kind="error" title="History settings are not available." action={{ label: 'Try again', run: loadHistory }} />
        {:else}
          <StatePanel compact kind="loading" />
        {/if}
      </div>
    {/if}
  </div>

  {#if show('third-party-cookies') || show('site-settings')}
    <h3>Cookies and site permissions</h3>
    <div class="card">
      {#if show('third-party-cookies')}
        <div class="row" id="third-party-cookies">
          <div class="text">
            <label class="label" for="pv-3pc">Block third-party cookies</label>
            <span class="hint">Sites embedded in other sites cannot use cookies to follow you. Private windows always block them.</span>
          </div>
          <input id="pv-3pc" class="switch" type="checkbox" role="switch" disabled={!s} checked={s?.blockThirdPartyCookies ?? true}
            onchange={(e) => apply(() => privacy.setSettings({ blockThirdPartyCookies: e.currentTarget.checked }), 'Could not change the setting')} />
        </div>
        {#if s?.blockThirdPartyCookies}
          <div class="row column" id="cookie-exceptions">
            <div class="text">
              <span class="label">Sites allowed to use third-party cookies</span>
              <span class="hint">On these sites (and their subdomains) embedded content may use cookies, for sign-in or comments that break otherwise.</span>
            </div>
            {#if s.thirdPartyAllowed.length > 0}
              <ul class="list">
                {#each s.thirdPartyAllowed as site (site)}
                  <li>
                    <span>{site}</span>
                    <button class="link-button" type="button" aria-label="Block third-party cookies on {site} again" onclick={() => removeException(site)}>Remove</button>
                  </li>
                {/each}
              </ul>
            {/if}
            <form class="add" onsubmit={addException}>
              <input type="text" value={newException} oninput={(e) => (newException = e.currentTarget.value)} placeholder="example.com" aria-label="Site allowed to use third-party cookies" spellcheck="false" autocomplete="off" />
              <button class="button" type="submit" disabled={!newException.trim()}>Add site</button>
            </form>
          </div>
        {/if}
      {/if}
      {#if show('site-settings')}
        <div class="row" id="site-settings">
          <div class="text">
            <span class="label">Site settings and data</span>
            <span class="hint">Permissions, pop-ups and cookies of every site, their defaults, and what sites store.</span>
          </div>
          <button class="button" type="button" onclick={() => go('/site/')}>All sites…</button>
        </div>
      {/if}
    </div>
  {/if}

  {#if show('referrer') || show('webrtc') || show('secure-dns')}
    <h3>Security</h3>
    <div class="card">
      {#if show('referrer')}
        <div class="row" id="referrer">
          <div class="text">
            <label class="label" for="pv-referrer">Referrer sent to other sites</label>
            <span class="hint">What a site learns about the page you came from.</span>
          </div>
          <select id="pv-referrer" disabled={!s} onchange={(e) => apply(() => privacy.setSettings({ referrerPolicy: e.currentTarget.value as ReferrerPolicy }), 'Could not change the setting')}>
            {#each REFERRER as r (r.id)}<option value={r.id} selected={s?.referrerPolicy === r.id}>{r.label}</option>{/each}
          </select>
        </div>
      {/if}
      {#if show('webrtc')}
        <div class="row" id="webrtc">
          <div class="text">
            <label class="label" for="pv-webrtc">WebRTC IP addresses</label>
            <span class="hint">Keeps calls and video chats from revealing your local network addresses.</span>
          </div>
          <select id="pv-webrtc" disabled={!s} onchange={(e) => apply(() => privacy.setSettings({ webrtcPolicy: e.currentTarget.value as WebRtcPolicy }), 'Could not change the setting')}>
            {#each WEBRTC as r (r.id)}<option value={r.id} selected={s?.webrtcPolicy === r.id}>{r.label}</option>{/each}
          </select>
        </div>
      {/if}
      {#if show('secure-dns')}
        <form class="row column" id="secure-dns" onsubmit={saveDns}>
          <div class="text">
            <label class="label" for="pv-dns">Secure DNS</label>
            <span class="hint">Encrypts the lookups of site addresses (DNS over HTTPS). Applies to every profile.</span>
          </div>
          <select id="pv-dns" disabled={!s?.dns.editable} onchange={(e) => setDnsMode(e.currentTarget.value as DnsMode)}>
            {#each DNS_MODES as m (m.id)}<option value={m.id} selected={(dnsSecure ? 'secure' : s?.dns.mode) === m.id}>{m.label}</option>{/each}
          </select>
          {#if dnsSecure && s}
            <div class="add">
              <select aria-label="Secure DNS provider" onchange={(e) => (dnsProvider = e.currentTarget.value)}>
                {#each s.dnsProviders as p (p.id)}<option value={p.id} selected={dnsProvider === p.id}>{p.name}</option>{/each}
              </select>
              {#if needsCustom}
                <input type="text" value={dnsCustom} oninput={(e) => (dnsCustom = e.currentTarget.value)} spellcheck="false" autocomplete="off"
                  aria-label={dnsProvider === 'nextdns' ? 'NextDNS configuration ID' : 'DNS over HTTPS URL'}
                  placeholder={dnsProvider === 'nextdns' ? 'Configuration ID, e.g. abc123' : 'https://dns.example/dns-query'} />
              {/if}
              <button class="button" type="submit" disabled={needsCustom && !dnsCustom.trim()}>Save</button>
            </div>
          {/if}
          {#if s && !s.dns.editable}<p class="hint">Managed by a policy on this computer.</p>{/if}
        </form>
      {/if}
    </div>
  {/if}
</div>

{#if ClearDialog && pending}
  <ClearDialog kind={pending} onclose={onDialogClose} />
{/if}
