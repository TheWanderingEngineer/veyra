<script lang="ts">
  // The name field of a tab being renamed (TAB-014), in the lazy tabExtras chunk: TabList shows it in place of a
  // row's title (F2, double-click on the title, the menu's "Rename tab…"), TabMenu inside the menu for a pinned tile
  // (a tile has no room for it). It opens with the current name (or the page title) selected; Enter or leaving the
  // field keeps the text, Esc cancels. The text is trimmed; empty goes back to the page title (the placeholder shows
  // it), at most 100 characters (the browser cuts to the same). An unchanged page title is not a name.
  import { untrack } from 'svelte';
  import { call, send } from '../lib/store.svelte';
  import type { Tab } from '../lib/types';

  let {
    tab,
    wide = false,
    onDone,
  }: {
    tab: Tab;
    /** In the menu: full width, the menu's field look. */
    wide?: boolean;
    /** The edit ended; `key`: by Enter or Esc (the caller puts the focus back), else by a blur. */
    onDone: (key: boolean) => void;
  } = $props();

  // The page title (what the tab shows when it has no name).
  const page = $derived(tab.pageTitle ?? tab.title);

  let input: HTMLInputElement | undefined = $state();
  // (An effect, not an action: the action helper would land in the sidebar's eager chunk.) Untracked: a new
  // snapshot (the page title changing while typing) must not restart the edit.
  $effect(() => {
    const el = input;
    if (el) return untrack(() => field(el));
  });

  // How long after opening a blur that took the keys out of the sidebar (another native view: the page) does not
  // end the edit: a double-click on another tab's title activates that tab first, and its page takes the keys a
  // moment later (macOS: after the field opened; a lazy tab's browser being created even later). ui.focus
  // {field: true} keeps them in the sidebar from then on and Blink focuses the field again when they come back.
  const STRAY_BLUR_MS = 1500;

  function field(el: HTMLInputElement) {
    let done = false;
    let typed = false;
    const opened = performance.now();
    const hold = (on: boolean) => void call('ui.focus', { field: on }).catch(() => {});
    hold(true);
    const save = (value: string) => {
      const name = value.trim();
      // Nothing changed: no rename (Enter on the page title does not freeze it as a name).
      if (tab.renamed ? name === tab.title : name === page.trim() || name === '') return;
      void send('tabs.rename', { id: tab.id, name });
    };
    const finish = (value: string | null, key: boolean) => {
      if (done) return;
      done = true;
      hold(false);
      if (value !== null) save(value);
      onDone(key);
    };
    el.value = tab.renamed ? tab.title : page;
    el.focus();
    el.select();
    el.oninput = () => (typed = true);
    el.onkeydown = (e) => {
      if (e.key !== 'Enter' && e.key !== 'Escape') return;
      e.preventDefault();
      e.stopPropagation(); // Not the menu's Esc (closes it) nor the row's keys.
      finish(e.key === 'Enter' ? el.value : null, true);
    };
    el.onblur = () => {
      // The page took the keys right after the field opened (see STRAY_BLUR_MS): not the user leaving the field.
      if (!typed && !document.hasFocus() && performance.now() - opened < STRAY_BLUR_MS) return;
      finish(el.value, false);
    };
    // Removed while editing (the menu closed by a click elsewhere, the tab moved): keep the text like a blur.
    return () => {
      if (!done) {
        done = true;
        hold(false);
        save(el.value);
      }
    };
  }
</script>

<input
  class="name-edit"
  class:wide
  type="text"
  maxlength="100"
  spellcheck="false"
  autocomplete="off"
  data-act="edit"
  aria-label="Tab name (empty for the page title)"
  placeholder={page || 'Page title'}
  bind:this={input}
/>

<style>
  /* In a row: where the title was, one line inside the row (the speaker and close button keep their places). */
  .name-edit {
    flex: 1;
    min-width: 0;
    height: 24px;
    padding: 0 6px;
    border: 0;
    border-radius: var(--radius-sm);
    outline: none;
    /* The focus halo (docs/design/REDESIGN.md, "Controls"): a 1.5 px ring and a soft 3 px glow. */
    box-shadow:
      inset 0 0 0 1.5px var(--focus-ring),
      0 0 0 3px color-mix(in oklab, var(--focus-ring) 24%, transparent);
    background: var(--surface);
    color: var(--text-primary);
    font: inherit;
    user-select: text;
  }
  .name-edit::placeholder {
    color: var(--text-secondary);
  }
  .wide {
    width: 100%;
    height: var(--control-h);
    padding: 0 var(--space-2);
    border-radius: var(--radius-md);
  }
  @media (forced-colors: active) {
    .name-edit {
      outline: 2px solid Highlight;
      box-shadow: none;
    }
  }
</style>
