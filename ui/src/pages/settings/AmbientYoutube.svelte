<script lang="ts">
  // "YouTube sources" of the ambient sounds settings (AMB-006): add a video by its link, rename it, set how it loops,
  // remove it; a source that is part of the current mix also gets its seek bar (YoutubeSeek.svelte) in its options.
  // Rendered by AmbientSection.svelte (same lazy chunk); playing and mixing happen in the sidebar's mixer.
  // Contract: docs/bridge/ambient.md.
  import type { AmbientState, YtSource } from '../../components/ambient/model';
  import YoutubeAdd from '../../components/ambient/YoutubeAdd.svelte';
  import YoutubeOptions from '../../components/ambient/YoutubeOptions.svelte';
  import YoutubeSeek from '../../components/ambient/YoutubeSeek.svelte';
  import { errorText, formatTime, loopText, positionAt } from '../../components/ambient/youtube';
  import { api } from './api';

  interface Props {
    sources: YtSource[];
    /** The player (null until known): its YouTube layers have a position. */
    player: AmbientState | null;
    onstate: (state: unknown) => void;
    say: (message: string, error?: boolean) => void;
  }
  let { sources, player, onstate, say }: Props = $props();

  let editing: string | null = $state(null);
  const statusOf = (id: string) => (player?.mix.yt.some((l) => l.source === id) ? player.youtube.find((y) => y.source === id) : undefined);

  async function remove(src: YtSource): Promise<void> {
    try {
      await api.call('ambient.deleteYoutube', { id: Number(src.id) });
      say(`Removed "${src.name}"`);
    } catch (e) {
      say(`Could not remove it: ${errorText(e)}`, true);
    }
  }
</script>

<div class="card">
  <div class="row column" id="ambient-youtube">
    <div class="text">
      <span class="label">Add from YouTube</span>
      <span class="hint">
        Paste a link to a video to use its sound in your mixes. It plays in YouTube's own player, kept out of sight;
        nothing is downloaded.
      </span>
    </div>
    <YoutubeAdd call={api.call} onadded={() => say('Added. Turn it on in the sidebar\'s ambient mixer.')} />
    {#if sources.length}
      <ul class="list">
        {#each sources as src (src.id)}
          <li class="src">
            <div class="head">
              <span class="thumb">{#if src.thumb}<img src={src.thumb} alt="" />{/if}</span>
              <span class="text">
                <span class="label">{src.name}</span>
                <span class="hint">
                  {src.duration > 0 ? formatTime(src.duration) : 'Live'} · {loopText(src.options, src.duration)}{src.title && src.title !== src.name ? ` · ${src.title}` : ''}
                </span>
              </span>
              <span class="actions">
                <button class="link-button" type="button" aria-expanded={editing === src.id} onclick={() => (editing = editing === src.id ? null : src.id)}>
                  {editing === src.id ? 'Done' : 'Options'}
                </button>
                <a class="link-button" href={src.url} target="_blank" rel="noreferrer">Open</a>
                <button class="link-button" type="button" aria-label="Remove {src.name}" onclick={() => remove(src)}>Remove</button>
              </span>
            </div>
            {#if editing === src.id}
              {@const y = statusOf(src.id)}
              <div class="edit">
                {#if y && y.status !== 'error'}
                  <div class="where">
                    <span class="cap">Position</span>
                    <YoutubeSeek source={src} status={y} playing={!!player?.playing} call={api.call} {onstate} onerror={(m) => m && say(m, true)} />
                  </div>
                {/if}
                <YoutubeOptions source={src} call={api.call} onerror={(m) => m && say(m, true)} position={y ? () => positionAt(y, Date.now()) : null} />
              </div>
            {/if}
          </li>
        {/each}
      </ul>
    {/if}
    <span class="hint">
      YouTube is contacted only while you add or play such a source, from a separate, memory-only browser profile:
      it gets no cookies of your tabs, and nothing of it is kept. YouTube may play its own ads in between.
    </span>
  </div>
</div>

<style>
  /* (.list li of settings.css is a centered row: a source is a column, its head row and its options.) */
  .list li.src {
    flex-direction: column;
    align-items: stretch;
    justify-content: flex-start;
    gap: 0;
  }
  .head {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    min-height: 52px;
  }
  .thumb {
    flex: none;
    width: 64px;
    height: 36px;
    overflow: hidden;
    border-radius: var(--radius-sm);
    background: var(--surface-pressed);
  }
  .thumb img {
    width: 100%;
    height: 100%;
    object-fit: cover;
  }
  .head .text {
    flex: 1;
    min-width: 0;
  }
  .head .label,
  .head .hint {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .actions {
    display: flex;
    flex: none;
    gap: var(--space-2);
  }
  .edit {
    padding: var(--space-2) 0 var(--space-4) calc(64px + var(--space-3));
  }
  /* The seek bar above the options, as wide as their form. */
  .where {
    display: grid;
    grid-template-columns: minmax(0, 1fr);
    gap: 2px;
    max-width: 420px;
    margin-bottom: var(--space-3);
  }
  .where .cap {
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  @media (max-width: 640px) {
    .edit {
      padding-left: 0;
    }
  }
</style>
