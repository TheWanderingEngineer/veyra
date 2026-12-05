<script lang="ts">
  // "Add from YouTube" (AMB-006): paste a link to a video, Veyra asks YouTube's own player what it is (title,
  // length, whether it may be played outside YouTube) and saves it as a source. Nothing is downloaded. Used by the
  // mini-player (small; the new source starts playing) and the settings page. Contract: docs/bridge/ambient.md.
  import { tick } from 'svelte';
  import { errorText, looksLikeYoutubeLink } from './youtube';

  interface Props {
    call: (cmd: string, args: Record<string, unknown>) => Promise<unknown>;
    /** Add it to the playing mix at once. */
    play?: boolean;
    small?: boolean;
    /** Focus the field when shown (it was opened by a button). */
    focus?: boolean;
    onadded?: (reply: unknown) => void;
    oncancel?: () => void;
  }
  let { call, play = false, small = false, focus = false, onadded, oncancel }: Props = $props();

  let url = $state('');
  let busy = $state(false);
  let error = $state('');
  let input: HTMLInputElement;

  $effect(() => {
    if (focus) void tick().then(() => input?.focus());
  });

  async function add(e: SubmitEvent): Promise<void> {
    e.preventDefault();
    const link = url.trim();
    if (!link || busy) return;
    busy = true;
    error = '';
    try {
      const reply = await call('ambient.addYoutube', { url: link, play });
      url = '';
      onadded?.(reply);
    } catch (err) {
      error = errorText(err);
      void tick().then(() => input?.select());
    } finally {
      busy = false;
    }
  }
</script>

<form class="ya" class:small onsubmit={add}>
  <input
    bind:this={input}
    bind:value={url}
    type="text"
    inputmode="url"
    spellcheck="false"
    autocomplete="off"
    maxlength="2048"
    placeholder="Paste a YouTube link"
    aria-label="YouTube link"
    aria-invalid={!!error}
    aria-describedby={error ? 'ya-error' : undefined}
    disabled={busy}
    onkeydown={(e) => {
      if (e.key === 'Escape' && oncancel) {
        e.stopPropagation();
        oncancel();
      }
    }}
  />
  <button type="submit" class="go" disabled={busy || !looksLikeYoutubeLink(url)}>
    {#if busy}<span class="spin" aria-hidden="true"></span>Checking…{:else}Add{/if}
  </button>
  {#if error}
    <p id="ya-error" class="err" role="alert">{error}</p>
  {:else if busy}
    <p class="note" role="status">Asking YouTube's player about the video…</p>
  {/if}
</form>

<style>
  .ya {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2);
  }
  .ya.small {
    gap: var(--space-1);
  }
  input {
    flex: 1;
    min-width: 0;
    height: var(--control-h);
    padding: 0 var(--space-3);
    border: 0;
    border-radius: var(--radius-md);
    outline: none;
    background: var(--surface);
    box-shadow: inset 0 0 0 var(--border-w) var(--border-strong);
    color: var(--text-primary);
    transition: box-shadow var(--motion-micro) var(--ease-standard);
  }
  input:focus-visible {
    box-shadow:
      inset 0 0 0 1.5px var(--focus-ring),
      0 0 0 3px color-mix(in oklab, var(--focus-ring) 24%, transparent);
  }
  input[aria-invalid='true'] {
    box-shadow: inset 0 0 0 1.5px var(--warning);
  }
  .go {
    display: inline-flex;
    flex: none;
    align-items: center;
    gap: 6px;
    height: var(--control-h);
    padding: 0 var(--space-3);
    border: 0;
    border-radius: var(--radius-md);
    background: var(--accent);
    color: var(--accent-text);
    font-weight: var(--weight-medium);
    white-space: nowrap;
  }
  .go:hover:not(:disabled) {
    filter: brightness(1.08);
  }
  .go:active:not(:disabled) {
    scale: 0.97;
  }
  .go:disabled {
    opacity: 0.45;
  }
  .small input,
  .small .go {
    height: 26px;
    padding: 0 var(--space-2);
    font-size: var(--text-xs);
  }
  .err,
  .note {
    flex-basis: 100%;
    margin: 0;
    color: var(--text-secondary);
    font-size: var(--text-xs);
    line-height: 1.4;
  }
  .err {
    color: var(--warning);
  }
  .spin {
    width: 10px;
    height: 10px;
    border: 2px solid currentColor;
    border-right-color: transparent;
    border-radius: 50%;
    animation: ya-spin 0.8s steps(8) infinite; /* Stepped: the sidebar never runs a smooth endless animation. */
  }
  @keyframes ya-spin {
    to {
      transform: rotate(1turn);
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .spin {
      animation: none;
      border-right-color: currentColor;
      opacity: 0.5;
    }
  }
</style>
