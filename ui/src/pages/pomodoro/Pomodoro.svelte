<script lang="ts">
  // veyra://pomodoro/?id=<doc> (WRK-006): a focus timer kept in one workspace document (docs/bridge/workspace.md).
  // The time left is always computed from wall-clock timestamps (model.ts); while it runs the browser holds an
  // alarm for its end (workspace.alarm: it rings on time in a hidden tab or a background window, and keeps the tab
  // awake) and sends a tick every second (the tab title counts down although Chromium throttles hidden pages).
  import { onMount } from 'svelte';
  import {
    autosaver,
    docIdFromUrl,
    isRestorable,
    workspace,
    type Doc,
  } from '../../lib/workspace';
  import { iconDataUrl, setFavicon } from '../../lib/workspaceFavicon';
  import {
    advance,
    applyAction,
    choose,
    defaultData,
    dayStrip,
    fmt,
    isDue,
    liveSession,
    parseData,
    PHASE_LABEL,
    PHASES,
    progress,
    remaining,
    reset,
    ringSlot,
    titleFor,
    todaySessions,
    toggle,
    totals,
    type PomoData,
    type Phase,
    type Settings,
    type CustomSound,
    cleanTask,
  } from './model';
  import type TimelineType from './Timeline.svelte';
  import type SettingsSheetType from './SettingsSheet.svelte';

  // Today's strip is a lazy chunk (the page's JS budget), fetched at once beside the document: a placeholder of the
  // same height holds its place for the few milliseconds it may take, so nothing moves.
  let Timeline = $state.raw<typeof TimelineType | null>(null);
  void import('./Timeline.svelte').then((m) => (Timeline = m.default));

  const id = docIdFromUrl();
  // From the browser (the Quick Wheel), when this timer was not open: "&run=<action>&at=<ms>", applied once after
  // loading (only if fresh, so a restored or reloaded address never repeats it) and taken out of the address.
  const query = new URLSearchParams(location.search);
  let queued = query.get('run') && Math.abs(Date.now() - Number(query.get('at'))) < 30_000 ? query.get('run') : null;
  if (query.has('run') && id) history.replaceState(null, '', `?id=${id}`);
  const root = document.documentElement;
  const reduced = matchMedia('(prefers-reduced-motion: reduce)');

  let status = $state<'loading' | 'ready' | 'missing' | 'deleted'>('loading');
  let data = $state.raw<PomoData>(defaultData());
  let docTitle = $state('Pomodoro');
  let now = $state(Date.now());
  let ringing = $state(false);
  let soundBlocked = $state(false);
  let settingsOpen = $state(false);
  let Sheet = $state.raw<typeof SettingsSheetType | null>(null);
  let titleField: HTMLInputElement | undefined = $state();
  let saver: ReturnType<typeof autosaver> | null = null;
  let armed = -1;
  let localTimer: ReturnType<typeof setTimeout> | undefined;
  let lastSecond = -1;
  let rang = 0;
  // The sounds are a lazy chunk (the page's JS budget): loaded at the first press or when a timer runs.
  let snd: typeof import('./audio') | null = null;
  let sndLoad: Promise<typeof import('./audio')> | null = null;
  const audio = () => (sndLoad ??= import('./audio').then((m) => (snd = m)));

  const left = $derived(remaining(data, now));
  const done = $derived(progress(data, now));
  const run = $derived(data.run);
  const today = $derived(todaySessions(data.log, now));
  const sums = $derived(totals(today));
  const strip = $derived(dayStrip(today, now, liveSession(data, now)));
  const R = 104;
  const C = 2 * Math.PI * R;
  // A minute dial outside the ring: 60 marks, every fifth longer; the elapsed ones take the phase's tone.
  const TICKS = Array.from({ length: 60 }, (_, i) => {
    const a = (i / 60) * 2 * Math.PI - Math.PI / 2;
    const r0 = i % 5 === 0 ? 113 : 114.5;
    const r1 = 118;
    const p = (r: number) => [120 + r * Math.cos(a), 120 + r * Math.sin(a)].map((v) => Math.round(v * 100) / 100);
    return [...p(r0), ...p(r1)] as [number, number, number, number];
  });
  const knob = $derived.by(() => {
    const a = done * 2 * Math.PI - Math.PI / 2;
    return { x: 120 + R * Math.cos(a), y: 120 + R * Math.sin(a) };
  });
  const mainLabel = $derived(run.state === 'running' ? 'Pause' : run.state === 'paused' ? 'Resume' : 'Start');
  const dots = $derived(Array.from({ length: data.settings.every }, (_, i) => i < run.cycle % data.settings.every || (run.cycle > 0 && run.cycle % data.settings.every === 0 && run.phase === 'long')));

  // ---- Loading, saving, other tabs.
  function adopt(doc: Doc) {
    docTitle = doc.title;
    let d = parseData(doc.data);
    // Phases that ended while the page was closed: moved on without a sound (several, if it was long ago).
    const t = Date.now();
    let moved = false;
    for (let i = 0; i < 64 && isDue(d, t); i++) {
      d = advance(d, t, true);
      moved = true;
    }
    data = d;
    if (moved) saver?.schedule({ data: d as unknown as Record<string, unknown> });
    sync();
  }

  async function load() {
    if (!id) {
      status = 'missing';
      return;
    }
    try {
      const doc = await workspace.get(id);
      saver = autosaver(id, doc.rev, (current) => {
        saver?.reset(current.rev);
        adopt(current);
      });
      adopt(doc);
      status = 'ready';
      if (queued) control(queued);
    } catch (e) {
      status = isRestorable(e) ? 'deleted' : 'missing';
    }
  }

  async function reload() {
    try {
      const doc = await workspace.get(id);
      if (saver?.dirty) return; // Our own change is on its way; its save will meet the new rev (409) and adopt.
      if (saver && doc.rev < saver.rev) return; // Older than what this page saved meanwhile.
      saver?.reset(doc.rev);
      adopt(doc);
    } catch (e) {
      if (isRestorable(e)) status = 'deleted';
    }
  }

  function commit(next: PomoData) {
    data = next;
    saver?.schedule({ data: next as unknown as Record<string, unknown> });
    sync();
  }

  // ---- The browser side: alarm, ambience, title, icon.
  function sync() {
    now = Date.now();
    const r = data.run;
    const end = r.state === 'running' ? r.endMs : 0;
    if (end !== armed) {
      armed = end;
      workspace.alarm(end, end > 0).catch(() => {});
    }
    clearTimeout(localTimer);
    // In the page too (the dev mock; and a visible page needs no round trip).
    if (end) localTimer = setTimeout(() => due(), Math.max(0, end - Date.now()) + 5);
    applySound();
    root.dataset.mood = data.settings.mood;
    root.dataset.phase = r.phase;
    root.dataset.pomoState = r.state;
    root.dataset.pomoPhase = r.phase;
    paint();
  }

  function applySound() {
    const r = data.run;
    if (!snd) {
      if (r.state === 'running') void audio().then(applySound);
      return;
    }
    snd.setVolume(data.settings.volume);
    snd.ambience(r.state === 'running' && r.phase === 'focus' && !snd.blocked() ? data.settings.ambience : 'off');
  }

  let lastIcon = '';
  function paint() {
    document.title = titleFor(data, now, docTitle);
    const step = data.run.state === 'idle' ? -1 : Math.round(done * 48);
    const key = `${data.run.state}:${data.run.phase}:${step}:${data.settings.mood}:${root.dataset.theme}`;
    if (key === lastIcon) return;
    lastIcon = key;
    const color = getComputedStyle(root).getPropertyValue(data.run.phase === 'focus' ? '--focus-tone' : '--break-tone').trim() || '#d4533a';
    if (data.run.state === 'idle') {
      setFavicon(iconDataUrl('pomodoro', color));
      return;
    }
    setFavicon(
      iconDataUrl('pomodoro', 'rgba(0,0,0,0)', (ctx, size) => {
        const c = size / 2;
        ctx.lineCap = 'round';
        ctx.lineWidth = 4.5;
        ctx.strokeStyle = color;
        ctx.globalAlpha = 0.28;
        ctx.beginPath();
        ctx.arc(c, c, 12, 0, Math.PI * 2);
        ctx.stroke();
        ctx.globalAlpha = 1;
        ctx.beginPath();
        ctx.arc(c, c, 12, -Math.PI / 2, -Math.PI / 2 + Math.max(0.05, done) * Math.PI * 2);
        ctx.stroke();
        ctx.fillStyle = color;
        if (data.run.state === 'paused') {
          ctx.fillRect(c - 4.5, c - 5, 3, 10);
          ctx.fillRect(c + 1.5, c - 5, 3, 10);
        } else {
          ctx.beginPath();
          ctx.arc(c, c, 3.5, 0, Math.PI * 2);
          ctx.fill();
        }
      }),
    );
  }

  function frame() {
    now = Date.now();
    const second = Math.ceil(left / 1000);
    if (second !== lastSecond) {
      lastSecond = second;
      if (data.run.state === 'running' && data.run.phase === 'focus' && data.settings.tick) snd?.tick();
      paint();
    }
    if (isDue(data, now)) due();
  }

  // ---- The end of a phase.
  function due(grace = 0) {
    const t = Date.now();
    if (!isDue(data, t, grace)) return;
    const ended = data.run.phase;
    const late = t - data.run.endMs;
    commit(advance(data, t, true));
    // A ring that comes more than a minute late (the computer slept) only moves on, quietly.
    if (late < 60_000) ring(ended);
  }

  function ring(ended: Phase) {
    rang++;
    root.dataset.rang = String(rang);
    root.dataset.rangAt = String(Date.now());
    const id = data.settings.sounds[ringSlot(ended)];
    const b64 = data.custom?.b64;
    void audio().then((m) => m.play(id, b64));
    if (!reduced.matches) {
      ringing = false;
      requestAnimationFrame(() => (ringing = true));
      setTimeout(() => (ringing = false), 2600);
    }
  }

  // ---- Actions.
  function main() {
    const wasIdle = data.run.state === 'idle';
    commit(toggle(data, Date.now()));
    const first = wasIdle && data.run.phase === 'focus' ? data.settings.sounds.start : null;
    const b64 = data.custom?.b64;
    void audio().then((m) => {
      m.unlock();
      if (first) void m.play(first, b64);
      applySound();
    });
    soundBlocked = false;
  }
  const skip = () => commit(advance(data, Date.now(), false));
  // An action from the browser (workspace.control, docs/bridge/workspace.md): Start / Pause like the main button
  // (its start sound), the others through applyAction; before the document is here, kept for after loading.
  function control(action: unknown) {
    if (typeof action !== 'string') return;
    if (status !== 'ready') {
      queued = action;
      return;
    }
    queued = null;
    const running = data.run.state === 'running';
    if (action === 'toggle' || (action === 'start' && !running) || (action === 'pause' && running)) return main();
    const next = applyAction(data, action, Date.now());
    if (next !== data) commit(next);
  }
  const restart = () => commit(reset(data, Date.now()));
  const pickPhase = (p: Phase) => p !== data.run.phase && commit(choose(data, p, Date.now()));
  const setTask = (task: string) => commit({ ...data, run: { ...data.run, task: cleanTask(task) } });
  const setSettings = (s: Settings) => commit({ ...data, settings: s });
  const setCustom = (custom: CustomSound | null, s: Settings) => commit({ ...data, custom, settings: s });

  function rename(value: string) {
    const t = value.trim();
    if (!t || t === docTitle) {
      if (titleField) titleField.value = docTitle;
      return;
    }
    docTitle = t.slice(0, 120);
    saver?.schedule({ title: docTitle });
    paint();
  }

  async function openSettings() {
    Sheet ??= (await import('./SettingsSheet.svelte')).default;
    settingsOpen = true;
  }

  async function newTimer() {
    const m = await workspace.create('pomodoro');
    location.replace(`?id=${m.id}`);
  }
  async function restore() {
    await workspace.restore(id);
    status = 'loading';
    await load();
  }

  function onKey(e: KeyboardEvent) {
    if (status !== 'ready' || settingsOpen || e.ctrlKey || e.metaKey || e.altKey || e.isComposing) return;
    const t = e.target as HTMLElement;
    if (t.closest('input, textarea, select, [contenteditable], [role="radiogroup"]')) return;
    const k = e.key.toLowerCase();
    if (k === ' ' && !t.closest('button')) {
      e.preventDefault();
      main();
    } else if (k === 's' && run.state !== 'idle') skip();
    else if (k === 'r') restart();
    else if (k === '1' || k === '2' || k === '3') pickPhase(PHASES[Number(k) - 1]!);
    else return;
    e.preventDefault();
  }

  onMount(() => {
    workspace.subscribe((e) => {
      if (e.event === 'workspace.alarm') due(20);
      else if (e.event === 'workspace.tick') frame();
      else if (e.event === 'workspace.changed' && e.data.id === id) void reload();
      else if (e.event === 'workspace.control') control(e.data.action);
    });
    const timer = setInterval(frame, 250);
    const onPress = () => {
      soundBlocked = false;
      if (snd) {
        snd.unlock();
        applySound();
      }
    };
    addEventListener('pointerdown', onPress, true);
    addEventListener('keydown', onPress, true);
    // The theme or palette changes the tones: redraw the tab icon.
    const redraw = () => ((lastIcon = ''), setTimeout(paint, 50));
    addEventListener('veyra:settings', redraw);
    matchMedia('(prefers-color-scheme: dark)').addEventListener('change', redraw);
    // Opened with a timer running (reload, restart): no press yet, so the browser may hold the sound back.
    void load().then(async () => {
      if (data.run.state !== 'running') return;
      const m = await audio();
      m.setVolume(data.settings.volume);
      await new Promise((r) => setTimeout(r, 400));
      const s = data.settings.sounds;
      soundBlocked = m.blocked() && [s.break, s.end].some((x) => x !== 'none');
    });
    return () => clearInterval(timer);
  });
</script>

<svelte:window onkeydown={onKey} />

{#if status === 'ready'}
  <main class:ringing class:running={run.state === 'running'}>
    <div class="top">
      <input
        bind:this={titleField}
        class="doc-title"
        value={docTitle}
        maxlength="120"
        spellcheck="false"
        aria-label="Timer name"
        onchange={(e) => rename(e.currentTarget.value)}
        onkeydown={(e) => {
          if (e.key === 'Enter') e.currentTarget.blur();
          else if (e.key === 'Escape') {
            e.currentTarget.value = docTitle;
            e.currentTarget.blur();
          }
        }}
      />
      <button class="icon-button" type="button" title="Timer settings" aria-label="Timer settings" aria-haspopup="dialog" onclick={openSettings}>
        <svg viewBox="0 0 24 24" width="18" height="18" aria-hidden="true">
          <path d="M4 7h9M17 7h3M4 17h3M11 17h9" /><circle cx="15" cy="7" r="2" /><circle cx="9" cy="17" r="2" />
        </svg>
      </button>
    </div>

    <div class="phases" role="radiogroup" aria-label="Phase">
      {#each PHASES as p, i (p)}
        <button
          type="button"
          role="radio"
          aria-checked={run.phase === p}
          aria-keyshortcuts={String(i + 1)}
          tabindex={run.phase === p ? 0 : -1}
          onclick={() => pickPhase(p)}
          onkeydown={(e) => {
            const d = e.key === 'ArrowRight' || e.key === 'ArrowDown' ? 1 : e.key === 'ArrowLeft' || e.key === 'ArrowUp' ? -1 : 0;
            if (!d) return;
            e.preventDefault();
            const rtl = getComputedStyle(e.currentTarget).direction === 'rtl' && e.key.startsWith('Arrow') && !e.key.endsWith('Down') && !e.key.endsWith('Up');
            const next = PHASES[(i + (rtl ? -d : d) + 3) % 3]!;
            pickPhase(next);
            (e.currentTarget.parentElement?.children[PHASES.indexOf(next)] as HTMLElement | undefined)?.focus();
          }}>{PHASE_LABEL[p]}</button
        >
      {/each}
    </div>

    <section class="dial" aria-label="Timer">
      <svg class="ring" viewBox="0 0 240 240" aria-hidden="true">
        {#each TICKS as t, i (i)}<line class="tick" class:major={i % 5 === 0} class:lit={run.state !== 'idle' && i / 60 < done} x1={t[0]} y1={t[1]} x2={t[2]} y2={t[3]} />{/each}
        <circle class="track" cx="120" cy="120" r={R} />
        <circle class="arc" cx="120" cy="120" r={R} stroke-dasharray={C} stroke-dashoffset={C * (1 - done)} transform="rotate(-90 120 120)" />
        {#if run.state !== 'idle'}<circle class="knob" cx={knob.x} cy={knob.y} r="7" />{/if}
      </svg>
      <div class="readout">
        <span class="phase-name">{run.state === 'paused' ? 'Paused' : PHASE_LABEL[run.phase]}</span>
        <span class="time" data-pomo-time role="timer" aria-live="off" aria-label="{fmt(left)} left">{fmt(left)}</span>
        <span class="dots" aria-label="{run.cycle % data.settings.every} of {data.settings.every} before a long break">
          {#each dots as on, i (i)}<i class:on></i>{/each}
        </span>
      </div>
    </section>

    <input
      class="task"
      placeholder="What are you working on?"
      value={run.task}
      maxlength="120"
      aria-label="Task"
      onchange={(e) => setTask(e.currentTarget.value)}
      onkeydown={(e) => e.key === 'Enter' && e.currentTarget.blur()}
    />

    <div class="controls">
      <button class="round" type="button" title="Reset (R)" aria-label="Reset" aria-keyshortcuts="R" onclick={restart} disabled={run.state === 'idle'}>
        <svg viewBox="0 0 24 24" width="18" height="18" aria-hidden="true"><path d="M4 12a8 8 0 1 0 2.4-5.7M4 4v4.5h4.5" /></svg>
      </button>
      <button class="primary" type="button" aria-keyshortcuts="Space" onclick={main} data-state={run.state}>
        <svg viewBox="0 0 24 24" width="18" height="18" aria-hidden="true">
          {#if run.state === 'running'}<path d="M9 6v12M15 6v12" />{:else}<path d="M8 5.5v13l10.5-6.5z" />{/if}
        </svg>
        <span>{mainLabel}</span>
      </button>
      <button class="round" type="button" title="Skip (S)" aria-label="Skip to {PHASE_LABEL[run.phase === 'focus' ? 'short' : 'focus']}" aria-keyshortcuts="S" onclick={skip} disabled={run.state === 'idle'}>
        <svg viewBox="0 0 24 24" width="18" height="18" aria-hidden="true"><path d="M6 6l8 6-8 6zM18 6v12" /></svg>
      </button>
    </div>

    {#if soundBlocked}
      <button class="chip" type="button" onclick={() => ((soundBlocked = false), void audio().then((m) => (m.unlock(), applySound())))}>Click to allow sound</button>
    {/if}

    {#if Timeline}<Timeline {strip} {sums} />{:else}<div class="tl-wait" aria-hidden="true"></div>{/if}
  </main>

  {#if settingsOpen && Sheet}
    <Sheet
      settings={data.settings}
      custom={data.custom}
      onchange={setSettings}
      oncustom={setCustom}
      onclose={() => (settingsOpen = false)}
    />
  {/if}
{:else if status !== 'loading'}
  <main class="gone">
    <svg viewBox="0 0 24 24" width="28" height="28" aria-hidden="true"><path d="M12 6.5a7 7 0 1 0 0 14a7 7 0 1 0 0-14zM12 13.5V10M10 3h4" /></svg>
    <h1>{status === 'deleted' ? 'This timer was deleted' : 'This timer doesn’t exist'}</h1>
    <div class="actions">
      {#if status === 'deleted'}<button class="button primary" type="button" onclick={restore}>Restore</button>{/if}
      <button class="button" type="button" onclick={newTimer}>New timer</button>
    </div>
  </main>
{/if}

<style>
  :global(body) {
    background:
      radial-gradient(120% 70% at 50% -10%, color-mix(in oklab, var(--tone) 13%, transparent), transparent 70%),
      var(--bg);
  }
  main {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: 22px;
    max-width: 780px;
    margin: 0 auto;
    padding: 24px 32px 32px;
    min-height: 100vh;
    box-sizing: border-box;
  }
  /* The header: a plain row (no bar behind it), the timer's name and the settings button. */
  .top {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    align-self: stretch;
    min-height: 40px;
  }
  .doc-title {
    flex: 1;
    min-width: 0;
    padding: 5px 10px;
    margin-inline-start: -10px;
    border: 1px solid transparent;
    border-radius: var(--radius-lg);
    background: none;
    color: var(--text-primary);
    font: inherit;
    font-size: var(--text-2xl);
    font-weight: var(--weight-semibold);
    font-feature-settings: var(--font-display-features);
    letter-spacing: -0.015em;
    text-overflow: ellipsis;
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .doc-title:hover {
    background: var(--surface-hover);
  }
  .doc-title:focus-visible,
  .task:focus-visible {
    outline: none;
    border-color: var(--border-strong);
    background: var(--surface);
    box-shadow: 0 0 0 var(--focus-w) color-mix(in oklab, var(--focus-ring) 45%, transparent);
  }
  svg {
    fill: none;
    stroke: currentColor;
    stroke-width: 1.8;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  .icon-button,
  .round {
    display: grid;
    place-items: center;
    border: none;
    color: var(--text-secondary);
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .icon-button {
    flex: none;
    width: 36px;
    height: 36px;
    border-radius: var(--radius-lg);
    background: none;
  }
  .icon-button:hover,
  .round:hover:not(:disabled) {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  :is(button, .task, .doc-title):focus-visible {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 2px;
  }

  .phases {
    display: flex;
    gap: 2px;
    padding: 3px;
    border-radius: var(--radius-full);
    background: color-mix(in oklab, var(--surface) 70%, transparent);
    box-shadow:
      inset 0 0 0 1px var(--border),
      var(--rim);
  }
  .phases button {
    height: 30px;
    padding: 0 16px;
    border: none;
    border-radius: var(--radius-full);
    background: none;
    color: var(--text-secondary);
    font: inherit;
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
    cursor: pointer;
    transition:
      background-color var(--motion-standard) var(--ease-standard),
      color var(--motion-standard) var(--ease-standard);
  }
  .phases button:hover {
    color: var(--text-primary);
  }
  .phases button[aria-checked='true'] {
    background: var(--tone-soft);
    color: var(--tone);
  }

  /* The dial: a soft halo of the phase's tone behind it (it breathes slowly while the timer runs), the minute marks,
     the ring and the big time. */
  .dial {
    position: relative;
    width: min(340px, 76vw);
    aspect-ratio: 1;
    margin-top: 2px;
  }
  .dial::before {
    content: '';
    position: absolute;
    inset: 6%;
    border-radius: 50%;
    background: radial-gradient(closest-side, color-mix(in oklab, var(--tone) 16%, transparent), transparent);
    opacity: 0.55;
    transition: opacity var(--motion-emphasis) var(--ease-standard);
  }
  .running .dial::before {
    animation: breathe 6s ease-in-out infinite;
  }
  @keyframes breathe {
    50% {
      opacity: 1;
      scale: 1.05;
    }
  }
  .ring {
    position: relative;
    width: 100%;
    height: 100%;
    overflow: visible;
  }
  .tick {
    stroke: color-mix(in oklab, var(--text-tertiary) 30%, transparent);
    stroke-width: 1;
    transition: stroke var(--motion-emphasis) var(--ease-standard);
  }
  .tick.major {
    stroke: color-mix(in oklab, var(--text-tertiary) 60%, transparent);
    stroke-width: 1.4;
  }
  .tick.lit {
    stroke: color-mix(in oklab, var(--tone) 75%, transparent);
  }
  .track {
    stroke: color-mix(in oklab, var(--tone) 13%, var(--border));
    stroke-width: 7;
  }
  .arc {
    stroke: var(--tone);
    stroke-width: 7;
    stroke-linecap: round;
    filter: drop-shadow(0 0 8px color-mix(in oklab, var(--tone) 40%, transparent));
    transition: stroke-dashoffset 260ms linear;
  }
  .knob {
    fill: var(--surface-raised);
    stroke: var(--tone);
    stroke-width: 3;
    transition:
      cx 260ms linear,
      cy 260ms linear;
  }
  .readout {
    position: absolute;
    inset: 0;
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: 8px;
  }
  .phase-name {
    color: var(--tone);
    font-size: var(--text-xs);
    font-weight: var(--weight-semibold);
    letter-spacing: 0.16em;
    text-transform: uppercase;
  }
  .time {
    color: var(--text-primary);
    font-size: clamp(56px, 14vw, 88px);
    font-weight: 260;
    font-variant-numeric: tabular-nums;
    font-feature-settings: var(--font-display-features), 'tnum';
    letter-spacing: -0.04em;
    line-height: 1;
  }
  .dots {
    display: flex;
    gap: 7px;
    min-height: 6px;
    margin-top: 4px;
  }
  .dots i {
    width: 6px;
    height: 6px;
    border-radius: 50%;
    background: color-mix(in oklab, var(--text-tertiary) 40%, transparent);
    transition:
      background-color var(--motion-emphasis) var(--ease-standard),
      scale var(--motion-emphasis) var(--ease-spring);
  }
  .dots i.on {
    background: var(--tone);
    scale: 1.15;
  }
  .ringing .dial {
    animation: ring 2.4s var(--ease-standard);
  }
  @keyframes ring {
    0%,
    100% {
      scale: 1;
    }
    8%,
    40%,
    72% {
      scale: 1.035;
    }
    24%,
    56% {
      scale: 0.995;
    }
  }

  .task {
    width: min(380px, 90%);
    padding: 8px 14px;
    border: 1px solid transparent;
    border-radius: var(--radius-lg);
    background: none;
    color: var(--text-primary);
    font: inherit;
    font-size: var(--text-lg);
    text-align: center;
    text-overflow: ellipsis;
  }
  .task::placeholder {
    color: var(--text-tertiary);
  }
  .task:hover {
    background: var(--surface-hover);
  }

  .controls {
    display: flex;
    align-items: center;
    gap: 20px;
  }
  .round {
    width: 48px;
    height: 48px;
    border-radius: 50%;
    background: color-mix(in oklab, var(--surface) 80%, transparent);
    box-shadow:
      inset 0 0 0 1px var(--border),
      var(--rim);
  }
  .round:disabled {
    opacity: 0.4;
    cursor: default;
  }
  .round:active:not(:disabled),
  .primary:active {
    scale: 0.95;
  }
  .primary {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    gap: 10px;
    min-width: 156px;
    height: 56px;
    padding: 0 28px;
    border: none;
    border-radius: var(--radius-full);
    background: var(--tone);
    color: var(--tone-on);
    font: inherit;
    font-size: var(--text-lg);
    font-weight: var(--weight-semibold);
    cursor: pointer;
    box-shadow:
      0 10px 28px -10px color-mix(in oklab, var(--tone) 75%, transparent),
      inset 0 1px 0 rgb(255 255 255 / 0.2);
    transition:
      filter var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring),
      box-shadow var(--motion-standard) var(--ease-standard);
  }
  .primary:hover {
    filter: brightness(1.06);
  }
  .primary svg {
    fill: currentColor;
    stroke-width: 1.6;
  }
  .primary[data-state='running'] svg {
    fill: none;
    stroke-width: 2.6;
  }
  .chip {
    padding: 5px 14px;
    border: 1px solid var(--border-strong);
    border-radius: var(--radius-full);
    background: var(--surface);
    color: var(--text-secondary);
    font: inherit;
    font-size: var(--text-sm);
    cursor: pointer;
  }
  /* Holds the place of today's strip while its chunk loads (the same height). */
  .tl-wait {
    align-self: stretch;
    height: 112px;
    margin-top: auto;
  }

  .gone {
    justify-content: center;
    gap: 14px;
    color: var(--text-secondary);
  }
  .gone h1 {
    margin: 0;
    color: var(--text-primary);
    font-size: var(--text-2xl);
    font-weight: var(--weight-semibold);
  }
  .gone .actions {
    display: flex;
    gap: var(--space-2);
  }

  @media (prefers-reduced-motion: reduce) {
    .arc,
    .knob,
    .tick,
    .dots i,
    .phases button,
    .primary,
    .round {
      transition: none;
    }
    .running .dial::before {
      animation: none;
    }
  }
  @media (max-height: 800px) {
    main {
      gap: 14px;
      padding-top: 16px;
    }
    .dial {
      width: min(280px, 42vh, 76vw);
    }
    .time {
      font-size: clamp(48px, 9vh, 76px);
    }
  }
</style>
