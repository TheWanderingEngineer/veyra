<script lang="ts">
  // The views of veyra://vault/ (VAULT_SPEC §12.1, §12.2), a lazy chunk the frame (Vault.svelte) requests at
  // startup, in parallel with the first data: the banners, the screens for signed out / no Vault / private /
  // errors, Home, a folder or search results (Items.svelte), Recent, Trash, Stash and Collections, the empty states
  // with drop prompts, drops from outside (full-page overlay), the page keys of §12.6 and the hosts of the other lazy
  // parts (menus, dialogs, note editor, quick look, transfers tray).
  import { onMount, type Component } from 'svelte';
  import VIcon from '../../components/stash/VIcon.svelte';
  import Items from './Items.svelte';
  import Home from './Home.svelte';
  import { stashCall } from './api';
  import { CHIPS, errorText, menuFor, reasonOf, type MenuId } from './model';
  import { setChip } from './frame';
  import FIcon from './FIcon.svelte';
  import { listen, load, openFolder, searchSoon, setPrefs, vault } from './store.svelte';
  import { mergeTransfers, notice, open, trash } from './ops';
  import { ops } from './api2';
  import { isExternal, snapshot } from './dragtypes';

  const mac = /Mac/.test(navigator.platform);
  const actions = () => import('./actions');
  let now = $state(Date.now());
  let dropping = $state(false);

  onMount(() => {
    const t = setInterval(() => document.visibilityState === 'visible' && (now = Date.now()), 30_000);
    // Transfers (the tray, thumbnails of dropped files) and the browser's notices are handled here.
    const off = listen((name, data) => (name === 'vault.transfers' ? mergeTransfers(data) : name === 'vault.notice' && notice(data)));
    ops.transfers().then((list) => (vault.transfers = list), () => {});
    return () => {
      clearInterval(t);
      off();
    };
  });

  // ------------------------------------------------------------------ lazy parts

  let Menu: Component<any> | null = $state.raw(null);
  let menuOpener: HTMLElement | null = null;
  $effect(() => {
    if (vault.menu) {
      menuOpener = document.activeElement as HTMLElement | null;
      if (!Menu) void import('./Menu.svelte').then((m) => (Menu = m.default));
    }
  });
  function closeMenu(returnFocus: boolean): void {
    vault.menu = null;
    if (returnFocus) menuOpener?.focus({ preventScroll: true });
  }
  /** The item context menu (selection) or the empty-space menu. */
  function itemMenu(x: number, y: number, where: 'items' | 'empty'): void {
    const sel = where === 'items' ? vault.selected : [];
    const place = vault.inTrash ? (vault.route.folderId ? 'trashFolder' : 'trash') : 'normal';
    const rows = menuFor(sel, place, { mac, canPaste: true });
    if (rows.length) vault.menu = { x, y, rows, label: sel.length ? 'Item actions' : 'Folder actions', pick: (id) => void actions().then((m) => m.runMenu(id as MenuId, sel)) };
  }
  const rowsMenu = (x: number, y: number, rows: { id: string; label: string; danger?: boolean }[], pick: (id: string) => void) =>
    (vault.menu = { x, y, rows, label: 'Actions', pick });

  let Editor: Component<any> | null = $state.raw(null);
  let Peek: Component<any> | null = $state.raw(null);
  let Tray: Component<any> | null = $state.raw(null);
  let Panel: Component<any> | null = $state.raw(null);
  let Collections: Component<any> | null = $state.raw(null);
  $effect(() => {
    if (vault.editing && !Editor) void import('./NoteEditor.svelte').then((m) => (Editor = m.default));
    if (vault.peek >= 0 && !Peek) void import('./QuickLook.svelte').then((m) => (Peek = m.default));
    if (vault.transfers.length && !Tray) void import('./Transfers.svelte').then((m) => (Tray = m.default));
    if (vault.route.view === 'stash' && !Panel) void import('../../components/stash/StashPanel.svelte').then((m) => (Panel = m.default));
    if (vault.route.view === 'collections' && !Collections) void import('./Collections.svelte').then((m) => (Collections = m.default));
  });

  // ------------------------------------------------------------------ view

  const vs = $derived(vault.status?.state ?? 'loading');
  const blocked = $derived(vs === 'signed_out' || vs === 'unavailable' || vs === 'private' || (vs === 'error' && !vault.items.length && !vault.home));
  const showsItems = $derived(vault.searching || vault.route.view === 'files' || vault.route.view === 'recent' || vault.route.view === 'trash');
  const listLabel = $derived(vault.searching ? 'Search results' : `${vault.folder?.name ?? vault.route.view}, ${vault.shown.length} items`);
  const emptyText = $derived.by(() => {
    if (vault.searching) return { title: 'Nothing found', text: vault.query ? `No items match “${vault.query.trim()}”.` : 'No items match these filters.' };
    if (vault.route.view === 'trash') return { title: 'The Trash is empty', text: 'Deleted items stay here for 30 days.' };
    if (vault.route.view === 'recent') return { title: 'Nothing recent', text: 'New and changed items from every device show up here.' };
    if (vault.chip !== 'all' && vault.items.length) return { title: 'Nothing of this kind here', text: 'Try another filter, or All.' };
    return null;
  });
  const runNew = (what: 'newFolder' | 'newNote' | 'upload') => void actions().then((m) => m.runMenu(what, []));
  const openSettings = () => void stashCall('vault.openSettings').catch(() => {});

  // ------------------------------------------------------------------ keys (VAULT_SPEC §12.6; Ctrl/Cmd+K and / are the frame's)

  const inField = (t: EventTarget | null) => t instanceof HTMLInputElement || t instanceof HTMLTextAreaElement || (t as HTMLElement | null)?.isContentEditable;

  function onKeydown(e: KeyboardEvent): void {
    if (vault.modal || vault.menu || vault.editing || vault.peek >= 0 || inField(e.target) || e.defaultPrevented || blocked) return;
    const mod = mac ? e.metaKey : e.ctrlKey;
    const k = e.key.toLowerCase();
    const sel = vault.selected;
    const focused = vault.shown[vault.focus] ?? sel[0];
    if (e.key === 'Enter' && !e.altKey && focused) {
      e.preventDefault();
      if (focused.kind === 'note' && !vault.inTrash) vault.editing = focused.id;
      else void open(focused);
    } else if (e.key === ' ' && !mod && focused) {
      e.preventDefault();
      vault.peek = vault.shown.indexOf(focused);
    } else if ((e.key === 'Enter' && e.altKey) || (k === 'i' && !mod && !e.altKey)) {
      e.preventDefault();
      void setPrefs({ details: !vault.prefs.details });
    } else if (e.key === 'F2' && sel.length === 1 && !vault.inTrash) {
      e.preventDefault();
      vault.renaming = sel[0]!.id;
    } else if ((e.key === 'Delete' || (mac && e.key === 'Backspace' && e.metaKey)) && sel.length) {
      e.preventDefault();
      if (vault.inTrash) void actions().then((m) => m.purge(sel));
      else void trash(sel);
    } else if ((e.key === 'Backspace' && !e.metaKey) || (e.altKey && e.key === 'ArrowUp')) {
      if (vault.route.view !== 'files' || !vault.route.folderId) return;
      e.preventDefault();
      openFolder(vault.folder?.parentId ?? '');
    } else if (mod && (k === 'c' || k === 'x') && sel.length && !vault.inTrash && !e.shiftKey) {
      e.preventDefault();
      void actions().then((m) => m.copyCut(k === 'x'));
    } else if (mod && k === 'v' && !vault.inTrash && vault.route.view !== 'stash') {
      e.preventDefault();
      void actions().then((m) => m.paste());
    } else if (mod && k === 'a' && !e.shiftKey && showsItems) {
      e.preventDefault();
      vault.sel = { ids: new Set(vault.shown.map((i) => i.id)), anchor: 0 };
    } else if (e.key === 'Escape' && vault.sel.ids.size) {
      vault.sel = { ids: new Set(), anchor: -1 };
    } else if (mod && e.shiftKey && k === 'n') {
      e.preventDefault();
      void actions().then((m) => m.newFolder());
    }
  }

  // ------------------------------------------------------------------ drops from outside (VAULT_SPEC §12.1 drop zone)

  let depth = 0;
  const inStash = (t: EventTarget | null) => !!(t as Element | null)?.closest?.('.stash');
  function onDragEnter(e: DragEvent): void {
    if (!isExternal(e.dataTransfer) || blocked) return;
    depth++;
    void actions(); // Ready before the drop lands.
    dropping = !inStash(e.target) && !vault.inTrash;
  }
  function onDragOver(e: DragEvent): void {
    if (!e.dataTransfer || blocked || !isExternal(e.dataTransfer)) return;
    e.preventDefault();
    e.dataTransfer.dropEffect = vault.inTrash ? 'none' : 'copy';
    dropping = !inStash(e.target) && !vault.inTrash;
  }
  function onDragLeave(): void {
    if (--depth <= 0) {
      depth = 0;
      dropping = false;
    }
  }
  function onDrop(e: DragEvent): void {
    depth = 0;
    dropping = false;
    if (!e.dataTransfer || e.defaultPrevented) return;
    e.preventDefault(); // Never let Chromium navigate to a dropped file.
    if (!isExternal(e.dataTransfer) || blocked || vault.inTrash) return;
    const d = snapshot(e.dataTransfer);
    void actions().then((m) => m.dropInto(vault.target, d));
  }
  /** A folder card took an outside drop. */
  function dropIntoFolder(folderId: string, e: DragEvent): void {
    depth = 0;
    dropping = false;
    if (!e.dataTransfer) return;
    const d = snapshot(e.dataTransfer);
    void actions().then((m) => m.dropInto(folderId, d));
  }
  const dropTarget = $derived(vault.route.view === 'files' && vault.folder ? vault.folder.name : 'your Vault');
</script>

<svelte:window onkeydown={onKeydown} ondragenter={onDragEnter} ondragover={onDragOver} ondragleave={onDragLeave} ondrop={onDrop} />

{#if !blocked && vault.route.view !== 'stash' && vault.route.view !== 'collections'}
  <div class="chips" role="toolbar" aria-label="Filters">
    {#each CHIPS as [c, label] (c)}
      <button class="chip" type="button" aria-pressed={vault.chip === c} onclick={() => setChip(c)}>{label}</button>
    {/each}
    {#each vault.tagFilters as t (t)}
      <span class="chip on tagf">#{t}<button type="button" aria-label="Remove the #{t} filter" onclick={() => ((vault.tagFilters = vault.tagFilters.filter((x) => x !== t)), searchSoon())}><FIcon name="close" size={12} /></button></span>
    {/each}
    {#if vault.searching}
      <span class="spacer"></span>
      {#if vault.route.view === 'files' && vault.route.folderId}
        <label class="toggle"><input type="checkbox" bind:checked={vault.inFolder} onchange={searchSoon} />In this folder</label>
      {/if}
      <label class="toggle"><input type="checkbox" bind:checked={vault.includeStash} onchange={searchSoon} />Include Stash</label>
    {/if}
  </div>
{/if}

{#if vault.status && !blocked}
  {#if vault.status.state === 'offline'}
    <p class="banner"><VIcon name="cloud" />Offline — showing what's on this device. Changes and uploads wait until the server is back.</p>
  {/if}
  {#if vault.status.storageFull}
    <p class="banner warn" role="alert"><VIcon name="warn" />Server storage is full. Free space (empty the Trash) or raise the limit. Uploads are paused.</p>
  {/if}
  {#if vault.status.integrityErrors}
    <p class="banner warn"><VIcon name="shield" />{vault.status.integrityErrors === 1 ? '1 item' : `${vault.status.integrityErrors} items`} failed the integrity check and {vault.status.integrityErrors === 1 ? 'is' : 'are'} hidden. Details are in veyra://sync-internals.</p>
  {/if}
  {#if vault.status.rollbackWarning}
    <p class="banner warn"><VIcon name="warn" />The server presented older data than this device saw before. Nothing was changed; check the server.</p>
  {/if}
  {#if vault.route.view === 'trash'}
    <p class="banner"><VIcon name="trash" />Items in the Trash are deleted forever after 30 days.{#if vault.route.folderId}&nbsp;This folder is in the Trash: restore it to change what's inside.{/if}</p>
  {/if}
  {#if vault.status.state === 'loading'}
    <p class="banner"><span class="spin" aria-hidden="true"></span>Getting your Vault ready… {vault.items.length ? `${vault.items.length.toLocaleString()} items so far` : ''}</p>
  {/if}
{/if}

<div class="content" id="vault-items">
  {#if blocked}
    <section class="hero" aria-labelledby="hero-t">
      <svg class="fold" viewBox="0 -5 177 150" width="56" height="48" aria-hidden="true">
        <path class="fb" d="M125.5-5h50.6l-58.4 139.4-25.2-60.4z" />
        <path class="ff" d="M0-5h50.5l62.8 150H62.8z" />
      </svg>
      {#if vs === 'signed_out'}
        <h2 id="hero-t">Your Vault lives on your own server</h2>
        <p>Sign in to Veyra Sync to use it. Files, notes and links are encrypted on your devices before they leave them.</p>
        <button class="button primary" type="button" onclick={openSettings}>Open Sync settings</button>
      {:else if vs === 'unavailable'}
        <h2 id="hero-t">Your server doesn't have the Vault yet</h2>
        <p>Update veyra-sync to 0.3.0 or newer, then come back.</p>
        <button class="button" type="button" onclick={() => load()}>Check again</button>
      {:else if vs === 'private'}
        <h2 id="hero-t">Vault isn't available in private windows</h2>
        <p>Open a normal window to see your files.</p>
      {:else}
        <!-- 503 vault_unavailable: the server's Vault storage is not ready; calm, with Try again. -->
        <h2 id="hero-t">{reasonOf(vault.failure) === 'vault_unavailable' || vault.status?.message.includes('server') ? "The Vault isn't available right now" : "The Vault couldn't open"}</h2>
        <p>{vault.status?.message || (vault.failure ? errorText(vault.failure) : 'Something went wrong.')}</p>
        <button class="button" type="button" onclick={() => load()}>Try again</button>
      {/if}
    </section>
  {:else if showsItems}
    {#if vault.searching && vault.foundStash.length}
      <div class="found-stash">
        <span>In the Stash:</span>
        {#each vault.foundStash.slice(0, 6) as s (s.id)}<a class="chip" href="#/stash">{s.title}</a>{/each}
      </div>
    {/if}
    {#if vault.failure && !vault.items.length}
      <div class="state">
        <p class="st-t">Couldn't load this view</p>
        <p>{errorText(vault.failure)}</p>
        <button class="button" type="button" onclick={() => load()}>Try again</button>
      </div>
    {:else if vault.loading && !vault.items.length}
      <div class="skel-grid" aria-label="Loading" role="status">{#each Array(12) as _, k (k)}<span class="skel"></span>{/each}</div>
    {:else if !vault.shown.length && emptyText}
      <div class="state">
        <span class="glyph" aria-hidden="true"><VIcon name={vault.searching ? 'search' : vault.route.view === 'trash' ? 'trash' : 'recent'} size={22} /></span>
        <p class="st-t">{emptyText.title}</p>
        <p>{emptyText.text}</p>
      </div>
    {:else if !vault.shown.length && vault.route.view === 'files'}
      <section class="dropcard" aria-labelledby="ed-t">
        <span class="mark" aria-hidden="true"><VIcon name="upload" size={26} /></span>
        <h2 id="ed-t">Drop anything here</h2>
        <p>Files, folders, images, links or text — or choose files.</p>
        <div class="row">
          <button class="button primary" type="button" onclick={() => runNew('upload')}><VIcon name="upload" />Choose files</button>
          <button class="button" type="button" onclick={() => runNew('newFolder')}><VIcon name="folder" />New folder</button>
          <button class="button" type="button" onclick={() => runNew('newNote')}><VIcon name="note" />New note</button>
        </div>
      </section>
    {:else}
      <Items items={vault.shown} {now} label={listLabel} onmenu={itemMenu} ondropinto={dropIntoFolder} readonly={vault.inTrash && !!vault.route.folderId} />
    {/if}
  {:else if vault.route.view === 'home'}
    <div class="scroll"><Home {now} onmenu={itemMenu} onrows={rowsMenu} onnew={runNew} /></div>
  {:else if vault.route.view === 'stash'}
    <div class="scroll"><div class="stash-page">{#if Panel}<Panel call={stashCall} subscribe={listen} layout="page" onopenvault={(f?: string) => f !== undefined && openFolder(f)} />{/if}</div></div>
  {:else if vault.route.view === 'collections'}
    <div class="scroll">{#if Collections}<Collections onrows={rowsMenu} />{/if}</div>
  {/if}

  {#if dropping}
    <div class="overlay" aria-hidden="true">
      <div class="ov-card"><VIcon name="upload" size={28} /><span>Drop to upload to {dropTarget}</span></div>
    </div>
  {/if}
</div>

{#if vault.menu && Menu}
  <Menu rows={vault.menu.rows} x={vault.menu.x} y={vault.menu.y} label={vault.menu.label} onpick={vault.menu.pick} onclose={closeMenu} />
{/if}
{#if vault.modal}
  <vault.modal.C {...vault.modal.props} />
{/if}
{#if vault.editing && Editor}<Editor />{/if}
{#if vault.peek >= 0 && Peek}<Peek />{/if}
{#if Tray}<Tray />{/if}

<style>
  .chips {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 6px;
    padding: var(--space-1) var(--space-6) var(--space-3);
  }
  .tagf {
    padding-right: 4px;
  }
  .tagf button {
    display: grid;
    place-items: center;
    width: 20px;
    height: 20px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-full);
    background: none;
    color: var(--text-secondary);
  }
  .tagf button:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .spacer {
    flex: 1;
  }
  .toggle {
    display: inline-flex;
    align-items: center;
    gap: 6px;
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .toggle input {
    accent-color: var(--accent);
  }
  /* Notices: a quiet sheet with an icon; warnings in their own ink. */
  .banner {
    display: flex;
    align-items: center;
    gap: 10px;
    margin: 0 var(--space-6) var(--space-3);
    padding: 9px var(--space-3);
    border-radius: var(--radius-lg);
    background: var(--surface);
    box-shadow: var(--sheet-shadow);
    color: var(--text-secondary);
    font-size: var(--text-md);
  }
  .banner :global(.vi) {
    flex: none;
  }
  .banner.warn {
    background: color-mix(in oklab, var(--warning) 8%, var(--surface));
    box-shadow: inset 0 0 0 var(--border-w) color-mix(in oklab, var(--warning) 30%, transparent);
    color: var(--warning);
  }
  /* Endless, so stepped (no smooth loop). */
  .spin {
    flex: none;
    width: 14px;
    height: 14px;
    border: 2px solid var(--skeleton);
    border-top-color: var(--accent);
    border-radius: var(--radius-full);
    animation: spin 0.8s steps(8) infinite;
  }
  @keyframes spin {
    to {
      rotate: 1turn;
    }
  }
  .content {
    position: relative;
    display: flex;
    flex: 1;
    flex-direction: column;
    min-height: 0;
  }
  .scroll {
    flex: 1;
    min-height: 0;
    overflow-y: auto;
    scrollbar-gutter: stable;
    scroll-timeline: --vs block;
  }
  .stash-page {
    max-width: 760px;
    padding: var(--space-2) var(--space-6) var(--space-6);
  }
  .found-stash {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2);
    padding: 0 var(--space-6) var(--space-3);
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .found-stash a {
    text-decoration: none;
  }

  /* States (UI-009): a quiet icon on a small sheet, one line in the display voice, one secondary line, an action. */
  .state,
  .hero {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: var(--space-2);
    margin: auto;
    padding: var(--space-6) var(--space-6) 12vh;
    color: var(--text-secondary);
    text-align: center;
  }
  .state p,
  .hero p {
    max-width: 46ch;
    margin: 0;
  }
  .st-t,
  .hero h2,
  .dropcard h2 {
    margin: 0;
    color: var(--text-primary);
    font-size: var(--text-3xl);
    font-weight: var(--weight-semibold);
    font-feature-settings: var(--font-display-features);
    letter-spacing: -0.02em;
    line-height: 1.25;
  }
  .glyph,
  .fold,
  .mark {
    display: grid;
    place-items: center;
    box-sizing: content-box;
    width: 26px;
    height: 26px;
    margin-bottom: var(--space-3);
    padding: 15px;
    border-radius: var(--radius-xl);
    background: var(--surface);
    box-shadow: var(--sheet-shadow), 0 6px 16px -8px light-dark(rgb(19 18 26 / 0.18), rgb(0 0 0 / 0.5));
    color: var(--text-secondary);
  }
  .hero {
    gap: var(--space-2);
    max-width: 560px;
  }
  .hero .button {
    margin-top: var(--space-4);
  }
  .fold {
    width: 30px;
    height: 26px;
    padding: 15px 13px;
  }
  .fb {
    fill: var(--fold-back);
  }
  .ff {
    fill: var(--fold-front);
  }
  /* An empty folder: the drop zone. */
  .dropcard {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: var(--space-2);
    margin: var(--space-2) var(--space-6) var(--space-6);
    padding: 12vh var(--space-6);
    border: 1.5px dashed var(--border-strong);
    border-radius: var(--radius-xl);
    text-align: center;
  }
  .dropcard p {
    margin: 0;
    color: var(--text-secondary);
  }
  .mark {
    color: var(--accent);
  }
  .row {
    display: flex;
    flex-wrap: wrap;
    justify-content: center;
    gap: var(--space-2);
    margin-top: var(--space-4);
  }
  /* Loading: still placeholders (no pulse). */
  .skel-grid {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(168px, 1fr));
    gap: var(--gap);
    padding: var(--space-2) var(--space-6);
  }
  .skel {
    aspect-ratio: 0.72;
    border-radius: var(--radius-xl);
    background: var(--skeleton);
  }
  .overlay {
    position: absolute;
    inset: 8px 16px 16px;
    z-index: 30;
    display: grid;
    place-items: center;
    border: 1.5px dashed var(--accent);
    border-radius: var(--radius-xl);
    background: color-mix(in oklab, var(--accent) 7%, color-mix(in oklab, var(--bg) 82%, transparent));
    backdrop-filter: blur(4px);
    pointer-events: none;
    animation: fade var(--motion-standard) var(--ease-out);
  }
  .ov-card {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: var(--space-3);
    padding: var(--space-5) var(--space-6);
    border-radius: var(--radius-xl);
    background: var(--surface-raised);
    box-shadow: var(--rim), var(--shadow-popover);
    color: var(--accent);
    font-size: var(--text-lg);
    font-weight: var(--weight-semibold);
    animation: settle var(--motion-emphasis) var(--ease-spring);
  }
  @keyframes fade {
    from {
      opacity: 0;
    }
  }
  @keyframes settle {
    from {
      scale: 0.96;
    }
  }
  @media (max-width: 600px) {
    .chips {
      padding-inline: var(--space-4);
    }
    .banner {
      margin-inline: var(--space-4);
    }
  }
</style>
