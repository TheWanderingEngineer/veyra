<script lang="ts">
  import Icon from './Icon.svelte';
  import { deleteHistoryUrl, fetchSuggestions, matchTabs, type Inline, type Row } from './omnibox/suggest';
  import { onFocusAddress, send, ui } from '../lib/store.svelte';
  import { isHttp, splitUrl } from '../lib/url';
  import type { IconName } from '../lib/icons';

  let input: HTMLInputElement;
  // The dropdown is a lazy chunk (sidebar CSS budget, PERF-013): loaded on the first focus, long before the first
  // results arrive, so OMN-004's 30 ms target is not affected. It also brings the keyword, remote-suggestion and
  // quick-answer helpers (|om|); until it is there the field works as before (Enter still resolves keywords natively).
  type Om = typeof import('./omnibox/Suggestions.svelte');
  let Suggestions = $state.raw<Om['default'] | null>(null);
  let om: Om | null = null;
  const loadSuggestions = () => {
    if (om) void om.loadKeywords();
    else
      void import('./omnibox/Suggestions.svelte').then((m) => {
        om = m;
        Suggestions = m.default;
        void m.loadKeywords();
      });
  };
  /** Keyword mode (OMN-006): "Search YouTube" chip; the field then holds only the query. */
  let chip = $state.raw<{ keyword: string; name: string } | null>(null);
  const chipLabel = $derived(chip && `Search ${chip.name}`);
  let focused = $state(false);
  /** True while the field holds user edits that differ from the page URL. */
  let dirty = $state(false);
  /** What the field shows while dirty (typed text, plus an inline completion or a selected row's URL). */
  let draft = $state('');

  // Omnibox (OMN-002/003/009). |typed| is what the user typed; the field may show more (inline completion).
  let typed = '';
  let inline: Inline | null = null;
  let rows: Row[] = $state.raw([]);
  /** Index into rows, or -1: Enter uses the field text (or the inline completion). */
  let selected = $state(-1);
  let showList = $state(false);
  let requestSeq = 0;
  const LIST_ID = 'omnibox-suggestions';

  const url = $derived(ui.nav.url);
  const value = $derived(dirty ? draft : url);
  const parts = $derived(splitUrl(url));
  /** Unfocused and unedited: show the formatted URL (host emphasized) over a transparent input. */
  const formatted = $derived(!focused && !dirty && url !== '');
  const open = $derived(focused && showList && rows.length > 0);

  const security: { icon: IconName; label: string; tone: string } = $derived.by(() => {
    if (url === '') return { icon: 'search', label: '', tone: 'neutral' };
    if (ui.nav.secure) return { icon: 'lock', label: 'Connection is secure', tone: 'neutral' };
    if (isHttp(url)) return { icon: 'info', label: 'Not secure', tone: 'warning' };
    return { icon: 'info', label: 'Page info', tone: 'neutral' };
  });

  // Edits belong to the tab they were typed in; switching tabs discards them.
  let lastActiveId = ui.activeId;
  $effect(() => {
    if (ui.activeId !== lastActiveId) {
      lastActiveId = ui.activeId;
      dirty = false;
      chip = null;
      closeList();
    }
  });

  export function focus(): void {
    input.focus();
    input.select();
  }

  $effect(() => onFocusAddress(focus));

  function onGlobalKeydown(e: KeyboardEvent): void {
    const key = e.key.toLowerCase();
    // Ctrl/Cmd+L (and Alt+D on Windows) in `npm run dev` only: in Veyra the browser process runs the user's own
    // "Focus address bar" keys (KEY-002), wherever the focus is, and sends focusAddress.
    if (import.meta.env.DEV && ((key === 'l' && (e.ctrlKey || e.metaKey) && !e.altKey && !e.shiftKey) || (key === 'd' && e.altKey && !e.ctrlKey && !e.metaKey))) {
      e.preventDefault();
      focus();
    }
  }

  /** Shows |text| in the field; with |selectFrom|, selects from there to the end (the inline completion). */
  function setField(text: string, selectFrom?: number): void {
    draft = text;
    dirty = true;
    input.value = text;
    if (selectFrom !== undefined) input.setSelectionRange(selectFrom, text.length);
    else input.setSelectionRange(text.length, text.length);
  }

  function closeList(): void {
    showList = false;
    selected = -1;
    rows = [];
    inline = null;
    requestSeq++;
  }

  /** Inline completion only extends input typed at the end of the field (not edits in the middle). */
  function caretAtEnd(): boolean {
    return input.selectionStart === input.value.length && input.selectionEnd === input.value.length;
  }

  async function suggest(text: string, allowInline: boolean): Promise<void> {
    const seq = ++requestSeq;
    if (text.trim() === '') {
      closeList();
      return;
    }
    // Drop stale replies: the user kept typing, picked a row or left the field.
    const stale = () => seq !== requestSeq || typed !== text || !focused;
    // Remote suggestions run alongside and are appended when they arrive, so rows under the pointer or the
    // selection never move (OMN-004). The browser process decides whether anything is sent at all (OMN-007).
    const remote = om?.fetchRemote(text, chip?.keyword);
    let merged: Row[] = [];
    let next: Inline | null = null;
    if (!chip) {
      // Keyword mode searches one engine: no tabs, history or inline completion there.
      const tabs = matchTabs(text);
      let history: Row[] = [];
      try {
        const result = await fetchSuggestions(text);
        history = result.history;
        next = result.inline;
      } catch (err) {
        console.warn('[veyra] history.suggest failed', err);
      }
      if (stale()) return;
      const tabUrls = new Set(tabs.map((t) => t.tab.url));
      merged = [...tabs, ...history.filter((h) => h.kind === 'history' && !tabUrls.has(h.url))];
      if (next && merged[0]?.kind === 'tab' && history[0]?.kind === 'history') {
        // The row Enter opens (the inline completion's match) stays on top.
        const top = merged.indexOf(history[0]);
        if (top > 0) merged.unshift(...merged.splice(top, 1));
      }
      // "Search YouTube" (Tab) and a quick answer go first; then commands (OMN-011; ">": only those).
      if (om) merged = om.compose(text, merged);
    }
    rows = merged.slice(0, 10);
    selected = -1;
    showList = true;
    if (allowInline && next && input.value === text && caretAtEnd()) {
      inline = next;
      setField(text + next.completion, text.length);
    } else {
      inline = null;
    }
    const items = await remote;
    if (om && items?.length && !stale()) rows = om.withRemote(rows, items);
  }

  function onInput(e: Event): void {
    const ev = e as InputEvent;
    const text = input.value;
    // Backspace/Delete remove the completion and must not bring it back (OMN-002); so do edits mid-text.
    const deleting = ev.inputType?.startsWith('delete') ?? false;
    const allowInline = !deleting && !ev.isComposing && caretAtEnd();
    // Typing the next character of the shown completion keeps it without waiting for the reply.
    if (allowInline && inline && text.length === typed.length + 1 && text.startsWith(typed)) {
      const c = text.slice(-1);
      if (inline.completion.slice(0, 1).toLowerCase() === c.toLowerCase() && inline.completion.length > 1) {
        inline = { completion: inline.completion.slice(1), url: inline.url };
        typed = text;
        setField(text + inline.completion, text.length);
        selected = -1;
        void suggest(text, true);
        return;
      }
    }
    inline = null;
    typed = text;
    draft = text;
    dirty = true;
    selected = -1;
    void suggest(text, allowInline);
  }

  function pick(index: number, newTab = false): void {
    const row = rows[index];
    if (!row) return;
    if (row.kind === 'keyword') return enterChip(row);
    if (row.kind === 'answer') {
      // The answer goes into the field (to copy or keep editing).
      closeList();
      typed = row.answer;
      return setField(row.answer);
    }
    if (row.kind === 'action') om?.runAction(row);
    else if (row.kind === 'tab') send('tabs.activate', { id: row.tab.id });
    else if (row.kind === 'history') go(row.url, newTab);
    // A search suggestion is always a search (with the engine it came from), even if it looks like an address.
    else if (om) {
      const t = om.suggestionTarget(typed, row.text, chip?.keyword);
      go(t.text, newTab, t.search);
    }
    finish();
  }

  /** Enter: the browser process resolves |text| (keywords, URL or search; OMN-001/006/015). */
  function go(text: string, newTab: boolean, search = false): void {
    if (newTab) send('tabs.new', { url: text, search });
    else send('nav.go', { text, search });
  }

  function enterChip(k: { keyword: string; name: string }): void {
    chip = k;
    typed = '';
    closeList();
    setField('');
  }

  function finish(): void {
    closeList();
    dirty = false;
    chip = null;
    input.blur();
  }

  /** Arrow keys: the field shows the selected row's URL; back at -1 it shows what was typed (plus inline). */
  function moveSelection(delta: number): void {
    if (!open) {
      if (rows.length > 0) showList = true;
      return;
    }
    const n = rows.length;
    let i = selected + delta;
    if (i < -1) i = n - 1;
    if (i >= n) i = -1;
    selected = i;
    const row = rows[i];
    if (row) setField(rowText(row));
    else if (inline) setField(typed + inline.completion, typed.length);
    else setField(typed);
  }

  /** Keyword mode from what was typed ("yt", inline completion shown or not). False if |typed| is no keyword. */
  function enterChipFromTyped(): boolean {
    const k = om?.findKeyword(typed);
    if (!k || input.value.slice(0, input.selectionStart ?? 0) !== typed || input.selectionEnd !== input.value.length) {
      return false;
    }
    enterChip(k);
    return true;
  }

  /** What the field shows while |row| is selected. */
  const rowText = (row: Row): string =>
    row.kind === 'tab' ? row.tab.url : row.kind === 'history' ? row.url : row.kind === 'search' ? row.text : typed;

  async function removeSelected(): Promise<void> {
    const row = rows[selected];
    if (row?.kind !== 'history') return;
    const removed = row.url;
    rows = rows.filter((r) => r !== row);
    selected = Math.min(selected, rows.length - 1);
    const now = rows[selected];
    setField(now ? rowText(now) : typed);
    try {
      await deleteHistoryUrl(removed);
    } catch (err) {
      console.warn('[veyra] history.delete failed', err);
    }
    if (selected === -1) void suggest(typed, false);
  }

  function onKeydown(e: KeyboardEvent): void {
    if (e.isComposing) return;
    if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
      e.preventDefault();
      moveSelection(e.key === 'ArrowDown' ? 1 : -1);
    } else if (e.key === 'Delete' && e.shiftKey && open && selected >= 0) {
      // OMN-009: remove the selected history suggestion.
      e.preventDefault();
      void removeSelected();
    } else if (e.key === 'Enter') {
      e.preventDefault();
      if (open && selected >= 0) {
        pick(selected, e.altKey);
        return;
      }
      const text = input.value;
      if (text.trim() === '') return;
      // OMN-011: ">" runs the top command (plain text never runs one, only a selected row does).
      if (text[0] === '>') return void (rows[0]?.kind === 'action' && pick(0));
      // With the inline completion shown, Enter opens the URL it stands for; otherwise the raw text goes to the
      // browser process, which decides between URL and search (OMN-001/OMN-015). In keyword mode the keyword goes
      // first: "yt cats" is a keyword search there too (OMN-006).
      const target = chip ? `${chip.keyword} ${text.trim()}` : inline && text === typed + inline.completion ? inline.url : text;
      go(target, e.altKey);
      finish();
    } else if (chip && e.key === 'Backspace' && input.selectionStart === 0 && input.selectionEnd === 0) {
      // Backspace at the start of keyword mode leaves it, the keyword back in the field (like Chrome).
      e.preventDefault();
      const text = `${chip.keyword} ${input.value}`.trimEnd();
      chip = null;
      typed = text;
      setField(text);
      void suggest(text, false);
    } else if (!chip && (e.key === 'Tab' || e.key === ' ') && !e.shiftKey && enterChipFromTyped()) {
      // "yt" then Tab (or Space, like Chrome) enters keyword mode (OMN-006).
      e.preventDefault();
    } else if (e.key === 'Escape') {
      e.preventDefault();
      if (open || inline) {
        // First Escape: back to what was typed, list closed.
        const text = typed;
        closeList();
        setField(text);
      } else if (dirty || chip || input.value !== url) {
        dirty = false;
        chip = null;
        input.value = url;
        input.select();
      } else {
        input.blur();
      }
    } else if (e.key === 'Tab' && open && inline && !e.shiftKey) {
      // Tab accepts the inline completion (caret to the end) instead of leaving the field.
      e.preventDefault();
      typed = input.value;
      inline = null;
      input.setSelectionRange(typed.length, typed.length);
      void suggest(typed, false);
    }
  }

  function onMousedown(e: MouseEvent): void {
    // First click selects everything (like other browsers); later clicks place the caret.
    if (!focused && e.button === 0) {
      e.preventDefault();
      focus();
    }
  }
</script>

<svelte:window onkeydown={onGlobalKeydown} />

<div class="omnibox">
  <div class="field" class:focused class:open>
    <span class="security {security.tone}" role={security.label ? 'img' : undefined} aria-label={security.label || undefined} title={security.label || undefined}>
      <Icon name={security.icon} size={14} />
    </span>
    {#if chip}<span class="chip">{chip.name}</span>{/if}
    <div class="text">
      <input
        bind:this={input}
        class:masked={formatted}
        type="text"
        {value}
        placeholder={chipLabel || 'Search or enter address'}
        aria-label={chipLabel || 'Address and search bar'}
        role="combobox"
        aria-autocomplete="both"
        aria-expanded={open}
        aria-controls={LIST_ID}
        aria-activedescendant={open && selected >= 0 ? `${LIST_ID}-${selected}` : undefined}
        autocomplete="off"
        autocapitalize="off"
        spellcheck="false"
        enterkeyhint="go"
        onfocus={() => {
          focused = true;
          loadSuggestions();
          input.select();
        }}
        onblur={() => {
          focused = false;
          closeList();
        }}
        onmousedown={onMousedown}
        oninput={onInput}
        onkeydown={onKeydown}
      />
      {#if formatted}
        <div class="display" aria-hidden="true">
          {#if parts.host}<span class="host">{parts.host}</span><span class="rest">{parts.rest}</span>{:else}<span class="host">{parts.rest}</span>{/if}
        </div>
      {/if}
    </div>
    <!-- RL-001 / PG-006: the reader and reading list buttons (components/readinglist/host.ts mounts them). -->
    <span class="rl" data-readinglist-slot></span>
  </div>
  {#if open && Suggestions}
    <div class="dropdown">
      <Suggestions {rows} {selected} id={LIST_ID} onpick={pick} onhover={(i) => (selected = i)} />
    </div>
  {/if}
</div>

<style>
  .omnibox {
    position: relative;
    z-index: 5;
    /* 6 px under it (UI-001: slimmer top chrome; was 8). */
    margin: 0 var(--space-2) 6px;
  }
  .field {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    height: var(--control-h);
    padding: 0 var(--space-2) 0 10px;
    border-radius: var(--radius-lg);
    background: var(--surface-hover);
    box-shadow: inset 0 0 0 var(--border-w) transparent;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      box-shadow var(--motion-micro) var(--ease-standard);
  }
  .field:hover:not(.focused) {
    background: var(--surface-pressed);
  }
  /* Focused: a sheet with the accent ring and a soft halo. */
  .field.focused {
    background: var(--surface);
    box-shadow:
      inset 0 0 0 1.5px var(--focus-ring),
      0 0 0 3px color-mix(in oklab, var(--focus-ring) 24%, transparent);
  }

  .dropdown {
    position: absolute;
    top: calc(100% + var(--space-1));
    right: 0;
    left: 0;
    max-height: min(480px, calc(100vh - 120px));
    overflow-y: auto;
    border-radius: var(--radius-lg);
    background: var(--surface-raised);
    box-shadow:
      inset 0 0 0 var(--border-w) var(--border-strong),
      var(--shadow-popover);
  }

  .security {
    display: grid;
    place-items: center;
    flex: none;
    color: var(--text-secondary);
  }
  .security.warning {
    color: var(--warning);
  }
  .chip {
    flex: none;
    max-width: 50%;
    padding: 1px var(--space-2);
    overflow: hidden;
    border-radius: var(--radius-sm);
    background: color-mix(in oklab, var(--accent) 16%, transparent);
    color: var(--accent);
    font-size: var(--text-sm);
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .rl {
    display: contents;
  }
  .field.focused .rl {
    display: none;
  }

  .text {
    position: relative;
    flex: 1;
    min-width: 0;
    height: 100%;
  }

  input {
    width: 100%;
    height: 100%;
    padding: 0;
    border: 0;
    outline: none;
    background: transparent;
    font-size: var(--text-md);
    user-select: text;
    cursor: text;
  }
  input::placeholder {
    color: var(--text-secondary);
    opacity: 1;
  }
  input::selection {
    background: color-mix(in oklab, var(--accent) 28%, transparent);
  }
  input.masked {
    color: transparent;
  }

  .display {
    position: absolute;
    inset: 0;
    display: flex;
    align-items: center;
    pointer-events: none;
    white-space: nowrap;
    overflow: hidden;
    font-size: var(--text-md);
  }
  .display .host {
    flex: none;
    max-width: 100%;
    overflow: hidden;
    text-overflow: ellipsis;
    color: var(--text-primary);
  }
  .display .rest {
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    color: var(--text-secondary);
  }
</style>
