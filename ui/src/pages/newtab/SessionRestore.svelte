<script lang="ts">
  // STR-001: with "open a clean new tab page" at startup, offer the last session. Quiet by default; a card with
  // a primary button when the previous run ended in a crash.
  import './session-restore.css';
  import type { LastSession } from './api';
  import Glyph from './Glyph.svelte';

  let { session, onRestore, onDismiss }: { session: LastSession; onRestore: () => void; onDismiss: () => void } =
    $props();

  const plural = (n: number, word: string) => `${n} ${word}${n === 1 ? '' : 's'}`;
  const summary = $derived(
    session.windows > 1 ? `${plural(session.windows, 'window')}, ${plural(session.tabs, 'tab')}` : plural(session.tabs, 'tab'),
  );
</script>

{#if session.crashed}
  <div class="card nt-session" role="region" aria-label="Restore after a crash">
    <div class="text">
      <strong>Veyra closed unexpectedly</strong>
      <span>Your previous session had {summary}.</span>
    </div>
    <button type="button" class="primary" onclick={onRestore}><Glyph name="restore" />Restore session</button>
    <button type="button" class="dismiss" aria-label="Dismiss" onclick={onDismiss}><Glyph name="close" /></button>
  </div>
{:else}
  <button type="button" class="quiet nt-session" onclick={onRestore}>
    <Glyph name="restore" size={14} />Restore previous session <span class="count">· {summary}</span>
  </button>
{/if}

