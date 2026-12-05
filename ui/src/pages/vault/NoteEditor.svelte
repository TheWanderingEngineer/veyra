<script lang="ts">
  // The note editor (VAULT_SPEC §12.1), a lazy chunk: a sheet over the page with the title and a plain-text body
  // (monospace toggle). It saves 1 s after typing stops (vault.updateNote with the version it started from) and
  // shows "Saving…" / "Saved" / "Offline — saved on this device". An edit that raced one from another device is
  // kept both by the browser, which then sends the conflict notice (toast with "Show"). Esc or Done closes after
  // saving what is left.
  import { onMount } from 'svelte';
  import VIcon from '../../components/stash/VIcon.svelte';
  import { ops as api } from './api2';
  import { errorText } from './model';
  import { load, vault } from './store.svelte';

  const id = vault.editing;
  let title = $state('');
  let text = $state('');
  let mono = $state(false);
  let version = 0;
  let status: 'loading' | 'saved' | 'saving' | 'dirty' | 'error' = $state('loading');
  let error = $state('');
  let body: HTMLTextAreaElement | undefined = $state();
  let sheet: HTMLDivElement;
  const offline = $derived(vault.status?.state === 'offline');

  onMount(() => {
    const back = document.activeElement as HTMLElement | null;
    void api.note(id).then(
      (n) => {
        title = n.title;
        text = n.text;
        mono = n.monospace;
        version = n.version;
        status = 'saved';
        queueMicrotask(() => body?.focus());
      },
      (e) => {
        status = 'error';
        error = errorText(e);
      },
    );
    return () => back?.isConnected && back.focus({ preventScroll: true });
  });

  let timer: ReturnType<typeof setTimeout> | undefined;
  let saving: Promise<void> | null = null;
  function changed(): void {
    status = 'dirty';
    clearTimeout(timer);
    timer = setTimeout(() => void save(), 1000);
  }
  async function save(): Promise<void> {
    clearTimeout(timer);
    if (status !== 'dirty') return;
    if (saving) await saving;
    status = 'saving';
    const run = async () => {
      try {
        const item = await api.updateNote(id, version, title.trim(), text, mono);
        version = item.version;
        if (item.name !== title.trim() && title.trim()) title = item.name;
        status = status === 'saving' ? 'saved' : status;
      } catch (e) {
        status = 'error';
        error = errorText(e);
      }
    };
    saving = run();
    await saving;
    saving = null;
  }
  async function close(): Promise<void> {
    if (status === 'dirty') await save();
    vault.editing = '';
    void load(true);
  }
  function onKey(e: KeyboardEvent): void {
    if (e.key === 'Escape') {
      e.preventDefault();
      e.stopPropagation();
      void close();
    } else if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 's') {
      e.preventDefault();
      void save();
    } else if (e.key === 'Tab') {
      // Keep focus in the sheet.
      const all = [...sheet.querySelectorAll<HTMLElement>('input, textarea, button:not(:disabled)')];
      const first = all[0];
      const last = all[all.length - 1];
      if (e.shiftKey && document.activeElement === first) {
        e.preventDefault();
        last?.focus();
      } else if (!e.shiftKey && document.activeElement === last) {
        e.preventDefault();
        first?.focus();
      }
    }
  }
  const statusText = $derived(
    status === 'loading'
      ? 'Opening…'
      : status === 'saving'
        ? 'Saving…'
        : status === 'dirty'
          ? 'Edited'
          : status === 'error'
            ? error
            : offline
              ? 'Offline — saved on this device'
              : 'Saved',
  );
</script>

<div class="scrim" role="presentation" onclick={close}></div>
<div bind:this={sheet} class="sheet" role="dialog" aria-modal="true" aria-label="Note" tabindex="-1" onkeydown={onKey}>
  <div class="bar">
    <span class="ico"><VIcon name="note" size={18} /></span>
    <input class="title" bind:value={title} oninput={changed} placeholder="Title" aria-label="Title" maxlength="255" disabled={status === 'loading'} />
    <span class="status" class:err={status === 'error'} role="status">{statusText}</span>
    <button class="ib" type="button" aria-pressed={mono} aria-label="Monospace" title="Monospace" onclick={() => ((mono = !mono), changed())}><VIcon name="code" /></button>
    <button class="button primary small" type="button" onclick={close}>Done</button>
  </div>
  <textarea bind:this={body} bind:value={text} class:mono oninput={changed} placeholder="Write something…" aria-label="Note text" spellcheck="true" disabled={status === 'loading'}></textarea>
</div>

<style>
  .scrim {
    position: fixed;
    inset: 0;
    z-index: 60;
    background: light-dark(rgb(19 18 26 / 0.28), rgb(0 0 0 / 0.5));
    animation: fade var(--motion-standard) var(--ease-out);
  }
  /* A dialog-like sheet (--shadow-3) that rises from just below its place. */
  .sheet {
    position: fixed;
    z-index: 61;
    inset: 40px max(24px, calc((100vw - 880px) / 2)) 40px;
    display: flex;
    flex-direction: column;
    border-radius: var(--radius-xl);
    background: var(--surface-raised);
    box-shadow:
      var(--edge-highlight, 0 0 #0000),
      var(--rim),
      var(--shadow-3);
    overflow: hidden;
    animation: rise var(--motion-emphasis) var(--ease-spring);
  }
  @keyframes fade {
    from {
      opacity: 0;
    }
  }
  @keyframes rise {
    from {
      opacity: 0;
      scale: 0.98;
      translate: 0 10px;
    }
  }
  .bar {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    min-height: 60px;
    padding: var(--space-2) var(--space-3) var(--space-2) var(--space-5);
    border-bottom: var(--border-w) solid var(--border);
  }
  .ico {
    color: var(--mono-3-fg);
  }
  .title {
    flex: 1;
    min-width: 0;
    height: 36px;
    border: 0;
    outline: none;
    background: transparent;
    color: var(--text-primary);
    font-size: var(--text-3xl);
    font-weight: var(--weight-semibold);
    font-feature-settings: var(--font-display-features);
    letter-spacing: -0.02em;
  }
  .title::placeholder,
  textarea::placeholder {
    color: var(--text-secondary);
  }
  .status {
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
    white-space: nowrap;
    margin-right: var(--space-2);
  }
  .status.err {
    color: var(--warning);
  }
  textarea {
    flex: 1;
    padding: var(--space-5) var(--space-6);
    border: 0;
    outline: none;
    resize: none;
    background: transparent;
    color: var(--text-primary);
    font-size: var(--text-lg);
    line-height: 1.65;
  }
  textarea.mono {
    font-family: var(--font-mono);
    font-size: var(--text-md);
  }
  @media (max-width: 600px) {
    .sheet {
      inset: 12px;
    }
  }
</style>
