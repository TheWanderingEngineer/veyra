<script lang="ts">
  // The options of one YouTube source (AMB-006), in the mini-player (small) and in the settings: its name, how it
  // loops (whole video, a section A-B, or once), where it starts, its speed and its fades. Every change is saved at
  // once (ambient.updateYoutube) and applies to the playing source right away. Contract: docs/bridge/ambient.md.
  import Checkbox from '../../lib/controls/Checkbox.svelte';
  import Select from '../../lib/controls/Select.svelte';
  import type { YtLoop, YtOptions, YtSource } from './model';
  import { errorText, FADES, formatTime, parseTime, SPEEDS } from './youtube';

  interface Props {
    source: YtSource;
    call: (cmd: string, args: Record<string, unknown>) => Promise<unknown>;
    onerror: (message: string) => void;
    /** Where the source is now, while it plays ("Now" buttons of the section). */
    position?: (() => number) | null;
    /** Compact, for the sidebar. */
    small?: boolean;
  }
  let { source, call, onerror, position = null, small = false }: Props = $props();

  const uid = $props.id();
  const o = $derived(source.options);

  async function save(patch: { name?: string; options?: Partial<YtOptions> }): Promise<boolean> {
    try {
      await call('ambient.updateYoutube', { id: Number(source.id), ...patch });
      onerror('');
      return true;
    } catch (e) {
      onerror(errorText(e));
      return false;
    }
  }

  // A time field shows what is stored again when what was typed is not a time.
  const shown = (key: 'start' | 'a' | 'b') => (key === 'b' && o.b <= 0 ? '' : formatTime(o[key]));
  function setTime(key: 'start' | 'a' | 'b', input: HTMLInputElement): void {
    const v = parseTime(input.value);
    input.setAttribute('aria-invalid', String(v === null));
    if (v === null) return;
    // What is stored may differ from what was typed (clamped to the video): show that.
    void (v !== o[key] ? save({ options: { [key]: v } }) : Promise.resolve(true)).then(() => (input.value = shown(key)));
  }
  function setName(input: HTMLInputElement): void {
    const name = input.value.trim();
    if (name && name !== source.name) void save({ name }).then(() => (input.value = source.name));
    else input.value = source.name;
  }
  const now = (key: 'a' | 'b') => position && save({ options: { [key]: Math.round(position() * 10) / 10 } });

  const LOOPS: { value: YtLoop; label: string }[] = [
    { value: 'all', label: 'Whole video' },
    { value: 'section', label: 'A section' },
    { value: 'off', label: 'Off (plays once)' },
  ];
  const speeds = $derived(
    [...new Set([...SPEEDS, o.speed])].sort((a, b) => a - b).map((v) => ({ value: v, label: v === 1 ? 'Normal' : `${v}×` })),
  );
  const fades = (current: number) =>
    [...new Set([...FADES, current])].sort((a, b) => a - b).map((ms) => ({ value: ms, label: ms === 0 ? 'Off' : `${ms / 1000} s` }));
  const live = $derived(source.duration <= 0);
</script>

<div class="yo" class:small>
  <label for="{uid}-n">Name</label>
  <input id="{uid}-n" class="field" value={source.name} maxlength="60" onchange={(e) => setName(e.currentTarget)} />

  <span id="{uid}-l">Loop</span>
  <Select {small} labelledby="{uid}-l" value={o.loop} options={LOOPS} disabled={live} onchange={(loop) => save({ options: { loop } })} />

  {#if o.loop === 'section'}
    <span id="{uid}-s">Section</span>
    <div class="pair" role="group" aria-labelledby="{uid}-s">
      <input class="field time" value={shown('a')} aria-label="Section start" placeholder="0:00" onchange={(e) => setTime('a', e.currentTarget)} />
      {#if position}<button type="button" class="now" title="Start the section at the current position" onclick={() => now('a')}>Now</button>{/if}
      <span class="dash" aria-hidden="true">–</span>
      <input class="field time" value={shown('b')} aria-label="Section end" placeholder="end" onchange={(e) => setTime('b', e.currentTarget)} />
      {#if position}<button type="button" class="now" title="End the section at the current position" onclick={() => now('b')}>Now</button>{/if}
    </div>
  {/if}

  <label for="{uid}-t">Start at</label>
  <input id="{uid}-t" class="field time" value={shown('start')} placeholder="0:00" onchange={(e) => setTime('start', e.currentTarget)} />

  <span id="{uid}-v">Speed</span>
  <Select {small} labelledby="{uid}-v" value={o.speed} options={speeds} onchange={(speed) => save({ options: { speed } })} />

  <span id="{uid}-fi">Fade in</span>
  <Select {small} labelledby="{uid}-fi" value={o.fadeInMs} options={fades(o.fadeInMs)} onchange={(fadeInMs) => save({ options: { fadeInMs } })} />

  <span id="{uid}-fo">Fade out</span>
  <Select {small} labelledby="{uid}-fo" value={o.fadeOutMs} options={fades(o.fadeOutMs)} onchange={(fadeOutMs) => save({ options: { fadeOutMs } })} />

  <label class="check">
    <Checkbox checked={o.fadeLoop} onchange={(e) => save({ options: { fadeLoop: e.currentTarget.checked } })} />
    <span>Fade around the loop point</span>
  </label>
</div>

<style>
  /* A two-column form: label, control. */
  .yo {
    display: grid;
    grid-template-columns: max-content minmax(0, 1fr);
    align-items: center;
    gap: var(--space-2) var(--space-3);
    color: var(--text-secondary);
  }
  .yo.small {
    gap: 6px var(--space-2);
    font-size: var(--text-xs);
  }
  .yo > :global(.vc-select),
  .yo > .field {
    justify-self: start;
    min-width: 0;
    max-width: 100%;
  }
  .field {
    height: var(--control-h);
    width: 220px;
    max-width: 100%;
    padding: 0 var(--space-3);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    outline: none;
    background: var(--surface);
    color: var(--text-primary);
    transition: box-shadow var(--motion-micro) var(--ease-standard);
  }
  .field:focus-visible {
    border-color: var(--focus-ring);
    box-shadow: 0 0 0 3px color-mix(in oklab, var(--focus-ring) 24%, transparent);
  }
  .small .field {
    height: 26px;
    width: 100%;
    padding: 0 var(--space-2);
    font-size: var(--text-xs);
  }
  .field.time,
  .small .field.time {
    width: 64px;
    font-variant-numeric: tabular-nums;
  }
  .field:global([aria-invalid='true']) {
    border-color: var(--warning);
  }
  .pair {
    display: flex;
    align-items: center;
    flex-wrap: wrap;
    gap: 4px;
    min-width: 0;
  }
  .dash {
    color: var(--text-secondary);
  }
  /* In the sidebar: start and end below each other, each with its "Now". */
  .small .pair {
    display: grid;
    grid-template-columns: max-content max-content;
    justify-content: start;
  }
  .small .dash {
    display: none;
  }
  .now {
    padding: 2px 4px;
    border: 0;
    border-radius: var(--radius-sm);
    background: none;
    color: var(--accent);
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
  }
  .now:hover {
    text-decoration: underline;
  }
  .check {
    display: flex;
    grid-column: 1 / -1;
    align-items: center;
    gap: var(--space-2);
    color: var(--text-primary);
    cursor: pointer;
  }
</style>
