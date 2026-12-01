<script lang="ts">
  // Bookmark manager, veyra://bookmarks/ (BMK-003): folder tree, item list with multi-select, search, add/edit,
  // move (drag-and-drop, "Move to", Alt+Up/Down), sort, delete with undo and the "Recently deleted" view.
  // All data comes from the bookmarks feature (docs/bridge/bookmarks.md); replies are validated in model.ts.
  import { tick } from 'svelte';
  import BmIcon, { type BmIconName } from '../../components/bookmarks/BmIcon.svelte';
  import {
    OTHER_ID,
    BAR_ID,
    displayTitle,
    field,
    parseNode,
    parseNodes,
    parseTree,
    monogram,
    shortUrl,
    type BookmarkNode,
    type TreeNode,
  } from '../../components/bookmarks/model';
  import { connectPage } from '../../lib/page-bridge';
  import { toast, toasts } from '../../lib/toast';
  import StatePanel from '../../components/feedback/StatePanel.svelte';
  import { GLYPH } from '../../components/feedback/glyphs';
  import EditDialog, { type DialogResult, type DialogState } from './EditDialog.svelte';
  import { selectModule } from './select';

  const bridge = connectPage(async (cmd, args) => (await import('./dev-mock')).handle(cmd, args));
  const call = (cmd: string, args: Record<string, unknown> = {}) => bridge.call(`bookmarks.${cmd}`, args);

  type View = { kind: 'folder'; id: number } | { kind: 'search'; query: string } | { kind: 'deleted' };
  type Where = 'before' | 'after' | 'into';

  // Reload keeps the place: #<folder id> or #deleted.
  const hashId = Number(location.hash.slice(1));
  let lastFolder = Number.isInteger(hashId) && hashId > 0 ? hashId : OTHER_ID;
  let view = $state.raw<View>((location.hash === '#deleted' ? { kind: 'deleted' } : { kind: 'folder', id: lastFolder }) as View);
  let tree: TreeNode[] = $state.raw([]);
  let items: BookmarkNode[] = $state.raw([]);
  let path: BookmarkNode[] = $state.raw([]);
  let folder: BookmarkNode | null = $state.raw(null);
  let selected: number[] = $state.raw([]);
  let cursor = $state(0);
  let anchor = -1;
  let expanded: Record<number, boolean> = $state({ [BAR_ID]: true, [OTHER_ID]: true });
  let query = $state('');
  /** The tree or the open view could not be loaded. Failed actions are toasts (UI-031). */
  let error = $state('');
  let dialog: DialogState | null = $state.raw(null);
  let drop: { id: number; where: Where } | null = $state.raw(null);
  let dragIds: number[] = [];
  let refocus = -1; // Row to focus once the list reloads (keyboard reorder).

  const selection = $derived(items.filter((n) => selected.includes(n.id)));
  const ids = $derived(selection.map((n) => n.id));
  const folderId = $derived(view.kind === 'folder' ? view.id : 0);
  const visible = $derived.by(() => {
    const out: { n: TreeNode; depth: number }[] = [];
    const walk = (nodes: TreeNode[], depth: number) => {
      for (const n of nodes) {
        out.push({ n, depth });
        if (expanded[n.id]) walk(n.children, depth + 1);
      }
    };
    walk(tree, 0);
    return out;
  });
  const heading = $derived(
    view.kind === 'deleted' ? 'Recently deleted' : view.kind === 'search' ? `Results for “${view.query}”` : folder ? displayTitle(folder) : '',
  );
  const plural = (n: number, what = 'item') => `${n} ${what}${n === 1 ? '' : 's'}`;
  const message = (e: unknown) => (e instanceof Error ? e.message : String(e));

  // Toolbar: [label, icon, action, enabled] for the current view and selection.
  type Action = [string, BmIconName | null, () => unknown, boolean];
  const actions: Action[] = $derived(
    view.kind === 'deleted'
      ? [
          ['Restore', 'restore', restore, ids.length > 0],
          ['Delete forever', 'trash', () => (dialog = { mode: 'purge', ids }), ids.length > 0],
        ]
      : [
          ...((view.kind === 'folder'
            ? [
                ['Bookmark', 'plus', () => (dialog = { mode: 'add', type: 'url', parentId: folderId }), true],
                ['Folder', 'folder', () => (dialog = { mode: 'add', type: 'folder', parentId: folderId }), true],
              ]
            : []) as Action[]),
          ['Open', null, () => open(selection), selection.some((n) => n.type === 'url')],
          ['Edit', null, edit, ids.length === 1],
          ['Move to…', null, () => (dialog = { mode: 'move', ids }), ids.length > 0],
          ['Delete', 'trash', remove, ids.length > 0],
        ],
  );

  async function loadView() {
    const v = view;
    let r: unknown;
    try {
      r = await call(v.kind === 'folder' ? 'children' : v.kind === 'search' ? 'search' : 'deleted', v.kind === 'folder' ? { id: v.id } : v.kind === 'search' ? { query: v.query, limit: 500 } : {});
    } catch (e) {
      // A folder deleted meanwhile (another window): show Other bookmarks.
      if (v.kind === 'folder' && v.id !== OTHER_ID && v === view) openFolder(OTHER_ID);
      else throw e;
      return;
    }
    if (v !== view) return;
    folder = parseNode(field(r, 'folder'));
    path = parseNodes(field(r, 'path'));
    for (const a of path) expanded[a.id] = true;
    const next = parseNodes(field(r, 'items'));
    items = next;
    selected = selected.filter((id) => next.some((n) => n.id === id));
    cursor = Math.min(cursor, Math.max(0, next.length - 1));
    if (refocus >= 0) focusRow(refocus);
    refocus = -1;
  }

  /** False until the first refresh answered (UI-009: a loading state instead of an "empty" flash). */
  let loaded = $state(false);

  async function refresh() {
    try {
      const [t] = await Promise.all([call('tree', { foldersOnly: true }), loadView()]);
      tree = parseTree(field(t, 'roots'));
      error = '';
    } catch (e) {
      error = message(e);
    } finally {
      loaded = true;
    }
  }

  let refreshTimer: ReturnType<typeof setTimeout> | undefined;
  bridge.subscribe((e) => {
    if (e.event !== 'bookmarks.changed') return;
    clearTimeout(refreshTimer);
    refreshTimer = setTimeout(refresh, 30);
  });
  void refresh();

  function setView(v: View, hash = location.hash) {
    view = v;
    selected = [];
    cursor = 0;
    anchor = -1;
    history.replaceState(null, '', hash);
    loadView().catch((e: unknown) => (error = message(e)));
  }

  function openFolder(id: number) {
    lastFolder = id;
    query = '';
    setView({ kind: 'folder', id }, `#${id}`);
  }

  let searchTimer: ReturnType<typeof setTimeout> | undefined;
  function onSearch(e: Event & { currentTarget: HTMLInputElement }) {
    query = e.currentTarget.value;
    clearTimeout(searchTimer);
    searchTimer = setTimeout(() => {
      const q = query.trim();
      if (q) setView({ kind: 'search', query: q });
      else if (view.kind === 'search') openFolder(lastFolder);
    }, 150);
  }

  // ---- Toasts with undo (UI-031, lib/toast.ts) ------------------------------------------------------------
  /** The toast whose Undo Ctrl+Z presses while it is shown. */
  let undoToast = 0;
  function notify(text: string, undo?: () => Promise<unknown>) {
    const id = toast(text, undo && { action: { label: 'Undo', run: () => run(undo) } });
    if (undo) undoToast = id;
  }

  // ---- Actions ----------------------------------------------------------------------------------------------
  async function run(fn: () => Promise<unknown>) {
    try {
      await fn();
      if (bridge.mock) void refresh();
    } catch (e) {
      toast(message(e), { kind: 'error' });
    }
  }

  /** Undo for changes inside the open folder: put its children back in the order shown before the change. */
  function orderSnapshot() {
    const id = folderId;
    const order = items.map((n) => n.id);
    return id && order.length ? () => call('move', { ids: order, parentId: id, index: 0 }) : undefined;
  }

  function move(moved: number[], parentId: number, index = -1) {
    const back = orderSnapshot();
    return run(async () => {
      await call('move', { ids: moved, parentId, index });
      notify(`Moved ${plural(moved.length)}`, back);
    });
  }

  function nudge(dir: number) {
    const n = items[cursor];
    const to = cursor + dir;
    if (!n || !folderId || to < 0 || to >= items.length) return;
    selected = [n.id];
    cursor = anchor = to;
    refocus = to;
    void move([n.id], folderId, dir < 0 ? to : to + 1);
  }

  function remove() {
    const gone = ids;
    if (gone.length && view.kind !== 'deleted') {
      void run(async () => {
        const removed = field(await call('remove', { ids: gone }), 'removed');
        const back = Array.isArray(removed) ? removed.filter((v) => Number.isInteger(v) && v > 0) : [];
        notify(`Deleted ${plural(gone.length)}`, back.length ? () => call('restore', { ids: back }) : undefined);
      });
    }
  }

  function restore() {
    const back = ids;
    void run(async () => {
      await call('restore', { ids: back });
      notify(`Restored ${plural(back.length)}`);
    });
  }

  function sort(by: string) {
    const back = orderSnapshot();
    if (by && folderId) void run(() => call('sort', { id: folderId, by }).then(() => notify('Folder sorted', back)));
  }

  function open(nodes: BookmarkNode[], where = 'tab') {
    const urls = nodes.filter((n) => n.type === 'url').map((n) => n.id).slice(0, 100);
    if (urls.length) void run(() => call('open', { ids: urls, where }));
  }

  function activate(n: BookmarkNode | undefined, e: KeyboardEvent | MouseEvent) {
    if (!n) return;
    if (view.kind === 'deleted') restore();
    else if (n.type === 'folder') openFolder(n.id);
    else open([n], e.shiftKey ? 'window' : e.ctrlKey || e.metaKey ? 'background' : 'tab');
  }

  async function edit() {
    const node = selection[0];
    if (selection.length !== 1 || !node || view.kind === 'deleted') return;
    // The address-bar keyword (OMN-006) is shown and edited in the same dialog.
    let keyword = '';
    if (node.type === 'url') {
      try {
        const reply = await call('keywords');
        const items = reply && typeof reply === 'object' && Array.isArray((reply as { items?: unknown }).items) ? (reply as { items: unknown[] }).items : [];
        const hit = items.find((k): k is { id: number; keyword: string } => typeof k === 'object' && k !== null && (k as { id?: unknown }).id === node.id);
        keyword = typeof hit?.keyword === 'string' ? hit.keyword.slice(0, 32) : '';
      } catch {
        // Older backend or dev mock without keywords: the field starts empty.
      }
    }
    dialog = { mode: 'edit', node, keyword };
  }

  async function submitDialog(r: DialogResult): Promise<string | null> {
    const d = dialog;
    try {
      if (d?.mode === 'add' || d?.mode === 'edit') {
        const isUrl = d.mode === 'add' ? d.type === 'url' : d.node.type === 'url';
        // Checked before anything is written, so a bad keyword never leaves a half-saved bookmark.
        if (isUrl && r.keyword && !/^[a-z0-9._-]{1,32}$/.test(r.keyword)) {
          return 'Keyword: letters, digits, ".", "-" or "_" (up to 32).';
        }
        const args: Record<string, unknown> = d.mode === 'add' ? { type: d.type, parentId: d.parentId } : { id: d.node.id };
        args.title = r.title;
        if (isUrl) args.url = r.url;
        const reply = await call(d.mode === 'add' ? 'add' : 'update', args);
        const id = field(reply, 'id');
        if (Number.isInteger(id)) selected = [id as number];
        const target = d.mode === 'edit' ? d.node.id : id;
        if (isUrl && Number.isInteger(target) && r.keyword !== (d.mode === 'edit' ? d.keyword : '')) {
          try {
            await call('setKeyword', { id: target, keyword: r.keyword });
          } catch (e) {
            const text = message(e);
            return text.includes('(409)')
              ? 'Another bookmark already has this keyword.'
              : 'Keyword: letters, digits, ".", "-" or "_" (up to 32), not a local host name.';
          }
        }
      } else if (d?.mode === 'move') {
        await call('move', { ids: d.ids, parentId: r.folderId, index: -1 });
        notify(`Moved ${plural(d.ids.length)}`);
      } else if (d) {
        await call('purge', { ids: d.ids });
        notify(`Deleted ${plural(d.ids.length)} forever`);
      }
      if (bridge.mock) void refresh(); // The dev mock sends no bookmarks.changed.
      return null;
    } catch (e) {
      const text = message(e);
      return text.includes('(400)') ? 'Check the URL: only web, file and FTP addresses can be bookmarked.' : text;
    }
  }

  // ---- Selection and keyboard (list) ----------------------------------------------------------------------
  function focusRow(i: number) {
    void tick().then(() => document.querySelector<HTMLElement>(`.items [data-i="${i}"]`)?.focus());
  }
  function selectOnly(i: number) {
    cursor = anchor = i;
    selected = items[i] ? [items[i].id] : [];
  }
  function toggle(i: number) {
    const id = items[i]?.id;
    cursor = anchor = i;
    if (id) selected = selected.includes(id) ? selected.filter((x) => x !== id) : [...selected, id];
  }
  function extend(i: number) {
    cursor = i;
    if (anchor < 0) anchor = i;
    selected = items.slice(Math.min(anchor, i), Math.max(anchor, i) + 1).map((n) => n.id);
  }
  function onRowClick(e: MouseEvent, i: number) {
    if (e.shiftKey) extend(i);
    else if (e.ctrlKey || e.metaKey) toggle(i);
    else selectOnly(i);
  }

  function onListKey(e: KeyboardEvent) {
    const n = items.length;
    const mod = e.ctrlKey || e.metaKey;
    const k = e.key;
    if (k === 'ArrowDown' || k === 'ArrowUp' || k === 'Home' || k === 'End') {
      if (e.altKey && k.startsWith('Arrow')) nudge(k === 'ArrowUp' ? -1 : 1);
      else {
        const j = k === 'Home' ? 0 : k === 'End' ? n - 1 : Math.max(0, Math.min(n - 1, cursor + (k === 'ArrowDown' ? 1 : -1)));
        if (e.shiftKey) extend(j);
        else if (mod) cursor = j;
        else selectOnly(j);
        focusRow(j);
      }
    } else if (k === ' ') toggle(cursor);
    else if (k === 'Enter') activate(items[cursor], e);
    else if (k === 'Delete') {
      if (view.kind !== 'deleted') remove();
      else if (ids.length) dialog = { mode: 'purge', ids };
    } else if (k === 'F2') edit();
    else if (k === 'Backspace' && path.length) openFolder(path[path.length - 1]!.id);
    else if (mod && k.toLowerCase() === 'a') selected = items.map((x) => x.id);
    else return;
    e.preventDefault();
  }

  function onWindowKey(e: KeyboardEvent) {
    if (!(e.ctrlKey || e.metaKey)) return;
    const k = e.key.toLowerCase();
    const typing = e.target instanceof HTMLInputElement || e.target instanceof HTMLSelectElement || dialog;
    if (k === 'z' && !typing && toasts.has(undoToast)) toasts.act(undoToast);
    else if (k === 'f') document.getElementById('bm-search')?.focus();
    else return;
    e.preventDefault();
  }

  // ---- Tree keyboard (selection follows focus) -------------------------------------------------------------
  function onTreeKey(e: KeyboardEvent, i: number) {
    const n = visible[i]!.n;
    const open = n.children.length > 0 && expanded[n.id];
    let to = -1;
    switch (e.key) {
      case 'ArrowDown': to = i + 1; break;
      case 'ArrowUp': to = i - 1; break;
      case 'Home': to = 0; break;
      case 'End': to = visible.length - 1; break;
      case 'ArrowRight':
        if (open) to = i + 1;
        else expanded[n.id] = true;
        break;
      case 'ArrowLeft':
        if (open) expanded[n.id] = false;
        else to = visible.findIndex((x) => x.n.id === n.parentId);
        break;
      case 'Enter':
      case ' ':
        openFolder(n.id);
        break;
      default:
        return;
    }
    e.preventDefault();
    const target = visible[to]?.n.id;
    if (target) {
      openFolder(target);
      queueMicrotask(() => document.querySelector<HTMLElement>(`[role=tree] [data-id="${target}"]`)?.focus());
    }
  }

  // ---- Drag and drop ---------------------------------------------------------------------------------------
  function onDragStart(e: DragEvent, i: number) {
    if (view.kind === 'deleted') return e.preventDefault();
    if (!selected.includes(items[i]!.id)) selectOnly(i);
    dragIds = ids;
    e.dataTransfer?.setData('text/x-veyra-bookmarks', JSON.stringify(dragIds));
  }
  function onDragOver(e: DragEvent, n: BookmarkNode, row: boolean) {
    if (!dragIds.length || (row && !folderId)) return;
    const r = (e.currentTarget as HTMLElement).getBoundingClientRect();
    const y = (e.clientY - r.top) / r.height;
    const where: Where = !row || (n.type === 'folder' && y > 0.25 && y < 0.75) ? 'into' : y < 0.5 ? 'before' : 'after';
    if (where === 'into' && dragIds.includes(n.id)) return;
    e.preventDefault();
    drop = { id: n.id, where };
  }
  function onDrop(e: DragEvent, n: BookmarkNode) {
    e.preventDefault();
    const d = drop;
    const moved = dragIds;
    endDrag();
    if (d?.id !== n.id) return;
    if (d.where === 'into') void move(moved, n.id);
    else void move(moved, folderId, n.index + (d.where === 'after' ? 1 : 0));
  }
  function endDrag() {
    dragIds = [];
    drop = null;
  }
  const dropAt = (id: number) => (drop?.id === id ? drop.where : undefined);

  function meta(n: BookmarkNode) {
    const what = n.type === 'folder' ? plural(n.childCount) : shortUrl(n.url);
    return n.deleted ? `${what} · deleted ${new Date(n.deleted).toLocaleDateString()}` : what;
  }
</script>

<svelte:window onkeydown={onWindowKey} />

<header>
  <div class="bar">
    <h1>Bookmarks</h1>
    <label class="search field">
      <BmIcon name="search" />
      <input id="bm-search" type="search" placeholder="Search bookmarks" aria-label="Search bookmarks" value={query} oninput={onSearch} maxlength="512" />
    </label>
  </div>
</header>

<div class="app">
  <nav aria-label="Folders">
    <ul role="tree" aria-label="Bookmark folders">
      {#each visible as v, i (v.n.id)}
        <li
          role="treeitem"
          aria-level={v.depth + 1}
          aria-selected={v.n.id === folderId}
          aria-expanded={v.n.children.length ? !!expanded[v.n.id] : undefined}
          tabindex={v.n.id === folderId || (!folderId && !i) ? 0 : -1}
          data-id={v.n.id}
          data-depth={Math.min(v.depth, 10)}
          data-drop={dropAt(v.n.id)}
          onclick={() => openFolder(v.n.id)}
          onkeydown={(e) => onTreeKey(e, i)}
          ondragover={(e) => onDragOver(e, v.n, false)}
          ondragleave={() => (drop = null)}
          ondrop={(e) => onDrop(e, v.n)}
        >
          <!-- svelte-ignore a11y_click_events_have_key_events, a11y_no_static_element_interactions -->
          <span
            class="twisty"
            class:open={expanded[v.n.id]}
            class:none={!v.n.children.length}
            onclick={(e) => {
              e.stopPropagation();
              expanded[v.n.id] = !expanded[v.n.id];
            }}><BmIcon name="chevron" size={14} /></span
          >
          <BmIcon name="folder" />
          <span class="label">{displayTitle(v.n)}</span>
        </li>
      {/each}
    </ul>
    <button class="deleted-link" aria-current={view.kind === 'deleted'} onclick={() => setView({ kind: 'deleted' }, '#deleted')}>
      <BmIcon name="trash" /> Recently deleted
    </button>
  </nav>

  <main>
    <h2>{heading}</h2>

    <div class="toolbar" role="toolbar" aria-label="Bookmark actions">
      {#each actions as [label, icon, fn, enabled] (label)}
        <button class="button ghost small" onclick={fn} disabled={!enabled}>
          {#if icon}<BmIcon name={icon} />{/if}
          {label}
        </button>
      {/each}
      {#if folderId}
        <div class="sort">
          <BmIcon name="sort" />
          <!-- An action menu: it always shows "Sort…" again. -->
          {#await selectModule then { default: Select }}
            <Select
              quiet
              label="Sort this folder"
              placeholder="Sort…"
              value=""
              options={[
                { value: 'title', label: 'By name' },
                { value: 'url', label: 'By address' },
                { value: 'newest', label: 'Newest first' },
                { value: 'oldest', label: 'Oldest first' },
              ]}
              onchange={(by) => {
                sort(by);
                return false;
              }}
            />
          {/await}
        </div>
      {/if}
      <span class="hint" aria-live="polite">
        {ids.length > 1 ? `${ids.length} selected` : view.kind === 'deleted' ? 'Items are kept for 30 days.' : ''}
      </span>
    </div>

    <!-- A failed refresh over items already shown; an empty view that failed is the error state below (UI-009). -->
    {#if error && items.length}<p class="err" role="alert">{error}</p>{/if}

    {#if items.length}
      <ul class="items card" role="listbox" aria-multiselectable="true" aria-label={heading}>
        {#each items as n, i (n.id)}
          <li
            role="option"
            aria-selected={selected.includes(n.id)}
            tabindex={i === cursor ? 0 : -1}
            data-i={i}
            data-drop={dropAt(n.id)}
            draggable={view.kind !== 'deleted'}
            onclick={(e) => onRowClick(e, i)}
            ondblclick={(e) => activate(n, e)}
            onfocus={() => (cursor = i)}
            onkeydown={onListKey}
            ondragstart={(e) => onDragStart(e, i)}
            ondragover={(e) => onDragOver(e, n, true)}
            ondragleave={() => (drop = null)}
            ondrop={(e) => onDrop(e, n)}
            ondragend={endDrag}
          >
            {#if n.type === 'folder'}
              <span class="ico"><BmIcon name="folder" /></span>
            {:else}
              {@const [letter, tint] = monogram(n.url, n.title)}
              <span class="ico letter mono-{tint}">{letter}</span>
            {/if}
            <span class="t">{displayTitle(n)}</span>
            <span class="meta">{meta(n)}</span>
          </li>
        {/each}
      </ul>
    {:else if !loaded}
      <StatePanel kind="loading" title="Loading bookmarks…" />
    {:else if error}
      <StatePanel kind="error" title="Bookmarks could not be loaded" text={error} action={{ label: 'Try again', run: refresh }} />
    {:else if view.kind === 'deleted'}
      <StatePanel glyph={GLYPH.trash} title="Nothing was deleted in the last 30 days" text="Deleted bookmarks and folders stay here for 30 days." />
    {:else if view.kind === 'search'}
      <StatePanel glyph={GLYPH.search} title="No bookmarks match “{view.query}”" text="Search looks at names and addresses." />
    {:else}
      <StatePanel
        glyph={GLYPH.folder}
        title="This folder is empty"
        text="Drag bookmarks here, or add one."
        action={{ label: 'Add bookmark', run: () => (dialog = { mode: 'add', type: 'url', parentId: folderId }) }}
      />
    {/if}
  </main>
</div>

{#if dialog}
  <EditDialog state={dialog} {tree} onsubmit={submitDialog} onclose={() => (dialog = null)} />
{/if}

<style>
  /* The page frame (shared look with history and downloads): a translucent bar that blurs what scrolls under it,
     with a hairline that appears only once something does. Here the column holds the folder tree and the list. */
  header {
    position: sticky;
    top: 0;
    z-index: 2;
    background: color-mix(in oklab, var(--bg) 78%, transparent);
    backdrop-filter: blur(20px);
  }
  header::after {
    content: '';
    position: absolute;
    inset: auto 0 0;
    height: 1px;
    background: var(--border);
    opacity: 0;
    animation: edge linear both;
    animation-timeline: scroll();
    animation-range: 0 24px;
  }
  @keyframes -global--global-edge {
    to {
      opacity: 1;
    }
  }
  h1 {
    margin: 0 auto 0 0;
    font-size: var(--text-4xl);
    line-height: 1.2;
  }
  nav {
    position: sticky;
    top: 64px;
    max-height: calc(100vh - 64px);
    overflow: auto;
    padding: var(--space-4) 0;
  }
  ul {
    margin: 0;
    padding: 0;
    list-style: none;
  }
  [role='treeitem'] :global(svg),
  .deleted-link :global(svg) {
    flex: none;
    color: var(--text-secondary);
  }
  :is([role='treeitem'][aria-selected='true'], .deleted-link[aria-current='true']) :global(svg) {
    color: var(--accent);
  }

  main {
    min-width: 0;
    padding: var(--space-4) 0 var(--space-6);
  }
  h2 {
    margin: 0;
    font-size: var(--text-2xl);
    font-weight: var(--weight-semibold);
    line-height: 32px;
    letter-spacing: -0.01em;
  }
  .sort :global(.vc-select) {
    height: 100%;
    padding-left: var(--space-1);
    font-weight: var(--weight-medium);
  }
  .button :global(svg) {
    margin-left: -2px;
    color: var(--text-secondary);
  }
  .button:disabled :global(svg) {
    color: inherit;
  }

  /* UI-009 states in the display voice, the loading ring stepped (no endless smooth motion). */
  main :global(.state:not(.compact)) {
    padding-top: 10vh;
  }
  main :global(.state .title) {
    font-size: var(--text-3xl);
    font-feature-settings: var(--font-display-features);
    letter-spacing: -0.02em;
  }
  main :global(.state .spinner) {
    animation-timing-function: steps(12);
  }

  @media (max-width: 720px) {
    nav {
      position: static;
      max-height: 30vh;
      padding-bottom: var(--space-2);
      border-bottom: var(--border-w) solid var(--border);
    }
  }
  /* Page-only class names, written global to keep the page within its CSS budget (Svelte's scoping hash costs
     15-23 bytes per selector); none of them is used by a component on this page. */
  :global {
    .bar,
    .app {
      max-width: 1160px;
      margin: 0 auto;
      padding: 0 var(--space-6);
    }
    .bar {
      display: flex;
      align-items: center;
      gap: var(--space-3);
      height: 64px;
    }
    .search {
      display: flex;
      flex: 0 1 300px;
      align-items: center;
      gap: var(--space-2);
      min-width: 0;
      color: var(--text-secondary);
      cursor: text;
    }
    .search input {
      flex: 1;
      min-width: 0;
      height: 100%;
      border: 0;
      outline: none;
      background: none;
    }
  
    .app {
      display: grid;
      grid-template-columns: 232px minmax(0, 1fr);
      gap: var(--space-6);
      align-items: start;
    }
    [role='tree'] {
      display: grid;
      gap: 2px;
    }
    [role='treeitem'],
    .deleted-link {
      display: flex;
      align-items: center;
      gap: 6px;
      width: 100%;
      height: var(--row-h);
      padding: 0 var(--space-2) 0 calc(4px + var(--d, 0) * 16px);
      border: 0;
      border-radius: var(--radius-md);
      background: transparent;
      color: var(--text-primary);
      font-size: var(--text-md);
      text-align: left;
      cursor: default;
      transition: background-color var(--motion-micro) var(--ease-out);
    }
    [data-depth='1'] { --d: 1; }
    [data-depth='2'] { --d: 2; }
    [data-depth='3'] { --d: 3; }
    [data-depth='4'] { --d: 4; }
    [data-depth='5'] { --d: 5; }
    [data-depth='6'] { --d: 6; }
    [data-depth='7'] { --d: 7; }
    [data-depth='8'] { --d: 8; }
    [data-depth='9'] { --d: 9; }
    [data-depth='10'] { --d: 10; }
    [role='treeitem']:hover,
    .deleted-link:hover,
    .items [role='option']:hover {
      background: var(--surface-hover);
      transition-duration: var(--motion-instant);
    }
    /* Where you are: a sheet lifted off the window, like the active tab. */
    [role='treeitem'][aria-selected='true'],
    .deleted-link[aria-current='true'] {
      background: var(--tab-active);
      box-shadow: var(--rim), var(--shadow-1);
      font-weight: var(--weight-medium);
    }
    [role='treeitem']:focus-visible,
    .items [role='option']:focus-visible {
      outline-offset: 0;
    }
    .deleted-link {
      gap: var(--space-2);
      margin-top: var(--space-4);
      padding-left: 26px;
    }
    .label,
    .t,
    .meta {
      overflow: hidden;
      text-overflow: ellipsis;
      white-space: nowrap;
    }
    .twisty {
      display: grid;
      place-items: center;
      flex: none;
      width: 20px;
      height: 20px;
      border-radius: var(--radius-sm);
      transition: rotate var(--motion-standard) var(--ease-spring);
    }
    .twisty:hover {
      background: var(--surface-hover);
    }
    .twisty.open {
      rotate: 90deg;
    }
    .twisty.none {
      visibility: hidden;
    }
    .toolbar {
      display: flex;
      flex-wrap: wrap;
      align-items: center;
      gap: 2px;
      margin: var(--space-2) 0 var(--space-3) -10px;
    }
    .sort {
      display: inline-flex;
      align-items: center;
      height: 28px;
      margin-left: var(--space-1);
      padding-left: var(--space-2);
      border-left: var(--border-w) solid var(--border);
      color: var(--text-secondary);
      font-size: var(--text-sm);
    }
    .toolbar .hint {
      margin-left: auto;
      color: var(--text-secondary);
      font-size: var(--text-sm);
      font-variant-numeric: tabular-nums;
    }
  
    /* Kit fix-ups. page.css's `button { font: inherit; color: inherit }` outranks kit.css's :where() rules, and the
       finishes raise every neutral .button, ghost ones included (proposed: .ghost in finish.css's :not() list; the
       doubled .toolbar outranks that rule, which loads later). Delete once those land. */
    .button {
      font-size: var(--text-sm);
      font-weight: var(--weight-medium);
    }
    .button:disabled {
      color: var(--text-disabled);
    }
    .toolbar.toolbar .button.ghost.small {
      background-image: none;
      box-shadow: none;
    }
  
    .items {
      display: grid;
      gap: 2px;
      padding: var(--space-1);
    }
    .items [role='option'] {
      display: grid;
      grid-template-columns: 20px minmax(120px, 1fr) minmax(0, 1.1fr);
      align-items: center;
      gap: var(--space-3);
      height: 38px;
      padding: 0 var(--space-3);
      border-radius: var(--radius-md);
      user-select: none;
      transition:
        background-color var(--motion-micro) var(--ease-out),
        scale var(--motion-standard) var(--ease-spring);
    }
    .items [role='option']:active {
      scale: 0.99;
    }
    .items [role='option'][aria-selected='true'] {
      background: var(--accent-soft);
    }
    .meta {
      color: var(--text-secondary);
      font-size: var(--text-sm);
    }
    .ico {
      display: grid;
      place-items: center;
      width: 16px;
      height: 16px;
      color: var(--text-secondary);
    }
    .letter {
      border-radius: 4px;
      font-size: var(--text-2xs);
      font-weight: var(--weight-semibold);
      line-height: 1;
    }
    .mono-0 { background: var(--mono-0-bg); color: var(--mono-0-fg); }
    .mono-1 { background: var(--mono-1-bg); color: var(--mono-1-fg); }
    .mono-2 { background: var(--mono-2-bg); color: var(--mono-2-fg); }
    .mono-3 { background: var(--mono-3-bg); color: var(--mono-3-fg); }
    .mono-4 { background: var(--mono-4-bg); color: var(--mono-4-fg); }
    .mono-5 { background: var(--mono-5-bg); color: var(--mono-5-fg); }
    [data-drop='into'] {
      box-shadow: inset 0 0 0 var(--focus-w) var(--accent);
    }
    [data-drop='before'] {
      box-shadow: inset 0 var(--focus-w) 0 var(--accent);
    }
    [data-drop='after'] {
      box-shadow: inset 0 calc(-1 * var(--focus-w)) 0 var(--accent);
    }
    .err {
      margin: 0 0 var(--space-3);
      color: var(--warning);
      font-size: var(--text-sm);
    }
  
    @media (max-width: 720px) {
      .bar,
      .app {
        padding: 0 var(--space-4);
      }
      .app {
        grid-template-columns: minmax(0, 1fr);
        gap: 0;
      }
      .items [role='option'] {
        grid-template-columns: 20px minmax(0, 1fr) minmax(0, 0.8fr);
      }
    }
  }
</style>
