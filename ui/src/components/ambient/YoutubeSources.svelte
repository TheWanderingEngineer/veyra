<script lang="ts">
  // The YouTube sources of the ambient mini-player (AMB-006): one card per saved source (poster, name, what its
  // player does), a press layers it into the mix or takes it out; a layered source gets a volume, mute and solo
  // like a channel of a mixing desk, and its seek bar (YoutubeSeek.svelte) and options (loop, section, start, speed,
  // fades) unfold below. "Add" takes a link (YoutubeAdd.svelte). With no source yet the whole section is one quiet
  // row, "Add from YouTube"; what that does is explained under the field once it is open.
  // Part of the mini-player's lazy chunk; nothing here is in the startup bundle.
  // Private windows play and mix but cannot add, edit or remove. Contract: docs/bridge/ambient.md.
  import Slider from '../../lib/controls/Slider.svelte';
  import { throttle, type AmbientState, type YtSource } from './model';
  import YoutubeAdd from './YoutubeAdd.svelte';
  import YoutubeOptions from './YoutubeOptions.svelte';
  import YoutubeSeek from './YoutubeSeek.svelte';
  import { errorText, positionAt, sourceLine } from './youtube';

  interface Props {
    s: AmbientState;
    sources: YtSource[];
    call: (cmd: string, args: Record<string, unknown>) => Promise<unknown>;
    /** A command answered with the new player state. */
    onstate: (state: unknown) => void;
    /** Opens a link in a tab. */
    onopen: (url: string) => void;
    canEdit: boolean;
  }
  let { s, sources, call, onstate, onopen, canEdit }: Props = $props();

  let adding = $state(false);
  let expanded: string | null = $state(null);
  let confirming: string | null = $state(null);
  let error = $state('');
  let now = $state(Date.now());
  // Volumes being dragged (shown at once; the echo follows).
  let local: Record<string, number> = $state({});

  const layerOf = (id: string) => s.mix.yt.find((l) => l.source === id);
  const statusOf = (id: string) => s.youtube.find((y) => y.source === id);
  const ticking = $derived(s.playing && s.youtube.some((y) => y.status === 'playing'));

  // The clock of a playing source moves every second, only while one plays and the panel is open.
  $effect(() => {
    if (!ticking) return;
    const timer = setInterval(() => (now = Date.now()), 1000);
    return () => clearInterval(timer);
  });

  const set = (source: string, args: Record<string, unknown>) =>
    call('ambient.setYoutube', { source: Number(source), ...args }).then(
      (v) => {
        error = '';
        now = Date.now();
        onstate(v);
      },
      (e) => (error = errorText(e)),
    );
  const sendVolume = throttle((source: string, volume: number) => void set(source, { volume }), 70);

  function onVolume(id: string, v: number): void {
    local = { ...local, [id]: v };
    sendVolume(id, v);
  }
  function release(id: string): void {
    setTimeout(() => {
      const rest: Record<string, number> = {};
      for (const [k, v] of Object.entries(local)) if (k !== id) rest[k] = v;
      local = rest;
    }, 250);
  }

  async function remove(src: YtSource): Promise<void> {
    if (confirming !== src.id) {
      confirming = src.id;
      setTimeout(() => confirming === src.id && (confirming = null), 4000);
      return;
    }
    confirming = null;
    try {
      await call('ambient.deleteYoutube', { id: Number(src.id) });
      error = '';
    } catch (e) {
      error = errorText(e);
    }
  }
</script>

<section class="yt" aria-label="YouTube sources">
  {#if sources.length || adding || !canEdit}
    <div class="bar">
      <span class="cap">From YouTube</span>
      {#if canEdit}
        <button type="button" class="add" aria-expanded={adding} onclick={() => ((adding = !adding), (error = ''))}>
          <svg class="icon" width="12" height="12" viewBox="0 0 24 24" aria-hidden="true"><path d={adding ? 'M7 7l10 10M17 7L7 17' : 'M12 5v14M5 12h14'} /></svg>
          {adding ? 'Close' : 'Add'}
        </button>
      {/if}
    </div>
  {:else}
    <button
      type="button"
      class="add wide"
      aria-expanded="false"
      title="Add the sound of a video by its link. It plays in YouTube's own player, hidden."
      onclick={() => ((adding = true), (error = ''))}
    >
      <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true">
        <path d="M5.5 6h13a2.5 2.5 0 0 1 2.5 2.5v7a2.5 2.5 0 0 1-2.5 2.5h-13A2.5 2.5 0 0 1 3 15.5v-7A2.5 2.5 0 0 1 5.5 6z" /><path d="M10.5 9.7v4.6l4-2.3z" />
      </svg>
      <span>Add from YouTube</span>
      <svg class="icon plus" width="12" height="12" viewBox="0 0 24 24" aria-hidden="true"><path d="M12 5v14M5 12h14" /></svg>
    </button>
  {/if}

  {#if adding}
    <YoutubeAdd small focus play {call} oncancel={() => (adding = false)} onadded={() => (adding = false)} />
    {#if !sources.length}<p class="hint">Add the sound of a video by its link. It plays in YouTube's own player, hidden.</p>{/if}
  {/if}

  {#if sources.length}
    <ul>
      {#each sources as src (src.id)}
        {@const layer = layerOf(src.id)}
        {@const y = layer ? statusOf(src.id) : undefined}
        {@const v = local[src.id] ?? layer?.volume ?? 0}
        {@const failed = y?.status === 'error'}
        <li class:on={!!layer}>
          <div class="row">
            <button
              type="button"
              class="main"
              aria-pressed={!!layer}
              title={layer ? `Take ${src.name} out of the mix` : `Add ${src.name} to the mix`}
              onclick={() => set(src.id, { volume: layer ? 0 : 0.6 })}
            >
              <span class="thumb">
                {#if src.thumb}<img src={src.thumb} alt="" />{/if}
                {#if layer && y?.status === 'playing' && s.playing}
                  <span class="eq" aria-hidden="true"><i></i><i></i><i></i></span>
                {:else if !layer}
                  <svg class="play" width="12" height="12" viewBox="0 0 16 16" aria-hidden="true"><path d="M5.5 3.2v9.6a.6.6 0 0 0 .9.5l7.4-4.8a.6.6 0 0 0 0-1L6.4 2.7a.6.6 0 0 0-.9.5z" /></svg>
                {/if}
              </span>
              <span class="text">
                <strong>{src.name}</strong>
                <span class="line" class:warn={failed} role={failed ? 'alert' : undefined}>{sourceLine(src, y, s.playing, now)}</span>
              </span>
            </button>
            {#if layer}
              <button type="button" class="ms" aria-pressed={layer.muted} aria-label="Mute {src.name}" title="Mute" onclick={() => set(src.id, { muted: !layer.muted })}>M</button>
              <button type="button" class="ms solo" aria-pressed={layer.solo} aria-label="Solo {src.name}" title="Solo: only this" onclick={() => set(src.id, { solo: !layer.solo })}>S</button>
            {/if}
            <button
              type="button"
              class="more"
              aria-expanded={expanded === src.id}
              aria-label="Options of {src.name}"
              title="Options"
              onclick={() => (expanded = expanded === src.id ? null : src.id)}
            >
              <svg class="icon" width="12" height="12" viewBox="0 0 24 24" aria-hidden="true"><path d="M6 9l6 6 6-6" /></svg>
            </button>
          </div>
          {#if layer}
            <Slider
              class="vol"
              min={0.01}
              max={1}
              step={0.01}
              value={v}
              label="Volume of {src.name}"
              valuetext="{Math.round(v * 100)} %"
              oninput={(e) => onVolume(src.id, e.currentTarget.valueAsNumber)}
              onchange={() => release(src.id)}
            />
          {/if}
          {#if expanded === src.id}
            <div class="opts">
              {#if layer && y && y.status !== 'error'}
                <YoutubeSeek source={src} status={y} playing={s.playing} {call} {onstate} onerror={(m) => (error = m)} />
              {/if}
              {#if canEdit}
                <YoutubeOptions small source={src} {call} onerror={(m) => (error = m)} position={layer && y ? () => positionAt(y, Date.now()) : null} />
              {/if}
              <div class="links">
                <button type="button" onclick={() => onopen(src.url)}>Open on YouTube</button>
                {#if canEdit}<button type="button" class="danger" onclick={() => remove(src)}>{confirming === src.id ? 'Really remove?' : 'Remove'}</button>{/if}
              </div>
            </div>
          {/if}
        </li>
      {/each}
    </ul>
  {/if}

  {#if error}<p class="err" role="alert">{error}</p>{/if}
</section>

<style>
  /* A section of the mini-player's body (its 12 px rhythm; no rule above). */
  .yt {
    display: grid;
    grid-template-columns: minmax(0, 1fr);
    gap: var(--space-2);
  }
  .bar {
    display: flex;
    align-items: center;
    justify-content: space-between;
    min-height: 24px;
    margin: -2px 0;
  }
  .cap {
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
  }
  button {
    border: 0;
    background: transparent;
    color: var(--text-secondary);
  }
  .add,
  .links button {
    display: inline-flex;
    align-items: center;
    gap: 4px;
    height: 24px;
    padding: 0 var(--space-2);
    border-radius: var(--radius-md);
    font-size: var(--text-xs);
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard);
  }
  .add:hover,
  .links button:hover,
  .more:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
    transition-duration: var(--motion-instant);
  }
  .add:active,
  .links button:active {
    background: var(--surface-pressed);
  }
  .bar .add {
    margin-right: -6px;
  }
  /* No source yet: the section is this one row, a quiet key like the sounds above. */
  .add.wide {
    gap: var(--space-2);
    width: 100%;
    height: 30px;
    padding: 0 var(--space-2);
    background: var(--well, var(--surface-hover));
    text-align: left;
  }
  .add.wide:hover {
    background: var(--surface-hover);
  }
  .add.wide span {
    flex: 1;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .plus {
    flex: none;
    color: var(--text-tertiary);
  }
  ul {
    display: grid;
    gap: var(--space-1);
    margin: 0;
    padding: 0;
    list-style: none;
  }
  li {
    display: grid;
    grid-template-columns: minmax(0, 1fr);
    gap: var(--space-1);
    padding: var(--space-1);
    border-radius: var(--radius-md);
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  li:hover {
    background: var(--surface-hover);
  }
  /* In the mix: lit like a sound's key (the accent while the player plays, neutral while paused). */
  li.on {
    background: var(--lit-soft, var(--accent-soft));
  }
  .row {
    display: flex;
    align-items: center;
    gap: 2px;
    min-width: 0;
  }
  .main {
    display: flex;
    flex: 1;
    align-items: center;
    gap: var(--space-2);
    min-width: 0;
    padding: 0;
    border-radius: var(--radius-sm);
    text-align: left;
  }
  /* The poster: 16:9, with the player's state on top. */
  .thumb {
    position: relative;
    display: grid;
    flex: none;
    place-items: center;
    width: 48px;
    height: 27px;
    overflow: hidden;
    border-radius: var(--radius-sm);
    background: var(--surface-pressed);
    box-shadow: inset 0 0 0 0.5px var(--border-strong);
  }
  .thumb img {
    position: absolute;
    inset: 0;
    width: 100%;
    height: 100%;
    object-fit: cover;
    opacity: 0.7;
    transition: opacity var(--motion-micro) var(--ease-standard);
  }
  .on .thumb img,
  .main:hover .thumb img {
    opacity: 1;
  }
  .play {
    position: relative;
    fill: #fff;
    opacity: 0;
    filter: drop-shadow(0 0 2px rgb(0 0 0 / 0.7));
    transition: opacity var(--motion-micro) var(--ease-standard);
  }
  .main:hover .play,
  .main:focus-visible .play {
    opacity: 1;
  }
  .eq {
    position: relative;
    display: flex;
    align-items: flex-end;
    gap: 2px;
    height: 10px;
    padding: 0 3px;
    border-radius: 2px;
    background: rgb(0 0 0 / 0.55);
  }
  .eq i {
    width: 2px;
    height: 10px;
    background: #fff;
    transform-origin: bottom;
    animation: yt-eq 1.2s steps(5, jump-none) infinite alternate; /* Stepped: see ambient.css. */
  }
  .eq i:nth-child(2) {
    animation-duration: 0.9s;
    animation-delay: -0.4s;
  }
  .eq i:nth-child(3) {
    animation-duration: 1.5s;
    animation-delay: -0.8s;
  }
  @keyframes yt-eq {
    from {
      transform: scaleY(0.3);
    }
    to {
      transform: scaleY(1);
    }
  }
  .text {
    display: grid;
    min-width: 0;
  }
  .text strong,
  .line {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .text strong {
    color: var(--text-primary);
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
  }
  .line {
    color: var(--text-secondary);
    font-size: var(--text-2xs);
    font-variant-numeric: tabular-nums;
  }
  .line.warn {
    color: var(--warning);
    white-space: normal;
  }
  /* Mute and solo, as on a mixing desk. */
  .ms,
  .more {
    display: grid;
    flex: none;
    place-items: center;
    width: 22px;
    height: 22px;
    border-radius: var(--radius-sm);
    font-size: var(--text-2xs);
    font-weight: var(--weight-semibold);
  }
  .ms {
    box-shadow: inset 0 0 0 var(--border-w) var(--border-strong);
  }
  .ms:hover {
    color: var(--text-primary);
  }
  .ms[aria-pressed='true'] {
    background: var(--warning);
    box-shadow: none;
    color: var(--surface);
  }
  .ms.solo[aria-pressed='true'] {
    background: var(--accent);
    color: var(--accent-text);
  }
  .more .icon {
    transition: transform var(--motion-micro) var(--ease-standard);
  }
  .more[aria-expanded='true'] .icon {
    transform: rotate(180deg);
  }
  li :global(.vol) {
    width: 100%;
  }
  .opts {
    display: grid;
    gap: var(--space-2);
    padding: var(--space-2) 2px 2px;
  }
  .links {
    display: flex;
    justify-content: space-between;
    gap: var(--space-1);
  }
  .links .danger {
    color: var(--danger);
  }
  .links .danger:hover {
    background: color-mix(in oklab, var(--danger) 10%, transparent);
    color: var(--danger);
  }
  .hint,
  .err {
    margin: 0;
    color: var(--text-tertiary);
    font-size: var(--text-xs);
    line-height: 1.4;
  }
  .err {
    color: var(--danger);
  }
  /* The narrowest sidebar: a smaller poster leaves the name some room. */
  @container amb (max-width: 200px) {
    .thumb {
      width: 34px;
      height: 20px;
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .eq i {
      animation: none;
    }
    .eq i:nth-child(2) {
      transform: scaleY(0.6);
    }
  }
</style>
