<script lang="ts">
  // Confirmation dialogs of the Privacy section: clear browsing history (time range) and clear cookies / cache /
  // saved passwords (passwords.clearAll, unchecked by default). Clearing history (any range), cookies or cache also
  // removes Chromium's hidden lists of visited sites at the next start (PRIV-022); "Cookies" also clears site data
  // (storage), now and at the next start; History also clears Chromium's site visit scores. The hints say so.
  // Loaded on first use, with its styles (./dialog.css).
  import { onMount } from 'svelte';
  import Checkbox from '../../lib/controls/Checkbox.svelte';
  import Radio from '../../lib/controls/Radio.svelte';
  import './dialog.css';
  import { api } from './api';
  import { parseCleared } from './passwordsModel';

  interface Props {
    kind: 'history' | 'data';
    /** Called once when the dialog closes; |message| is set if something ran. */
    onclose: (message: string | null, error: boolean) => void;
  }
  let { kind, onclose }: Props = $props();

  const RANGES: { id: string; label: string; ms: number | null }[] = [
    { id: 'hour', label: 'Last hour', ms: 3_600_000 },
    { id: 'day', label: 'Last 24 hours', ms: 86_400_000 },
    { id: 'week', label: 'Last 7 days', ms: 7 * 86_400_000 },
    { id: 'month', label: 'Last 4 weeks', ms: 28 * 86_400_000 },
    { id: 'all', label: 'All time', ms: null },
  ];

  let dialog: HTMLDialogElement;
  let range = $state('hour');
  let cookies = $state(true);
  let cache = $state(true);
  /** Off by default: saved passwords are rarely what people mean to clear (HIS-003). */
  let savedPasswords = $state(false);
  let result: { message: string; error: boolean } | null = null;

  onMount(() => {
    dialog.returnValue = '';
    dialog.showModal();
  });

  const failed = (e: unknown) => `Failed: ${e instanceof Error ? e.message : String(e)}`;

  async function run(): Promise<void> {
    if (kind === 'data') return runData();
    try {
      const ms = RANGES.find((r) => r.id === range)?.ms;
      const now = Date.now();
      if (ms === null) await api.clearHistory();
      else if (ms !== undefined) await api.deleteHistoryRange(Math.max(0, now - ms), now);
      result = { message: 'Browsing history deleted', error: false };
    } catch (e) {
      result = { message: failed(e), error: true };
    }
  }

  /** Cookies / cache and saved passwords are separate commands: each part reports its own result. */
  async function runData(): Promise<void> {
    const parts: string[] = [];
    let error = false;
    if (cookies || cache) {
      try {
        await api.clearBrowsingData({ cookies, cache });
        parts.push(cookies && cache ? 'Cookies, site data and cache cleared' : cookies ? 'Cookies and site data cleared' : 'Cache cleared');
      } catch (e) {
        parts.push(failed(e));
        error = true;
      }
    }
    if (savedPasswords) {
      try {
        const n = parseCleared(await api.clearPasswords());
        parts.push(n === 1 ? '1 saved password deleted' : `${n} saved passwords deleted`);
      } catch (e) {
        parts.push(failed(e));
        error = true;
      }
    }
    result = { message: parts.join('. '), error };
  }

  // The submit event is synchronous (the close event can lag in a background tab), so the action starts here.
  let running: Promise<void> | null = null;
  function onSubmit(e: SubmitEvent): void {
    if ((e.submitter as HTMLButtonElement | null)?.value === 'ok') running = run();
  }

  function onClose(): void {
    void (running ?? Promise.resolve()).then(() => onclose(result?.message ?? null, result?.error ?? false));
  }
</script>

<!-- Native modal: traps focus, Escape cancels; the submit button's value becomes returnValue. -->
<dialog class="st-dialog" bind:this={dialog} aria-labelledby="dialog-title" onclose={onClose}>
  <form method="dialog" onsubmit={onSubmit}>
    <!-- Initial focus on the heading: an Enter that opened the dialog must not also press a button in it. -->
    <!-- svelte-ignore a11y_autofocus -->
    <h2 id="dialog-title" tabindex="-1" autofocus>{kind === 'history' ? 'Clear browsing history' : 'Clear browsing data'}</h2>
    {#if kind === 'history'}
      <fieldset>
        <legend>Time range</legend>
        {#each RANGES as r (r.id)}
          <label class="radio"><Radio name="range" checked={range === r.id} onchange={() => (range = r.id)} /> {r.label}</label>
        {/each}
      </fieldset>
      <p class="hint">Cookies and cache stay. Site visit scores are cleared now; some hidden lists of visited sites are removed the next time Veyra starts. Both in full, whatever the range.</p>
    {:else}
      <fieldset>
        <legend>Clear, for all time</legend>
        <label class="radio"><Checkbox checked={cookies} onchange={(e) => (cookies = e.currentTarget.checked)} /> Cookies</label>
        <label class="radio"><Checkbox checked={cache} onchange={(e) => (cache = e.currentTarget.checked)} /> Cached images and files</label>
        <label class="radio"><Checkbox checked={savedPasswords} onchange={(e) => (savedPasswords = e.currentTarget.checked)} /> Passwords</label>
      </fieldset>
      <p class="hint">
        {cookies
          ? '"Cookies" also clears site data (local storage, databases, service workers): now for the sites Veyra finds, the rest the next time Veyra starts. '
          : ''}{cookies || cache ? 'Some hidden lists of visited sites are removed the next time Veyra starts. ' : ''}{savedPasswords
          ? 'Every saved password is deleted from this profile; the sites you never save passwords for stay. '
          : ''}Private windows are not affected.
      </p>
    {/if}
    <div class="actions">
      <button class="button" value="">Cancel</button>
      <button class="button danger" value="ok" disabled={kind === 'data' && !cookies && !cache && !savedPasswords}>Clear</button>
    </div>
  </form>
</dialog>
