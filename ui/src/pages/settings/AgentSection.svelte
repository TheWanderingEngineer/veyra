<script lang="ts">
  // Settings -> Claude & agents (AGT-001..AGT-008, docs/bridge/agent.md): the Veyra Agent Connector. A lazy chunk
  // (sections.ts). Turn it on, copy the setup for Claude Code / the Claude desktop app (the access key is fetched
  // only for Copy / Show and never kept in the page), where Claude browses, what needs a yes, the activity log, Stop.
  // State: agent.get + the "agent.state" event. Every reply is untrusted input and checked here.
  import { onMount } from 'svelte';
  import Switch from '../../lib/controls/Switch.svelte';
  import Segmented from '../../lib/controls/Segmented.svelte';
  import StatePanel from '../../components/feedback/StatePanel.svelte';
  import type { SectionProps } from './sections';
  import { api, onPageEvent } from './api';

  let { say, show }: SectionProps = $props();

  type Decision = 'allow' | 'ask';
  interface Session {
    client: string;
    version: string;
    since: number;
  }
  interface State {
    enabled: boolean;
    listening: boolean;
    error: string;
    port: number;
    defaultPort: number;
    profileDir: string;
    exePath: string;
    userDataDir: string;
    browsing: 'own' | 'current';
    policy: { read: Decision; act: Decision; sensitive: Decision; vaultContent: Decision };
    tools: number;
    sessions: Session[];
  }
  interface Entry {
    id: number;
    time: number;
    client: string;
    tool: string;
    args: string;
    outcome: string;
  }

  const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null;
  const str = (v: unknown, max = 2000) => (typeof v === 'string' ? v.slice(0, max) : '');
  const num = (v: unknown) => (typeof v === 'number' && Number.isFinite(v) ? v : 0);
  const dec = (v: unknown): Decision => (v === 'allow' ? 'allow' : 'ask');

  function parse(d: unknown): State | null {
    if (!isObj(d) || typeof d.enabled !== 'boolean') return null;
    const p = isObj(d.policy) ? d.policy : {};
    return {
      enabled: d.enabled,
      listening: d.listening === true,
      error: str(d.error, 300),
      port: num(d.port),
      defaultPort: num(d.defaultPort),
      profileDir: str(d.profileDir, 200),
      exePath: str(d.exePath, 1000),
      userDataDir: str(d.userDataDir, 1000),
      browsing: d.browsing === 'current' ? 'current' : 'own',
      policy: { read: dec(p.read), act: dec(p.act), sensitive: dec(p.sensitive), vaultContent: dec(p.vaultContent) },
      tools: num(d.tools),
      sessions: Array.isArray(d.sessions)
        ? d.sessions.filter(isObj).map((x) => ({ client: str(x.client, 80) || 'MCP client', version: str(x.version, 40), since: num(x.since) }))
        : [],
    };
  }

  let s = $state.raw<State | null>(null);
  let failed = $state(false);
  let log = $state.raw<Entry[]>([]);
  let logAll = $state(false);
  let token = $state(''); // Only while "Show" is on.
  let portDraft = $state('');
  let confirmNewKey = $state(false);

  async function load(): Promise<void> {
    try {
      s = parse(await api.call('agent.get'));
      failed = s === null;
    } catch {
      failed = s === null;
    }
  }
  async function loadLog(): Promise<void> {
    try {
      const r = await api.call('agent.log', { limit: 500 });
      const list = isObj(r) && Array.isArray(r.entries) ? r.entries : [];
      log = list.filter(isObj).map((e) => ({
        id: num(e.id),
        time: num(e.time),
        client: str(e.client, 80),
        tool: str(e.tool, 80),
        args: str(e.args, 400),
        outcome: str(e.outcome, 400),
      }));
    } catch {
      /* Keep the last list. */
    }
  }

  let logTimer: ReturnType<typeof setTimeout> | undefined;
  onMount(() => {
    void load();
    void loadLog();
    const off = onPageEvent((e) => {
      if (e.event !== 'agent.state') return;
      const next = parse(e.data);
      if (next) s = next;
      clearTimeout(logTimer);
      logTimer = setTimeout(() => void loadLog(), 400);
    });
    return () => {
      off();
      clearTimeout(logTimer);
    };
  });

  async function set(args: Record<string, unknown>, failure: string): Promise<void> {
    try {
      const next = parse(await api.call('agent.set', args));
      if (next) s = next;
    } catch (e) {
      say(`${failure}: ${e instanceof Error ? e.message : 'failed'}`, true);
      void load();
    }
  }

  async function getToken(): Promise<string> {
    const r = await api.call('agent.token');
    const t = isObj(r) ? str(r.token, 200) : '';
    if (!/^[0-9a-f]{32,128}$/i.test(t)) throw new Error('no access key');
    return t;
  }

  const url = $derived(`http://127.0.0.1:${s?.port ?? 0}/mcp`);
  const codeCommand = (key: string) =>
    `claude mcp add --scope user --transport http veyra ${url} --header "Authorization: Bearer ${key}"`;
  const desktopJson = $derived.by(() => {
    if (!s) return '';
    const args = ['--mcp-stdio'];
    if (s.userDataDir) args.push(`--veyra-user-data-dir=${s.userDataDir}`);
    if (s.profileDir) args.push(`--veyra-profile=${s.profileDir}`);
    return JSON.stringify({ mcpServers: { veyra: { command: s.exePath || 'veyra', args } } }, null, 2);
  });

  async function copy(text: () => Promise<string> | string, done: string): Promise<void> {
    try {
      await navigator.clipboard.writeText(await text());
      say(done);
    } catch {
      say('Could not copy. Is the connector on?', true);
    }
  }

  async function toggleToken(): Promise<void> {
    if (token) {
      token = '';
      return;
    }
    try {
      token = await getToken();
    } catch {
      say('The access key is not available.', true);
    }
  }

  async function newKey(): Promise<void> {
    confirmNewKey = false;
    try {
      await api.call('agent.regenerateToken');
      token = '';
      say('New access key made. Copy the setup command again: connected apps were signed out.');
      void load();
    } catch {
      say('Could not make a new access key.', true);
    }
  }

  async function savePort(): Promise<void> {
    const p = Number(portDraft);
    if (!Number.isInteger(p) || p < 1024 || p > 65535) {
      say('Use a port from 1024 to 65535.', true);
      return;
    }
    await set({ port: p }, 'Could not change the port');
    portDraft = '';
  }

  async function stop(): Promise<void> {
    try {
      await api.call('agent.stop');
      say('Stopped. Claude can no longer use Veyra until you turn the connector on again.');
      void load();
    } catch {
      say('Could not stop the connector.', true);
    }
  }

  async function clearLog(): Promise<void> {
    try {
      await api.call('agent.clearLog');
      log = [];
      say('Activity cleared.');
    } catch {
      say('Could not clear the activity.', true);
    }
  }

  const POLICY = [
    ['allow', 'Allowed'],
    ['ask', 'Ask me'],
  ] as const;
  const time = (ms: number) =>
    ms ? new Date(ms).toLocaleString(undefined, { month: 'short', day: 'numeric', hour: '2-digit', minute: '2-digit', second: '2-digit' }) : '';
  const shown = $derived(logAll ? log : log.slice(0, 30));
  const bad = (o: string) => /^(denied|error|refused|timed out|cancel|failed|stop)/i.test(o);
</script>

{#if !s}
  <div class="card">
    <div class="row">
      {#if failed}
        <StatePanel compact kind="error" title="The Claude connector is not available in this build." />
      {:else}
        <StatePanel compact kind="loading" />
      {/if}
    </div>
  </div>
{:else}
  <div class="card">
    {#if show('agent-enabled')}
      <div class="row" id="agent-enabled">
        <div class="text">
          <label class="label" for="agent-on">Let Claude use Veyra</label>
          <span class="hint">
            {#if !s.enabled}
              Off. When on, Claude (Claude Code, the Claude app) can open pages, read them, click and type, and manage
              your tabs, through a connection only apps on this computer with the access key can use. Private windows
              are never visible to it.
            {:else if s.error}
              <span class="agent-bad">Not running: {s.error}</span>
            {:else if s.listening}
              On, at <span class="mono">{url}</span>, {s.tools} tools.
            {:else}
              Starting…
            {/if}
          </span>
        </div>
        <Switch id="agent-on" checked={s.enabled} onchange={(e) => void set({ enabled: e.currentTarget.checked }, 'Could not change the connector')} />
      </div>
    {/if}
    {#if s.enabled && show('agent-enabled')}
      <div class="row">
        <div class="text">
          <span class="label">{s.sessions.length ? `Connected: ${s.sessions.map((x) => x.client).join(', ')}` : 'Nothing connected right now'}</span>
          <span class="hint">Stop ends every Claude session at once and turns the connector off.</span>
        </div>
        <button class="button danger" type="button" onclick={() => void stop()}>Stop</button>
      </div>
    {/if}
  </div>

  {#if show('agent-setup')}
    <h3 id="agent-setup">Connect Claude</h3>
    <div class="card">
      <div class="row column">
        <div class="text">
          <span class="label">Claude Code</span>
          <span class="hint">Run this once in a terminal. Check: run <span class="mono">/mcp</span> in Claude Code; veyra should show connected.</span>
        </div>
        <pre class="agent-code" aria-label="Setup command">{codeCommand(token || '••••••••')}</pre>
        <div class="agent-buttons">
          <button class="button primary" type="button" disabled={!s.enabled} onclick={() => void copy(async () => codeCommand(await getToken()), 'Command copied, with your access key.')}>Copy command</button>
        </div>
      </div>
      <div class="row column">
        <div class="text">
          <span class="label">Claude desktop app</span>
          <span class="hint">Add this to the app's MCP settings (Settings → Developer → Edit config). It needs no key: it reads it from this computer.</span>
        </div>
        <pre class="agent-code" aria-label="Claude desktop configuration">{desktopJson}</pre>
        <div class="agent-buttons">
          <button class="button" type="button" onclick={() => void copy(() => desktopJson, 'Configuration copied.')}>Copy configuration</button>
        </div>
      </div>
      <div class="row" id="agent-key">
        <div class="text">
          <span class="label">Access key</span>
          <span class="hint mono">{token || 'Hidden'}</span>
        </div>
        <div class="agent-buttons">
          <button class="button" type="button" disabled={!s.enabled} onclick={() => void toggleToken()}>{token ? 'Hide' : 'Show'}</button>
          {#if confirmNewKey}
            <button class="button danger" type="button" onclick={() => void newKey()}>Make new key</button>
            <button class="button" type="button" onclick={() => (confirmNewKey = false)}>Cancel</button>
          {:else}
            <button class="button" type="button" disabled={!s.enabled} onclick={() => (confirmNewKey = true)} title="Signs out every connected app">New key…</button>
          {/if}
        </div>
      </div>
      <div class="row" id="agent-port">
        <div class="text">
          <label class="label" for="agent-port-field">Port</label>
          <span class="hint">Change it only if another app uses {s.port}. Then copy the setup again.</span>
        </div>
        <div class="agent-buttons">
          <input
            id="agent-port-field"
            class="field agent-port"
            inputmode="numeric"
            placeholder={String(s.port)}
            bind:value={portDraft}
            onkeydown={(e) => e.key === 'Enter' && void savePort()}
          />
          {#if portDraft}<button class="button" type="button" onclick={() => void savePort()}>Save</button>{/if}
        </div>
      </div>
    </div>
  {/if}

  {#if show('agent-browsing')}
    <h3 id="agent-browsing">Where Claude browses</h3>
    <div class="card">
      <div class="row column">
        <Segmented
          name="agent-browsing"
          label="Where Claude browses"
          options={[
            ['own', 'Its own window'],
            ['current', 'My current window'],
          ]}
          value={s.browsing}
          onchange={(v) => void set({ browsing: v }, 'Could not change where Claude browses')}
        />
        <span class="hint">
          {s.browsing === 'own'
            ? 'Claude opens pages in a window of its own, marked "Claude", behind yours. It stays signed in like you. Closing that window is fine: Claude opens a new one when it needs it.'
            : 'Claude opens pages as background tabs in the window you use, marked with an accent edge.'}
          Either way it can see and arrange your other tabs when it asks for them by name.
        </span>
      </div>
    </div>
  {/if}

  {#if show('agent-policy')}
    <h3 id="agent-policy">What needs your yes</h3>
    <div class="card">
      {#each [['read', 'Reading', 'Tab lists, page text, screenshots, your settings.'], ['act', 'Small actions', 'Opening pages, clicking, typing, arranging tabs.'], ['sensitive', 'Sensitive actions', 'Sign-in and other forms, payments, downloads, deleting things, closing several tabs, changing settings.'], ['vaultContent', 'Reading Vault and Stash content', 'The text of your Vault notes and Stash items. Names and lists count as Reading. Separate from sensitive actions: allowing those does not let Claude read your notes.']] as const as [key, title, hint] (key)}
        <div class="row">
          <div class="text">
            <span class="label" id="agent-policy-{key}">{title}</span>
            <span class="hint">{hint}{key === 'sensitive' && s.policy.sensitive === 'allow' ? ' Claude does these without asking.' : ''}{key === 'vaultContent' && s.policy.vaultContent === 'allow' ? ' Claude reads them without asking.' : ''}</span>
          </div>
          <Segmented
            name="agent-policy-{key}"
            labelledby="agent-policy-{key}"
            options={POLICY}
            value={s.policy[key]}
            onchange={(v) => void set({ policy: { [key]: v } }, 'Could not change the setting')}
          />
        </div>
      {/each}
      <div class="row">
        <span class="hint">A question waits up to two minutes in the sidebar; no answer counts as No. Password, card and code fields are never filled by Claude.</span>
      </div>
    </div>
  {/if}

  {#if show('agent-activity')}
    <h3 id="agent-activity">Activity</h3>
    <div class="card">
      {#if log.length === 0}
        <div class="row"><span class="hint">Nothing yet. Every tool Claude uses is listed here (the last 500).</span></div>
      {:else}
        <ol class="agent-log" aria-label="Claude's recent activity">
          {#each shown as e (e.id)}
            <li>
              <time class="when">{time(e.time)}</time>
              <span class="what"><span class="mono">{e.tool}</span>{#if e.args}<span class="args"> {e.args}</span>{/if}</span>
              <span class="outcome" class:agent-bad={bad(e.outcome)}>{e.client ? `${e.client} · ` : ''}{e.outcome}</span>
            </li>
          {/each}
        </ol>
        <div class="row">
          {#if log.length > shown.length}
            <button class="link-button" type="button" onclick={() => (logAll = true)}>Show all {log.length}</button>
          {:else}
            <span class="hint">{log.length} {log.length === 1 ? 'entry' : 'entries'}</span>
          {/if}
          <button class="button" type="button" onclick={() => void clearLog()}>Clear</button>
        </div>
      {/if}
    </div>
  {/if}
{/if}

<style>
  .agent-code {
    margin: 0;
    padding: var(--space-3);
    border-radius: var(--radius-md);
    background: var(--surface-pressed);
    border: var(--border-w) solid var(--border);
    font-family: var(--font-mono);
    font-size: var(--text-xs);
    line-height: 1.5;
    white-space: pre-wrap;
    overflow-wrap: anywhere;
    direction: ltr;
    text-align: start;
    user-select: all;
  }
  .agent-buttons {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
    align-items: center;
  }
  .agent-port {
    inline-size: 7em;
  }
  .agent-bad {
    color: var(--danger);
  }
  .agent-log {
    margin: 0;
    padding: 0;
    list-style: none;
    max-block-size: 420px;
    overflow-y: auto;
  }
  .agent-log li {
    display: grid;
    grid-template-columns: auto 1fr;
    gap: 2px var(--space-3);
    padding: var(--space-2) var(--space-4);
    border-block-end: var(--border-w) solid var(--border);
    font-size: var(--text-sm);
  }
  .agent-log .when {
    color: var(--text-tertiary);
    font-variant-numeric: tabular-nums;
    white-space: nowrap;
  }
  .agent-log .what {
    min-inline-size: 0;
    overflow-wrap: anywhere;
  }
  .agent-log .args {
    margin-inline-start: 0.5ch;
    color: var(--text-secondary);
  }
  .agent-log .outcome {
    grid-column: 2;
    color: var(--text-secondary);
    font-size: var(--text-xs);
    overflow-wrap: anywhere;
  }
</style>
