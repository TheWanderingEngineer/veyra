<script lang="ts">
  // Settings > Keyboard shortcuts (KEY-002, KEY-005): every command with its keys, a search, recording a new key
  // combination (the browser process holds the keys meanwhile, so nothing else acts on them: shortcuts.record),
  // conflicts with other commands (replace or swap) and with keys the system or text fields need, reset per command
  // and for all. Changes apply at once in every window and sync per platform (docs/bridge/commands.md). A lazy chunk
  // (sections.ts).
  import { onMount } from 'svelte';
  import { onPageEvent } from './api';
  import type { SectionProps } from './sections';
  import { groupShortcuts, problemText, shortcutsApi, type Check, type ShortcutCommand, type ShortcutList } from './shortcutsApi';

  let { show }: SectionProps = $props();

  let list = $state.raw<ShortcutList | null>(null);
  let failed = $state(false);
  let query = $state('');
  /** The key being recorded: a command and the index of the key it replaces (-1: a new one). */
  let recording = $state.raw<{ id: string; index: number } | null>(null);
  /** A recorded key another command has: what to do with it. */
  let conflict = $state.raw<{ cmd: ShortcutCommand; index: number; check: Check; keys: string[] } | null>(null);
  /** One line under a row: a refused key, or what changed. */
  let note = $state.raw<{ id: string; text: string; error: boolean } | null>(null);
  let confirmAll = $state(false);
  let busy = $state(false);

  const mac = $derived(list?.platform === 'mac');
  const groups = $derived(list ? groupShortcuts(list.commands, query) : []);
  const anyCustom = $derived(!!list?.commands.some((c) => c.custom));

  async function load(): Promise<void> {
    try {
      list = await shortcutsApi.list();
      failed = false;
    } catch (err) {
      console.warn('[veyra] shortcuts.list failed', err);
      failed = true;
    }
  }

  onMount(() => {
    void load();
    // Changed elsewhere (another window, another device through sync): show the keys in effect now.
    const off = onPageEvent((e) => {
      if (e.event === 'settings.changed' && /^shortcuts\./.test(String(e.data.key ?? '')) && !recording) void load();
    });
    // Leaving the page or the window ends a recording: the keys must not stay captured.
    const stop = () => {
      if (recording) void shortcutsApi.cancel().catch(() => {});
    };
    const onVisibility = () => document.hidden && stop();
    window.addEventListener('blur', stop);
    document.addEventListener('visibilitychange', onVisibility);
    return () => {
      off();
      stop();
      window.removeEventListener('blur', stop);
      document.removeEventListener('visibilitychange', onVisibility);
    };
  });

  async function apply(cmd: ShortcutCommand, keys: string[], resolve?: 'replace' | 'swap'): Promise<void> {
    busy = true;
    try {
      await shortcutsApi.set(cmd.id, keys, resolve);
      await load();
      const now = list?.commands.find((c) => c.id === cmd.id);
      note = { id: cmd.id, text: now?.keys.length ? `Now ${now.keys.map((k) => k.text).join(', ')}` : 'No shortcut now', error: false };
    } catch (err) {
      console.warn('[veyra] shortcuts.set failed', err);
      note = { id: cmd.id, text: 'That shortcut could not be saved.', error: true };
    } finally {
      busy = false;
    }
  }

  async function record(cmd: ShortcutCommand, index: number): Promise<void> {
    if (recording?.id === cmd.id && recording.index === index) {
      void shortcutsApi.cancel().catch(() => {});
      return;
    }
    conflict = null;
    note = null;
    recording = { id: cmd.id, index };
    let check: Check | null = null;
    try {
      check = await shortcutsApi.record(cmd.id);
    } catch (err) {
      console.warn('[veyra] shortcuts.record failed', err);
    } finally {
      if (recording?.id === cmd.id && recording.index === index) recording = null;
    }
    if (!check) return; // Cancelled (Esc, Tab, leaving the page).
    if (check.problem) {
      note = { id: cmd.id, text: problemText(check, mac), error: true };
      return;
    }
    const keys = cmd.keys.map((k) => k.spec);
    if (index >= 0 && index < keys.length) keys[index] = check.spec;
    else keys.push(check.spec);
    const unique = [...new Set(keys)];
    if (check.conflict) conflict = { cmd, index, check, keys: unique };
    else await apply(cmd, unique);
  }

  async function resolve(how: 'replace' | 'swap' | 'cancel'): Promise<void> {
    const c = conflict;
    conflict = null;
    if (c && how !== 'cancel') await apply(c.cmd, c.keys, how);
  }

  async function remove(cmd: ShortcutCommand, index: number): Promise<void> {
    await apply(
      cmd,
      cmd.keys.filter((_, i) => i !== index).map((k) => k.spec),
    );
  }

  async function reset(cmd: ShortcutCommand): Promise<void> {
    busy = true;
    try {
      await shortcutsApi.reset(cmd.id);
      await load();
      note = { id: cmd.id, text: 'Back to its default', error: false };
    } catch (err) {
      console.warn('[veyra] shortcuts.reset failed', err);
    } finally {
      busy = false;
    }
  }

  async function resetAll(): Promise<void> {
    confirmAll = false;
    busy = true;
    try {
      await shortcutsApi.resetAll();
      await load();
    } catch (err) {
      console.warn('[veyra] shortcuts.resetAll failed', err);
    } finally {
      busy = false;
    }
  }

  /** The conflict's first choice takes the keyboard focus (KEY-005). */
  const focusNow = (node: HTMLElement) => node.focus();

  const swapText = (c: NonNullable<typeof conflict>): string => {
    const old = c.cmd.keys[c.index];
    return old ? `Swap (it gets ${old.text})` : '';
  };
</script>

{#snippet keyCap(text: string)}
  <kbd dir="ltr">{text}</kbd>
{/snippet}

{#if show('shortcut-list')}
  <div class="card" id="shortcut-list">
    <div class="row toolbar">
      <label class="search field">
        <svg class="icon" width="15" height="15" viewBox="0 0 24 24" aria-hidden="true"><path d="M11 4.5a6.5 6.5 0 1 0 0 13a6.5 6.5 0 0 0 0-13zM15.8 15.8L20 20" /></svg>
        <input
          type="search"
          bind:value={query}
          placeholder="Search shortcuts"
          aria-label="Search keyboard shortcuts"
          maxlength="100"
          spellcheck="false"
          autocomplete="off"
          onkeydown={(e) => e.key === 'Escape' && query && (e.preventDefault(), (query = ''))}
        />
      </label>
      {#if confirmAll}
        <span class="confirm" role="group" aria-label="Reset every shortcut">
          <button class="button danger small" type="button" onclick={resetAll}>Reset all</button>
          <button class="button small" type="button" onclick={() => (confirmAll = false)}>Cancel</button>
        </span>
      {:else}
        <button class="button" type="button" disabled={!anyCustom || busy} onclick={() => (confirmAll = true)}>Reset all…</button>
      {/if}
    </div>
    <div class="row intro">
      <p class="hint">
        Click a shortcut to change it, then press the new keys ({mac ? '⌘ or ⌃' : 'Ctrl or Alt'} with a letter, number or
        sign, or an F key). Esc cancels. Your shortcuts work in every window right away and sync to your other
        {mac ? 'Macs' : 'Windows PCs'}.
      </p>
    </div>
  </div>

  {#if failed}
    <p class="hint error" role="alert">Keyboard shortcuts could not be loaded. Reload the page to try again.</p>
  {:else if !list}
    <p class="hint" aria-busy="true">Loading…</p>
  {:else if !groups.length}
    <p class="hint" role="status">No command matches “{query}”.</p>
  {/if}

  {#each groups as g (g.category)}
    <h3>{g.category}</h3>
    <div class="card">
      {#each g.rows as cmd (cmd.id)}
        <div class="row shortcut" class:custom={cmd.custom} data-command={cmd.id}>
          <div class="text">
            <span class="label">{cmd.title}</span>
            {#if cmd.custom}
              <span class="hint">
                Default: {#if cmd.defaults.length}{#each cmd.defaults as d, i (d.spec)}{i ? ', ' : ''}{@render keyCap(d.text)}{/each}{:else}none{/if}
              </span>
            {/if}
            {#if note?.id === cmd.id}
              <span class="hint note" class:error={note.error} role="status">{note.text}</span>
            {/if}
          </div>
          <div class="keys">
            {#each cmd.keys as k, i (k.spec)}
              {@const live = recording?.id === cmd.id && recording.index === i}
              <span class="chip" class:live>
                <button
                  class="cap"
                  type="button"
                  aria-label={live ? `Recording a new shortcut for ${cmd.title}. Press the keys, or Esc to cancel` : `Change ${k.text} for ${cmd.title}`}
                  aria-keyshortcuts={k.aria || undefined}
                  disabled={busy || (!!recording && !live)}
                  onclick={() => record(cmd, i)}
                >
                  {#if live}<span class="press">Press keys…</span>{:else}{@render keyCap(k.text)}{/if}
                </button>
                {#if !live}
                  <button class="x" type="button" aria-label="Remove {k.text} from {cmd.title}" title="Remove" disabled={busy || !!recording} onclick={() => remove(cmd, i)}>
                    <svg width="10" height="10" viewBox="0 0 24 24" aria-hidden="true"><path d="M7 7l10 10M17 7L7 17" /></svg>
                  </button>
                {/if}
              </span>
            {/each}
            {#if cmd.keys.length < 4}
              {@const live = recording?.id === cmd.id && recording.index === -1}
              <button
                class="add-key"
                class:live
                type="button"
                aria-label={live ? `Recording a shortcut for ${cmd.title}. Press the keys, or Esc to cancel` : `Add a shortcut for ${cmd.title}`}
                title={cmd.keys.length ? 'Add another shortcut' : 'Add a shortcut'}
                disabled={busy || (!!recording && !live)}
                onclick={() => record(cmd, -1)}
              >
                {#if live}<span class="press">Press keys…</span>{:else if cmd.keys.length}+{:else}Add shortcut{/if}
              </button>
            {/if}
            {#if cmd.custom}
              <button class="reset" type="button" aria-label="Reset {cmd.title} to its default" title="Reset to default" disabled={busy || !!recording} onclick={() => reset(cmd)}>
                <svg width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M4 12a8 8 0 1 0 2.4-5.7M4 4v4h4" /></svg>
              </button>
            {/if}
          </div>
        </div>
        {#if conflict?.cmd.id === cmd.id}
          {@const c = conflict}
          <div class="row conflict" role="group" aria-label="Shortcut already in use">
            <p class="hint" role="alert">{@render keyCap(c.check.text)} is already the shortcut for “{c.check.conflict?.title}”.</p>
            <span class="actions">
              <button class="button primary small" type="button" use:focusNow onclick={() => resolve('replace')}>Use it here</button>
              {#if swapText(c)}<button class="button small" type="button" onclick={() => resolve('swap')}>{swapText(c)}</button>{/if}
              <button class="button small" type="button" onclick={() => resolve('cancel')}>Cancel</button>
            </span>
          </div>
        {/if}
      {/each}
    </div>
  {/each}
{/if}

<style>
  .toolbar {
    gap: var(--space-3);
  }
  .search {
    display: flex;
    flex: 1;
    align-items: center;
    gap: var(--space-2);
    background-color: var(--surface-hover);
    color: var(--text-secondary);
  }
  .search:focus-within {
    background-color: var(--surface);
  }
  .search input {
    flex: 1;
    min-width: 0;
    border: 0;
    outline: none;
    background: transparent;
    color: var(--text-primary);
  }
  .confirm,
  .actions {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }
  .intro {
    min-height: 0;
    padding-block: var(--space-3);
  }
  .shortcut {
    min-height: 48px;
    padding-block: var(--space-2);
  }
  .note {
    font-size: var(--text-xs);
  }
  .keys {
    display: flex;
    flex: none;
    flex-wrap: wrap;
    align-items: center;
    justify-content: flex-end;
    gap: var(--space-1);
    max-width: 60%;
  }
  /* A key: the cap is the button (click to record over it), a small × beside it removes it. */
  .chip {
    display: inline-flex;
    align-items: center;
    border-radius: var(--radius-md);
    transition: box-shadow var(--motion-micro) var(--ease-standard);
  }
  .cap,
  .x,
  .add-key,
  .reset {
    display: inline-grid;
    place-items: center;
    height: 26px;
    padding: 0 var(--space-1);
    border: 0;
    border-radius: var(--radius-md);
    background: transparent;
    color: var(--text-secondary);
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard);
  }
  .cap:hover:not(:disabled),
  .x:hover:not(:disabled),
  .add-key:hover:not(:disabled),
  .reset:hover:not(:disabled) {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .cap:disabled,
  .x:disabled,
  .add-key:disabled,
  .reset:disabled {
    cursor: default;
    opacity: 0.55;
  }
  .cap :global(kbd) {
    min-width: 24px;
    padding: 0 7px;
    color: var(--text-primary);
    font-size: var(--text-sm);
    line-height: 22px;
  }
  .x {
    width: 18px;
    padding: 0;
    opacity: 0;
  }
  .x svg,
  .reset svg {
    fill: none;
    stroke: currentColor;
    stroke-width: 2;
    stroke-linecap: round;
  }
  .reset svg {
    stroke-width: 1.75;
    stroke-linejoin: round;
  }
  .chip:hover .x,
  .chip:focus-within .x {
    opacity: 1;
  }
  .x:disabled {
    opacity: 0;
  }
  .add-key {
    min-width: 26px;
    padding: 0 var(--space-2);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    font-size: var(--text-sm);
  }
  .reset {
    width: 26px;
    padding: 0;
  }
  /* Recording: the accent ring and a quiet breathing of the label (none with reduced motion). */
  .chip.live,
  .add-key.live {
    box-shadow:
      inset 0 0 0 1.5px var(--focus-ring),
      0 0 0 3px color-mix(in oklab, var(--focus-ring) 22%, transparent);
  }
  .add-key.live {
    color: var(--text-primary);
  }
  .press {
    padding: 0 var(--space-2);
    color: var(--accent);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
    white-space: nowrap;
    animation: breathe 1.6s var(--ease-standard) infinite alternate;
  }
  @keyframes breathe {
    from {
      opacity: 1;
    }
    to {
      opacity: 0.55;
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .press {
      animation: none;
    }
  }
  .conflict {
    flex-wrap: wrap;
    min-height: 0;
    padding-block: var(--space-2) var(--space-3);
    background-color: var(--accent-soft);
  }
  .conflict .hint {
    flex: 1;
    min-width: 200px;
    color: var(--text-primary);
  }
  @media (forced-colors: active) {
    .chip.live,
    .add-key.live {
      outline: 2px solid Highlight;
    }
  }
</style>
