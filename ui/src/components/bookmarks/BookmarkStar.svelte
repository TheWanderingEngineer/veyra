<script lang="ts">
  // Star toggle for the active page (BMK-001). Only the button and the bookmarks.lookup state are in the sidebar's
  // startup bundle; the editor (name + folder, BookmarkEditor.svelte) is a lazy chunk loaded on first use, so the
  // star costs almost nothing until someone bookmarks a page. Data: bookmarks.lookup, .add (docs/bridge/
  // bookmarks.md); Ctrl+D arrives as bookmarks.editRequested. The editor positions itself below this element.
  import { call, onFeatureEvent, ui } from '../../lib/store.svelte';

  /** What the star and the editor need of a bookmark (the editor validates the rest itself). */
  interface Starred {
    id: number;
    parentId: number;
    title: string;
  }

  const url = $derived(ui.nav.url);
  let item: Starred | null = $state.raw(null);
  let allIds: number[] = $state.raw([]); // Every bookmark of the URL (it may be bookmarked in several folders).
  let bookmarkable = $state(false);
  let open = $state(false);
  let Editor = $state.raw<typeof import('./BookmarkEditor.svelte').default | null>(null);
  let root: HTMLElement;

  const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null;
  /** The reply's live bookmarks (untrusted: entries without a positive id are dropped). */
  function parseItems(v: unknown): Starred[] {
    if (!Array.isArray(v)) return [];
    return v.flatMap((n) =>
      isObj(n) && Number.isInteger(n.id) && (n.id as number) > 0
        ? [{ id: n.id as number, parentId: Number.isInteger(n.parentId) ? (n.parentId as number) : 0, title: typeof n.title === 'string' ? n.title : '' }]
        : [],
    );
  }

  /** Looks up the current URL; resolves with the first bookmark for it (or null). */
  async function lookup(): Promise<Starred | null> {
    const target = url;
    if (!target) {
      bookmarkable = false;
      return (item = null);
    }
    try {
      const reply = await call('bookmarks.lookup', { url: target });
      if (target !== url) return item; // Navigated meanwhile; a newer lookup is running.
      bookmarkable = isObj(reply) && reply.bookmarkable === true;
      const items = parseItems(isObj(reply) ? reply.items : null);
      allIds = items.map((n) => n.id);
      item = items[0] ?? null;
    } catch {
      bookmarkable = false;
      item = null;
    }
    return item;
  }

  $effect(() => {
    void url;
    void ui.connected; // The bridge connects after the sidebar mounted.
    open = false;
    void lookup();
  });

  $effect(() => onFeatureEvent('bookmarks.changed', () => void lookup()));
  // Ctrl+D (the browser already added the bookmark if needed): show the editor for it.
  $effect(() =>
    onFeatureEvent('bookmarks.editRequested', (data) => {
      void lookup().then((n) => {
        if (n && n.id === data.id) void showEditor();
      });
    }),
  );

  async function showEditor() {
    Editor ??= (await import('./BookmarkEditor.svelte')).default;
    open = true;
  }

  async function toggle() {
    if (open) return void (open = false); // The editor saves its edits when it closes.
    if (!item) {
      const title = ui.tabs.find((t) => t.id === ui.activeId)?.title ?? '';
      // No parentId: the browser picks the default folder (the bookmarks bar while it is shown, TB-004).
      if (!(await call('bookmarks.add', { url, title }).then(() => true, () => false))) return;
      await lookup();
    }
    if (item) void showEditor();
  }

  function onFocusOut(e: FocusEvent) {
    // Clicking outside closes the editor (and keeps the edits).
    if (open && !(e.relatedTarget instanceof Node && root.contains(e.relatedTarget))) open = false;
  }
</script>

<div class="bm-star" bind:this={root} onfocusout={onFocusOut}>
  <button
    class="icon-button"
    class:on={!!item}
    type="button"
    aria-label={item ? 'Edit bookmark' : 'Bookmark this page'}
    aria-pressed={!!item}
    aria-expanded={open}
    title={item ? 'Edit bookmark (Ctrl+D)' : 'Bookmark this page (Ctrl+D)'}
    disabled={!bookmarkable}
    onclick={toggle}
  >
    <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true">
      <path d="M12 3.8l2.5 5.1 5.6.8-4.05 3.95.96 5.6L12 16.6l-5.01 2.65.96-5.6L3.9 9.7l5.6-.8z" />
    </svg>
  </button>
  {#if open && item && Editor}
    <Editor {item} ids={allIds} onclose={() => (open = false)} />
  {/if}
</div>

<style>
  .bm-star {
    position: relative;
    flex: none;
  }
  .on {
    color: var(--accent);
  }
  .on path {
    fill: currentColor;
  }
</style>
