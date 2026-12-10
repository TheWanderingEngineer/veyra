<script lang="ts">
  // The Pomodoro page's settings (WRK-006), a lazy chunk: a sheet from the window's end edge with the lengths,
  // auto-start, mood and sounds. Every change applies at once (saved with the document). Esc or a press outside
  // closes it; the focus stays inside while it is open and goes back to the settings button after.
  import { onMount, tick } from 'svelte';
  import Select from '../../lib/controls/Select.svelte';
  import Slider from '../../lib/controls/Slider.svelte';
  import Switch from '../../lib/controls/Switch.svelte';
  import * as sound from './audio';
  import {
    AMBIENCE_LABEL,
    AMBIENCES,
    LIMITS,
    MAX_SOUND_BYTES,
    MOOD_LABEL,
    MOODS,
    SOUND_LABEL,
    SOUNDS,
    type CustomSound,
    type Settings,
    type SoundSlot,
  } from './model';

  interface Props {
    settings: Settings;
    custom: CustomSound | null;
    onchange: (s: Settings) => void;
    oncustom: (c: CustomSound | null, s: Settings) => void;
    onclose: () => void;
  }
  let { settings, custom, onchange, oncustom, onclose }: Props = $props();

  let sheet: HTMLElement;
  let file: HTMLInputElement;
  let fileError = $state('');
  let reading = $state(false);
  const opener = document.activeElement as HTMLElement | null;

  const set = <K extends keyof Settings>(k: K, v: Settings[K]) => onchange({ ...settings, [k]: v });
  const lengths = [
    ['focus', 'Focus'],
    ['short', 'Short break'],
    ['long', 'Long break'],
    ['every', 'Long break every'],
  ] as const;
  const slots: [SoundSlot, string][] = [
    ['start', 'Start'],
    ['break', 'Break'],
    ['end', 'Break over'],
  ];
  const soundOptions = $derived(SOUNDS.filter((s) => s !== 'custom' || custom).map((s) => ({ value: s, label: SOUND_LABEL[s] })));

  function setLength(k: (typeof lengths)[number][0], v: number) {
    if (!Number.isFinite(v)) return;
    const [lo, hi] = LIMITS[k];
    set(k, Math.min(hi, Math.max(lo, Math.round(v))));
  }

  function setSound(slot: SoundSlot, id: (typeof SOUNDS)[number]) {
    onchange({ ...settings, sounds: { ...settings.sounds, [slot]: id } });
    sound.unlock();
    void sound.play(id, custom?.b64);
  }

  async function addSound(f: File | undefined) {
    fileError = '';
    if (!f) return;
    if (f.size > MAX_SOUND_BYTES) {
      fileError = 'Choose a file up to 2 MB';
      return;
    }
    reading = true;
    try {
      const bytes = new Uint8Array(await f.arrayBuffer());
      let bin = '';
      for (let i = 0; i < bytes.length; i += 0x8000) bin += String.fromCharCode(...bytes.subarray(i, i + 0x8000));
      const b64 = btoa(bin);
      sound.unlock();
      await sound.loadCustom(b64); // Not audio the browser can play: refused here.
      const name = f.name.replace(/\.[^.]+$/, '').slice(0, 80) || 'Sound';
      oncustom({ name, type: f.type.slice(0, 60), b64 }, { ...settings, sounds: { ...settings.sounds, break: 'custom' } });
      void sound.play('custom', b64);
    } catch {
      fileError = 'That file isn’t a sound that can be played';
    } finally {
      reading = false;
      file.value = '';
    }
  }

  function removeSound() {
    const sounds = { ...settings.sounds };
    for (const s of ['start', 'break', 'end'] as const) if (sounds[s] === 'custom') sounds[s] = s === 'start' ? 'soft' : s === 'break' ? 'bell' : 'chime';
    oncustom(null, { ...settings, sounds });
  }

  function close() {
    onclose();
    opener?.focus();
  }

  function onKey(e: KeyboardEvent) {
    if (e.key === 'Escape' && !e.defaultPrevented) {
      e.preventDefault();
      close();
    } else if (e.key === 'Tab') {
      const f = [...sheet.querySelectorAll<HTMLElement>('button, input, [tabindex="0"]')].filter((x) => !x.hasAttribute('disabled') && x.offsetParent);
      const first = f[0];
      const last = f.at(-1);
      if (e.shiftKey && document.activeElement === first) {
        e.preventDefault();
        last?.focus();
      } else if (!e.shiftKey && document.activeElement === last) {
        e.preventDefault();
        first?.focus();
      }
    }
  }

  onMount(() => {
    void tick().then(() => sheet.querySelector<HTMLElement>('input')?.focus());
  });
</script>

<!-- svelte-ignore a11y_click_events_have_key_events, a11y_no_static_element_interactions -->
<div class="scrim" onclick={close}></div>
<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
<div bind:this={sheet} class="sheet" role="dialog" aria-modal="true" aria-labelledby="sheet-title" tabindex="-1" onkeydown={onKey}>
  <div class="shead">
    <h2 id="sheet-title">Timer</h2>
    <button class="close" type="button" aria-label="Close" onclick={close}>
      <svg viewBox="0 0 24 24" width="16" height="16" aria-hidden="true"><path d="M6 6l12 12M18 6 6 18" /></svg>
    </button>
  </div>

  <div class="lengths">
    {#each lengths as [k, label] (k)}
      <label>
        <span>{label}</span>
        <span class="num">
          <input
            class="field"
            type="number"
            min={LIMITS[k][0]}
            max={LIMITS[k][1]}
            value={settings[k]}
            onchange={(e) => setLength(k, e.currentTarget.valueAsNumber)}
          />
          <small>{k === 'every' ? 'sessions' : 'min'}</small>
        </span>
      </label>
    {/each}
  </div>

  <div class="rows">
    <label class="row"><span>Start breaks on their own</span><Switch checked={settings.autoBreak} onchange={(e) => set('autoBreak', e.currentTarget.checked)} /></label>
    <label class="row"><span>Start focus after a break</span><Switch checked={settings.autoFocus} onchange={(e) => set('autoFocus', e.currentTarget.checked)} /></label>
  </div>

  <h3 id="mood-heading">Mood</h3>
  <div class="moods" role="radiogroup" aria-labelledby="mood-heading">
    {#each MOODS as m (m)}
      <label class="mood" data-swatch={m} title={MOOD_LABEL[m]}>
        <input type="radio" name="mood" value={m} checked={settings.mood === m} onchange={() => set('mood', m)} aria-label={MOOD_LABEL[m]} />
        <span aria-hidden="true"></span>
      </label>
    {/each}
  </div>

  <h3>Sound</h3>
  <div class="rows">
    {#each slots as [slot, label] (slot)}
      <div class="row">
        <span id="snd-{slot}">{label}</span>
        <Select small labelledby="snd-{slot}" value={settings.sounds[slot]} options={soundOptions} onchange={(v) => setSound(slot, v)} />
      </div>
    {/each}
    <div class="row">
      <span id="vol">Volume</span>
      <Slider
        class="vol"
        value={Math.round(settings.volume * 100)}
        valuetext="{Math.round(settings.volume * 100)} %"
        label="Volume"
        oninput={(e) => sound.setVolume(e.currentTarget.valueAsNumber / 100)}
        onchange={(e) => {
          set('volume', e.currentTarget.valueAsNumber / 100);
          void sound.play(settings.sounds.break, custom?.b64);
        }}
      />
    </div>
    <div class="row">
      <span>Your sound</span>
      {#if custom}
        <span class="file">
          <span class="name" title={custom.name}>{custom.name}</span>
          <button class="link-button" type="button" onclick={removeSound}>Remove</button>
        </span>
      {:else}
        <button class="button small" type="button" disabled={reading} onclick={() => file.click()}>{reading ? 'Reading…' : 'Choose file…'}</button>
      {/if}
      <input bind:this={file} class="hidden" type="file" accept="audio/*" tabindex="-1" aria-hidden="true" onchange={(e) => addSound(e.currentTarget.files?.[0])} />
    </div>
    {#if fileError}<p class="error" role="alert">{fileError}</p>{/if}
    <label class="row"><span>Ticking during focus</span><Switch checked={settings.tick} onchange={(e) => set('tick', e.currentTarget.checked)} /></label>
    <div class="row">
      <span id="amb">Ambience</span>
      <Select small labelledby="amb" value={settings.ambience} options={AMBIENCES.map((a) => ({ value: a, label: AMBIENCE_LABEL[a] }))} onchange={(v) => set('ambience', v)} />
    </div>
  </div>
</div>

<style>
  .scrim {
    position: fixed;
    inset: 0;
    background: rgb(0 0 0 / 0.18);
    animation: fade var(--motion-standard) var(--ease-standard);
  }
  .sheet {
    /* The switches and the slider in the mood's tone. */
    --accent: var(--focus-tone);
    --accent-text: var(--tone-on);
    position: fixed;
    inset-block: 10px;
    inset-inline-end: 10px;
    width: min(360px, calc(100vw - 20px));
    overflow-y: auto;
    padding: 18px 22px 26px;
    box-sizing: border-box;
    border-radius: var(--radius-xl);
    background: var(--surface-raised);
    box-shadow:
      var(--shadow-3),
      inset 0 0 0 1px var(--border);
    animation: slide var(--motion-emphasis) var(--ease-out);
  }
  :global([dir='rtl']) .sheet {
    --from: -16px;
  }
  @keyframes slide {
    from {
      opacity: 0;
      translate: var(--from, 16px) 0;
    }
  }
  @keyframes fade {
    from {
      opacity: 0;
    }
  }
  /* The sheet's title row sits on the sheet itself (no bar behind it), aligned with the content below. */
  .shead {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-3);
    min-height: 32px;
    margin: 0 -6px 16px 0;
  }
  h2 {
    margin: 0;
    font-size: var(--text-2xl);
    font-weight: var(--weight-semibold);
    font-feature-settings: var(--font-display-features);
    letter-spacing: -0.015em;
  }
  h3 {
    margin: 20px 0 8px;
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-weight: var(--weight-semibold);
    letter-spacing: 0.08em;
    text-transform: uppercase;
  }
  svg {
    fill: none;
    stroke: currentColor;
    stroke-width: 1.8;
    stroke-linecap: round;
  }
  .close {
    display: grid;
    place-items: center;
    width: 32px;
    height: 32px;
    border: none;
    border-radius: var(--radius-md);
    background: none;
    color: var(--text-secondary);
    cursor: pointer;
  }
  .close:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .lengths {
    display: grid;
    grid-template-columns: 1fr 1fr;
    gap: 10px;
  }
  .lengths label {
    display: flex;
    flex-direction: column;
    gap: 5px;
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .num {
    display: flex;
    align-items: center;
    gap: 6px;
  }
  .num input {
    width: 76px;
    height: 32px;
    padding: 0 10px;
    font-variant-numeric: tabular-nums;
  }
  .num small {
    color: var(--text-tertiary);
    font-size: var(--text-xs);
  }
  .rows {
    display: flex;
    flex-direction: column;
    margin-top: 12px;
  }
  .row {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 12px;
    min-height: 38px;
    font-size: var(--text-md);
  }
  .row + .row {
    border-top: 1px solid var(--border);
  }
  .row :global(.vol) {
    width: 150px;
  }
  .file {
    display: flex;
    align-items: center;
    gap: 10px;
    min-width: 0;
  }
  .name {
    overflow: hidden;
    max-width: 130px;
    color: var(--text-secondary);
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .hidden {
    display: none;
  }
  .error {
    margin: 0 0 6px;
    color: var(--danger);
    font-size: var(--text-sm);
  }
  .moods {
    display: flex;
    gap: 10px;
  }
  .mood {
    position: relative;
    cursor: pointer;
  }
  .mood input {
    position: absolute;
    opacity: 0;
    inset: 0;
    margin: 0;
    cursor: pointer;
  }
  .mood span {
    display: block;
    width: 30px;
    height: 30px;
    border-radius: 50%;
    background: linear-gradient(135deg, var(--a) 50%, var(--b) 50%);
    box-shadow: inset 0 0 0 1px rgb(0 0 0 / 0.08);
    transition: scale var(--motion-standard) var(--ease-spring);
  }
  .mood:hover span {
    scale: 1.08;
  }
  .mood input:checked + span {
    box-shadow:
      0 0 0 2px var(--surface-raised),
      0 0 0 4px var(--a);
  }
  .mood input:focus-visible + span {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 5px;
  }
  [data-swatch='ember'] {
    --a: light-dark(#d4533a, #ff8f70);
    --b: light-dark(#2b8a75, #7fd6bf);
  }
  [data-swatch='forest'] {
    --a: light-dark(#2e7d4f, #7fcf98);
    --b: light-dark(#8a6a24, #e2c37f);
  }
  [data-swatch='ocean'] {
    --a: light-dark(#1f6fb8, #7db8f2);
    --b: light-dark(#23807f, #7fd8d2);
  }
  [data-swatch='dusk'] {
    --a: light-dark(#6f45c9, #b89bff);
    --b: light-dark(#b2477f, #f2a0c8);
  }
  [data-swatch='sand'] {
    --a: light-dark(#9c5c22, #e9b07a);
    --b: light-dark(#55707f, #a9c3d1);
  }
  @media (prefers-reduced-motion: reduce) {
    .sheet,
    .scrim {
      animation: none;
    }
    .mood span {
      transition: none;
    }
  }
</style>
