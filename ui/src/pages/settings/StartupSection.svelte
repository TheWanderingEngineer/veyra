<script lang="ts">
  // On startup section of veyra://settings/#startup (SES-001..003): the new tab page, the last session or a list of
  // pages. A lazy chunk (sections.ts). Contract: docs/bridge/session.md. macOS only: keep running after the last
  // window closes (docs/bridge/profiles.md, profiles.getKeepRunning; hidden where it is not supported).
  import { onMount } from 'svelte';
  import type { SectionProps } from './sections';
  import { api, type KeepRunning, type Startup, type StartupMode } from './api';
  import StatePanel from '../../components/feedback/StatePanel.svelte';
  import Radio from '../../lib/controls/Radio.svelte';
  import Switch from '../../lib/controls/Switch.svelte';

  let { say, show }: SectionProps = $props();

  let startup: Startup | null = $state(null);
  let failed = $state(false);
  let newPage = $state('');
  const message = (e: unknown) => (e instanceof Error ? e.message : String(e));

  const load = () =>
    api.startup().then(
      (s) => ((startup = s), (failed = false)),
      () => (failed = true),
    );
  // Not shown until the reply says it is supported (macOS); a failed read hides it as well.
  let keepRunning: KeepRunning | null = $state(null);
  onMount(() => {
    void load();
    api.keepRunning().then(
      (k) => (keepRunning = k),
      () => (keepRunning = null),
    );
  });

  async function setKeepRunning(input: HTMLInputElement): Promise<void> {
    if (!keepRunning) return;
    const enabled = input.checked;
    try {
      await api.setKeepRunning(enabled);
      keepRunning.enabled = enabled;
    } catch (e) {
      input.checked = !enabled;
      say(`Could not change the setting: ${message(e)}`, true);
    }
  }

  // SES-001 (0.2.10): continuing where you left off is the default.
  const MODES: [StartupMode, string, string][] = [
    ['restore', 'Continue where you left off', 'Reopens every window and tab of your last session (the default).'],
    ['newtab', 'Open the new tab page', 'A fresh start every time.'],
    ['pages', 'Open specific pages', 'The pages you list below.'],
  ];

  async function setMode(mode: StartupMode): Promise<void> {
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
</script>

{#if show('startup-mode')}
  <div class="card" id="startup-mode">
    {#if startup}
      {@const st = startup}
      <fieldset class="choices">
        <legend class="sr-only">When Veyra starts</legend>
        {#each MODES as [mode, label, hint] (mode)}
          <label class="row choice">
            <Radio name="startup" checked={st.mode === mode} onchange={() => setMode(mode)} />
            <span class="text">
              <span class="label">{label}</span>
              <span class="hint">{hint}</span>
            </span>
          </label>
        {/each}
      </fieldset>
      {#if st.mode === 'pages'}
        <div class="row column">
          {#if st.pages.length === 0}
            <p class="hint">No pages yet: the new tab page opens instead.</p>
          {:else}
            <ul class="list">
              {#each st.pages as page (page)}
                <li>
                  <span class="mono">{page}</span>
                  <button class="link-button" type="button" aria-label="Remove {page}" onclick={() => savePages(st.pages.filter((p) => p !== page))}>Remove</button>
                </li>
              {/each}
            </ul>
          {/if}
          <form class="add" onsubmit={addPage}>
            <input class="field" type="text" value={newPage} oninput={(e) => (newPage = e.currentTarget.value)} placeholder="https://example.com" aria-label="Page to open on startup" spellcheck="false" autocomplete="off" />
            <button class="button" type="submit" disabled={!newPage.trim()}>Add page</button>
          </form>
        </div>
      {/if}
    {:else if failed}
      <div class="row"><StatePanel compact kind="error" title="Startup options are not available." action={{ label: 'Try again', run: load }} /></div>
    {:else}
      <div class="row"><StatePanel compact kind="loading" /></div>
    {/if}
  </div>
{/if}

{#if keepRunning?.supported && show('startup-keep-running')}
  {@const k = keepRunning}
  <div class="card">
    <div class="row" id="startup-keep-running">
      <div class="text">
        <label class="label" for="startup-keep-running-switch">Keep Veyra running when its last window closes</label>
        <span class="hint">
          Off: closing the last tab or window quits Veyra. On: Veyra stays in the Dock without a window, as Mac apps
          usually do; click its icon to open a new window, and quit with Cmd+Q.
        </span>
      </div>
      <Switch id="startup-keep-running-switch" checked={k.enabled} onchange={(e) => setKeepRunning(e.currentTarget)} />
    </div>
  </div>
{/if}
