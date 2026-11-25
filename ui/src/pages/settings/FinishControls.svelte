<script lang="ts">
  // Settings > Appearance > Finish > adjustments of the selected finish (THM-013): one slider per parameter (the
  // integer prefs appearance.<finish>.<param>, 0..100, labelled in finishes.ts) and Reset to defaults. Dragging
  // restyles this page and the previews at once (holdFinishParams, onLive); the value is stored shortly after
  // (and on release), and the browser then applies it to every other window and page.
  // Plain inputs on purpose: the shared controls (src/lib/controls/) replace them.
  import { prefs } from './prefs.svelte';
  import { holdFinishParams, type FinishName, type FinishParams } from '../../lib/theme';
  import { FINISH_INFO, paramPrefix, paramPrefs } from './finishes';

  let { finish, onLive }: { finish: FinishName; onLive: (params: FinishParams | null) => void } = $props();

  const WRITE_DELAY = 120; // ms after the last move of a slider

  const prefix = $derived(paramPrefix(finish));
  const list = $derived(paramPrefs(prefs.all, finish));
  const stored = $derived(Object.fromEntries(list.map((p) => [p.key.slice(prefix.length), Number(p.value)])) as FinishParams);
  let live = $state<FinishParams | null>(null);
  const values = $derived(live ?? stored);
  const atDefaults = $derived(list.every((p) => p.value === p.default));
  const editable = $derived(list.length > 0 && list.every((p) => p.editable));

  // Writes not sent yet, by pref key (a switch to another finish still stores the old finish's last value).
  const pending = new Map<string, { value: number; timer: ReturnType<typeof setTimeout> }>();
  let writing = 0;

  function show(next: FinishParams | null): void {
    live = next;
    holdFinishParams(next);
    onLive(next);
  }

  /** Back to the stored values once nothing is pending (the page shows exactly what is stored). */
  function settle(): void {
    if (pending.size || writing) return;
    show(null);
    prefs.applyFinish();
  }

  async function write(key: string): Promise<void> {
    const p = pending.get(key);
    if (!p) return;
    clearTimeout(p.timer);
    pending.delete(key);
    writing++;
    try {
      await prefs.set(key, p.value);
    } finally {
      writing--;
      settle();
    }
  }

  function move(name: string, value: number): void {
    show({ ...values, [name]: value });
    const key = prefix + name;
    clearTimeout(pending.get(key)?.timer);
    pending.set(key, { value, timer: setTimeout(() => void write(key), WRITE_DELAY) });
  }

  async function reset(): Promise<void> {
    // Unsent moves are dropped; every key is reset (the browser handles the requests in order, so a write still on
    // its way cannot land after its reset; resetting a default sends nothing).
    for (const p of pending.values()) clearTimeout(p.timer);
    pending.clear();
    show(null);
    await Promise.all(list.map((p) => prefs.reset(p.key)));
    prefs.applyFinish();
  }

  // Another finish chosen: send what is pending and show its stored values.
  $effect(() => {
    void finish;
    return () => {
      for (const [key] of pending) void write(key);
      if (live) show(null);
    };
  });
</script>

{#if list.length}
  <div class="adjust" id="finish-adjust" role="group" aria-labelledby="finish-adjust-label">
    <div class="adjust-head">
      <span class="label" id="finish-adjust-label">Adjust {FINISH_INFO[finish].label}</span>
      <button type="button" class="button" disabled={atDefaults && !live} onclick={() => void reset()}>Reset to defaults</button>
    </div>
    {#each list as p (p.key)}
      {@const name = p.key.slice(prefix.length)}
      {@const info = FINISH_INFO[finish].params[name]}
      {@const id = `fx-${finish}-${name}`}
      <div class="param">
        <label for={id}>{info?.label ?? name}</label>
        <span class="end" aria-hidden="true">{info?.low ?? ''}</span>
        <input
          {id}
          type="range"
          min="0"
          max="100"
          step="1"
          value={values[name] ?? Number(p.value)}
          disabled={!editable}
          aria-valuetext={`${values[name] ?? p.value} of 100${info ? `, ${info.low} to ${info.high}` : ''}`}
          oninput={(e) => move(name, e.currentTarget.valueAsNumber)}
          onchange={() => void write(p.key)}
        />
        <span class="end" aria-hidden="true">{info?.high ?? ''}</span>
        <output for={id}>{values[name] ?? p.value}</output>
      </div>
    {/each}
  </div>
{/if}

<style>
  .adjust {
    display: grid;
    gap: var(--space-2);
    margin-top: var(--space-3);
    padding: var(--space-3) var(--space-4) var(--space-4);
    border-radius: var(--st-radius-inner, var(--radius-lg));
    background: var(--st-inset);
  }
  .adjust-head {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-3);
    margin-bottom: var(--space-1);
  }
  .param {
    display: grid;
    grid-template-columns: 6.5em 5.5em minmax(80px, 1fr) 5.5em 2.5em;
    align-items: center;
    gap: var(--space-2);
    min-height: 28px;
  }
  .param label {
    font-weight: var(--weight-medium);
  }
  .end {
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .end:first-of-type {
    text-align: right;
  }
  input {
    width: 100%;
    margin: 0;
    accent-color: var(--accent);
  }
  output {
    color: var(--text-secondary);
    font-variant-numeric: tabular-nums;
    text-align: right;
  }
  @media (max-width: 560px) {
    .param {
      grid-template-columns: 6em minmax(80px, 1fr) 2.5em;
    }
    .end {
      display: none;
    }
  }
</style>
