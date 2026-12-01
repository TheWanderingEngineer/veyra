<script lang="ts">
  // The item view of veyra://vault/ (VAULT_SPEC §12.1, §12.6): a virtualized grid of cards or a list with sortable
  // columns, for thousands of items (only the rows in view, plus a few, are in the DOM; sizes come from a
  // ResizeObserver and the scroll position from one rAF-throttled listener, so nothing reads layout in a loop).
  // ARIA grid with roving tabindex, multi-selection (Ctrl/Cmd toggles, Shift ranges, Ctrl/Cmd+A), 2-D arrows,
  // Home/End, PageUp/PageDown, Enter opens, F2 renames inline, Shift+F10 / the context-menu key and right-click open
  // the menu. Items drag onto folders (move); files dropped from outside onto a folder upload into it.
  import { tick } from 'svelte';
  import type { VaultItem } from '../../lib/vault-types';
  import VIcon from '../../components/stash/VIcon.svelte';
  import { purgeIn } from '../../components/stash/format';
  import Thumb from './Thumb.svelte';
  import { clickSelect, errorText, gridColumns, gridMove, kindLabel, metaOf, middleEllipsis, selectAll, stateBadge, visibleRows } from './model';
  import { fail, setPrefs, vault } from './store.svelte';
  import { move, open } from './ops';
  import { ops } from './api2';
  import { bytes, ago } from '../../components/stash/format';
  import { VAULT_MIME } from './dragtypes';

  interface Props {
    items: VaultItem[];
    /** Server "now" for relative dates and trash countdowns. */
    now: number;
    label: string;
    /** Context menu at (x, y) for the selection ('items') or the empty space ('empty'). */
    onmenu: (x: number, y: number, where: 'items' | 'empty') => void;
    /** External files dropped onto a folder card. */
    ondropinto?: (folderId: string, e: DragEvent) => void;
    /** No scrolling of its own (Home's Recent): every card, no virtualization. */
    flat?: boolean;
    readonly?: boolean;
  }
  let { items, now, label, onmenu, ondropinto, flat = false, readonly = false }: Props = $props();

  const GAP = 16;
  const INFO = 76;
  const ROW = 34;
  let scroller: HTMLDivElement;
  let width = $state(0);
  let height = $state(600);
  let top = $state(0);
  let dropOn = $state('');

  const list = $derived(vault.prefs.view === 'list' && !flat);
  const cols = $derived(list ? 1 : gridColumns(width, 168, GAP));
  const cardW = $derived(list ? width : Math.max(120, (width - GAP * (cols - 1)) / cols));
  const rowH = $derived(list ? ROW : Math.round(cardW + INFO + GAP));
  const rows = $derived(Math.ceil(items.length / cols));
  const range = $derived(flat ? ([0, rows] as [number, number]) : visibleRows(top, height, rowH, rows, list ? 8 : 2));
  const start = $derived(range[0] * cols);
  const slice = $derived(items.slice(start, range[1] * cols));
  const order = $derived(items.map((i) => i.id));
  const nameChars = $derived(Math.max(14, Math.floor((cardW - 24) / 6.8) * 2));

  $effect(() => {
    const el = scroller;
    const ro = new ResizeObserver(([e]) => {
      width = e!.contentRect.width;
      height = el.clientHeight || 600;
    });
    ro.observe(el);
    return () => ro.disconnect();
  });

  let raf = 0;
  function onScroll(): void {
    if (raf) return;
    raf = requestAnimationFrame(() => {
      raf = 0;
      top = scroller.scrollTop;
    });
  }

  // ------------------------------------------------------------------ focus and selection

  /** Scrolls index |i| into view and focuses its cell. */
  async function focusAt(i: number): Promise<void> {
    if (i < 0) return;
    vault.focus = i;
    if (!flat) {
      const row = Math.floor(i / cols);
      const y = row * rowH;
      if (y < scroller.scrollTop) scroller.scrollTop = y;
      else if (y + rowH > scroller.scrollTop + height) scroller.scrollTop = y + rowH - height + (list ? 0 : GAP);
      top = scroller.scrollTop;
    }
    await tick();
    scroller.querySelector<HTMLElement>(`[data-i="${i}"]`)?.focus({ preventScroll: true });
  }

  const indexOf = (e: Event) => {
    const el = (e.target as Element).closest<HTMLElement>('[data-i]');
    return el ? Number(el.dataset.i) : -1;
  };

  function onClick(e: MouseEvent): void {
    const i = indexOf(e);
    if (i < 0) {
      if (e.target === scroller || (e.target as Element).classList.contains('slab')) vault.sel = { ids: new Set(), anchor: -1 };
      return;
    }
    const check = (e.target as Element).closest('.check');
    vault.sel = clickSelect(vault.sel, order, i, { toggle: e.ctrlKey || e.metaKey || !!check, range: e.shiftKey });
    vault.focus = i;
  }

  function onDblClick(e: MouseEvent): void {
    const i = indexOf(e);
    if (i >= 0 && !(e.target as Element).closest('.check, input')) void open(items[i]!);
  }

  function onContext(e: MouseEvent): void {
    e.preventDefault();
    const i = indexOf(e);
    if (i >= 0) {
      if (!vault.sel.ids.has(items[i]!.id)) vault.sel = { ids: new Set([items[i]!.id]), anchor: i };
      vault.focus = i;
      onmenu(e.clientX, e.clientY, 'items');
    } else {
      vault.sel = { ids: new Set(), anchor: -1 };
      onmenu(e.clientX, e.clientY, 'empty');
    }
  }

  function onKeydown(e: KeyboardEvent): void {
    if (e.target instanceof HTMLInputElement) return;
    const i = vault.focus < 0 ? 0 : vault.focus;
    const mod = e.ctrlKey || e.metaKey;
    if (['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown', 'Home', 'End', 'PageUp', 'PageDown'].includes(e.key) && !e.altKey) {
      e.preventDefault();
      const pageRows = Math.max(1, Math.floor(height / rowH));
      const next = gridMove(i, e.key, cols, items.length, pageRows);
      if (next < 0) return;
      if (e.shiftKey) {
        const anchor = vault.sel.anchor >= 0 ? vault.sel.anchor : i;
        vault.sel = clickSelect({ ids: vault.sel.ids, anchor }, order, next, { range: true });
      } else if (!mod) vault.sel = { ids: new Set([order[next]!]), anchor: next };
      void focusAt(next);
    } else if (e.key === ' ' && mod) {
      e.preventDefault();
      vault.sel = clickSelect(vault.sel, order, i, { toggle: true });
    } else if (mod && e.key.toLowerCase() === 'a') {
      e.preventDefault();
      vault.sel = selectAll(order);
    } else if ((e.shiftKey && e.key === 'F10') || e.key === 'ContextMenu') {
      e.preventDefault();
      const el = scroller.querySelector<HTMLElement>(`[data-i="${i}"]`);
      const r = el?.getBoundingClientRect();
      if (items[i] && !vault.sel.ids.has(items[i]!.id)) vault.sel = { ids: new Set([items[i]!.id]), anchor: i };
      onmenu(r ? r.left + 24 : 80, r ? r.top + 24 : 80, items.length ? 'items' : 'empty');
    }
  }

  // Focus follows the store (a search result picked, an item revealed after "Show").
  $effect(() => {
    const f = vault.focus;
    if (f >= 0 && f < items.length && !scroller.contains(document.activeElement)) {
      const row = Math.floor(f / cols);
      if (!flat && (row * rowH < scroller.scrollTop || row * rowH > scroller.scrollTop + height)) {
        scroller.scrollTop = Math.max(0, row * rowH - height / 3);
        top = scroller.scrollTop;
      }
    }
  });

  /** The cell that takes Tab into the view (roving tabindex). */
  const tabStop = $derived(vault.focus >= 0 && vault.focus < items.length ? vault.focus : 0);

  // ------------------------------------------------------------------ drag and drop

  function onDragStart(e: DragEvent): void {
    const i = indexOf(e);
    if (i < 0 || readonly || !e.dataTransfer) return;
    const id = items[i]!.id;
    if (!vault.sel.ids.has(id)) vault.sel = { ids: new Set([id]), anchor: i };
    const ids = [...vault.sel.ids];
    e.dataTransfer.setData(VAULT_MIME, ids.join(','));
    e.dataTransfer.effectAllowed = 'copyMove';
    vault.live = ids.length === 1 ? `Dragging ${items[i]!.name}` : `Dragging ${ids.length} items`;
  }

  const folderAt = (e: DragEvent) => {
    const i = indexOf(e);
    const it = i >= 0 ? items[i] : undefined;
    return it?.kind === 'folder' && !readonly ? it : null;
  };
  function onDragOver(e: DragEvent): void {
    const f = folderAt(e);
    const t = e.dataTransfer;
    if (!f || !t) {
      dropOn = '';
      return;
    }
    const internal = t.types.includes(VAULT_MIME);
    if (internal && vault.sel.ids.has(f.id)) {
      dropOn = '';
      return;
    }
    e.preventDefault();
    e.stopPropagation();
    t.dropEffect = internal ? (e.ctrlKey || e.altKey ? 'copy' : 'move') : 'copy';
    dropOn = f.id;
  }
  function onDrop(e: DragEvent): void {
    const f = folderAt(e);
    dropOn = '';
    const t = e.dataTransfer;
    if (!f || !t) return;
    e.preventDefault();
    e.stopPropagation();
    const internal = t.getData(VAULT_MIME);
    if (internal) void move(internal.split(',').filter((id) => id !== f.id), f.id, e.ctrlKey || e.altKey);
    else ondropinto?.(f.id, e);
  }

  // ------------------------------------------------------------------ inline rename (F2)

  let renameError = $state('');
  async function commitRename(item: VaultItem, value: string): Promise<void> {
    const name = value.trim();
    if (!name || name === item.name) {
      vault.renaming = '';
      return;
    }
    try {
      await ops.rename(item.id, name);
      vault.renaming = '';
      renameError = '';
      vault.live = `Renamed to ${name}`;
    } catch (e) {
      renameError = errorText(e);
    }
  }
  function renameKey(e: KeyboardEvent, item: VaultItem): void {
    e.stopPropagation();
    if (e.key === 'Enter') {
      e.preventDefault();
      void commitRename(item, (e.currentTarget as HTMLInputElement).value);
    } else if (e.key === 'Escape') {
      e.preventDefault();
      vault.renaming = '';
      renameError = '';
      void focusAt(vault.focus);
    }
  }
  function renameStart(node: HTMLInputElement): void {
    node.focus();
    const dot = node.value.lastIndexOf('.');
    node.setSelectionRange(0, dot > 0 && vault.renaming && items.find((i) => i.id === vault.renaming)?.kind === 'file' ? dot : node.value.length);
  }
  const retry = (item: VaultItem) => {
    const t = vault.transfers.find((x) => x.itemId === item.id && x.state === 'failed');
    if (t) void ops.retryTransfer(t.id).catch(fail);
  };

  // ------------------------------------------------------------------ list columns

  const sortCol = (key: 'name' | 'modified' | 'size' | 'kind') => {
    const same = vault.prefs.sort === key;
    void setPrefs({ sort: key, desc: same ? !vault.prefs.desc : key !== 'name' && key !== 'kind' });
  };
  const ariaSort = (key: string) => (vault.prefs.sort === key ? (vault.prefs.desc ? 'descending' : 'ascending') : 'none');
  const devName = (it: VaultItem) => (it.addedBy.thisDevice ? 'This device' : it.addedBy.name);
</script>

<!-- svelte-ignore a11y_no_static_element_interactions -->
<div
  bind:this={scroller}
  class="vitems"
  class:flat
  class:list
  onscroll={onScroll}
  onclick={onClick}
  ondblclick={onDblClick}
  oncontextmenu={onContext}
  onkeydown={onKeydown}
  ondragstart={onDragStart}
  ondragover={onDragOver}
  ondragleave={() => (dropOn = '')}
  ondrop={onDrop}
>
  <div
    class="grid"
    role="grid"
    aria-label={label}
    aria-multiselectable="true"
    aria-rowcount={list ? items.length + 1 : rows}
    aria-colcount={list ? 5 : cols}
    style:height={flat ? null : `${rows * rowH + (list ? ROW : 0)}px`}
    style:--cols={cols}
  >
    {#if list}
      <div class="lhead" role="row" aria-rowindex="1">
        <span role="columnheader" aria-sort={ariaSort('name')}><button type="button" onclick={() => sortCol('name')}>Name</button></span>
        <span role="columnheader">Tags</span>
        <span role="columnheader" aria-sort={ariaSort('modified')}><button type="button" onclick={() => sortCol('modified')}>Modified</button></span>
        <span role="columnheader" aria-sort={ariaSort('size')} class="r"><button type="button" onclick={() => sortCol('size')}>Size</button></span>
        <span role="columnheader" aria-sort={ariaSort('kind')}><button type="button" onclick={() => sortCol('kind')}>Kind</button></span>
        <span role="columnheader" class="dev">Added by</span>
      </div>
    {/if}
    <div class="slab" style:transform={flat || !range[0] ? null : `translateY(${range[0] * rowH}px)`}>
      {#each slice as item, k (item.id)}
        {@const i = start + k}
        {@const sel = vault.sel.ids.has(item.id)}
        {@const badge = stateBadge(item)}
        {#if list}
          <div
            class="lrow cell"
            class:sel
            class:drop={dropOn === item.id}
            class:dim={item.state === 'uploading'}
            role="row"
            aria-rowindex={i + 2}
            aria-selected={sel}
            tabindex={i === tabStop ? 0 : -1}
            data-i={i}
            draggable={!readonly && item.state !== 'uploading'}
            title={item.name}
          >
            <span role="gridcell" class="c-name">
              <Thumb {item} size="row" />
              {#if vault.renaming === item.id}
                <input class="rename" value={item.name} aria-label="New name" aria-invalid={!!renameError} onkeydown={(e) => renameKey(e, item)} onblur={(e) => commitRename(item, e.currentTarget.value)} {@attach renameStart} />
              {:else}
                <span class="nm">{item.name}</span>
              {/if}
              {#if badge}<span class="badge" class:warn={item.state === 'failed' || item.state === 'damaged'}>{badge}</span>{/if}
            </span>
            <span role="gridcell" class="c-tags">{#each item.tags.slice(0, 2) as t (t)}<span class="tag">#{t}</span>{/each}{#if item.tags.length > 2}<span class="more">+{item.tags.length - 2}</span>{/if}</span>
            <span role="gridcell" class="c-mod">{item.purgeMs ? purgeIn(item.purgeMs, now) : ago(item.modifiedMs || item.createdMs, now)}</span>
            <span role="gridcell" class="c-size r">{item.kind === 'folder' ? `${item.childCount} items` : item.kind === 'file' ? bytes(item.size) : '—'}</span>
            <span role="gridcell" class="c-kind">{kindLabel(item)}</span>
            <span role="gridcell" class="c-dev dev">{devName(item)}</span>
          </div>
        {:else}
          <div
            class="cell vcard"
            class:sel
            class:drop={dropOn === item.id}
            role="gridcell"
            aria-selected={sel}
            aria-label="{item.name}{badge ? `, ${badge}` : ''}"
            tabindex={i === tabStop ? 0 : -1}
            data-i={i}
            draggable={!readonly && item.state !== 'uploading'}
            title={item.name}
          >
            <span class="tv">
              <Thumb {item} />
              {#if item.tags.length}
                <span class="tags" aria-hidden="true">{#each item.tags.slice(0, 3) as t (t)}<span class="tag">#{t}</span>{/each}{#if item.tags.length > 3}<span class="tag">+{item.tags.length - 3}</span>{/if}</span>
              {/if}
              {#if !readonly}
                <button class="check" type="button" tabindex="-1" aria-hidden="true" title={sel ? 'Deselect' : 'Select'}><VIcon name="check" size={12} /></button>
              {/if}
              {#if item.state === 'uploading'}
                <span class="ring" aria-hidden="true"><svg viewBox="0 0 36 36" width="44" height="44"><circle cx="18" cy="18" r="15" class="tr" /><circle cx="18" cy="18" r="15" class="ar" stroke-dasharray="{(item.progress ?? 0) * 94.25} 94.25" /></svg></span>
              {:else if item.state === 'pending'}
                <span class="flag" title="Waiting to sync"><VIcon name="recent" size={13} /></span>
              {:else if item.state === 'failed'}
                <button class="flag warn" type="button" tabindex="-1" onclick={() => retry(item)}>Upload failed · Retry</button>
              {:else if item.state === 'damaged' || item.state === 'conflict'}
                <span class="flag" class:warn={item.state === 'damaged'}>{badge}</span>
              {/if}
            </span>
            <span class="info">
              {#if vault.renaming === item.id}
                <input class="rename" value={item.name} aria-label="New name" aria-invalid={!!renameError} onkeydown={(e) => renameKey(e, item)} onblur={(e) => commitRename(item, e.currentTarget.value)} {@attach renameStart} />
                {#if renameError}<span class="rerr" role="alert">{renameError}</span>{/if}
              {:else}
                <span class="nm">{middleEllipsis(item.name, nameChars)}</span>
              {/if}
              <span class="mt">{item.state === 'uploading' ? badge : item.purgeMs ? purgeIn(item.purgeMs, now) : metaOf(item, now)}</span>
            </span>
          </div>
        {/if}
      {/each}
    </div>
  </div>
</div>

<style>
  .vitems {
    position: relative;
    flex: 1;
    min-height: 0;
    padding: var(--space-2) var(--space-6) var(--space-6);
    overflow-y: auto;
    overflow-x: hidden;
    overscroll-behavior: contain;
    contain: strict;
    scrollbar-gutter: stable;
    scroll-timeline: --vs block;
  }
  .vitems.flat {
    flex: none;
    padding: 0;
    overflow: visible;
    contain: none;
    scroll-timeline: none;
  }
  .grid {
    position: relative;
  }
  .slab {
    display: grid;
    grid-template-columns: repeat(var(--cols), minmax(0, 1fr));
    gap: 16px;
    will-change: transform;
  }
  .list .slab {
    display: block;
  }

  /* ------------------------------------------------------------------ tiles: sheets on the window. Hover is a wash
     that appears at once and fades out; a press squeezes the tile; the selection is the accent's wash and ring. */
  .vcard {
    position: relative;
    display: flex;
    flex-direction: column;
    min-width: 0;
    border-radius: var(--radius-xl);
    background-color: var(--surface);
    background-image: var(--sheen, none);
    box-shadow: var(--edge-highlight, 0 0 #0000), var(--sheet-shadow);
    cursor: default;
    transition:
      background-color var(--motion-micro) var(--ease-out),
      scale var(--motion-standard) var(--ease-spring);
    contain: layout paint;
  }
  .vcard:hover {
    background-color: color-mix(in oklab, var(--surface), var(--text-primary) 3%);
    box-shadow:
      var(--edge-highlight, 0 0 #0000),
      var(--rim),
      inset 0 0 0 var(--border-w) var(--border-strong),
      0 4px 12px -6px light-dark(rgb(19 18 26 / 0.16), rgb(0 0 0 / 0.5));
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  .vcard:active {
    scale: 0.985;
  }
  .vcard.sel,
  .lrow.sel {
    background: var(--sel);
    box-shadow: inset 0 0 0 1.5px var(--sel-ring);
  }
  .vcard.drop,
  .lrow.drop {
    background: color-mix(in oklab, var(--accent) 14%, var(--surface));
    box-shadow: inset 0 0 0 2px var(--accent);
  }
  .vcard:focus-visible,
  .lrow:focus-visible {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 2px;
  }
  .tv {
    position: relative;
    display: block;
    margin: 6px 6px 0;
    border-radius: calc(var(--radius-xl) - 6px);
    overflow: hidden;
  }
  .tags {
    position: absolute;
    inset: auto 0 0 0;
    display: flex;
    gap: 4px;
    padding: 8px;
    pointer-events: none;
  }
  /* Dark glass pills: readable on light and dark thumbnails alike (no scrim over the picture). */
  .tags .tag {
    background: rgb(10 10 16 / 0.56);
    backdrop-filter: blur(6px);
    color: #fff;
    flex: 0 1 auto;
    min-width: 0;
  }
  .check {
    position: absolute;
    top: 8px;
    left: 8px;
    display: grid;
    place-items: center;
    width: 22px;
    height: 22px;
    padding: 0;
    border: 1.5px solid rgb(255 255 255 / 0.9);
    border-radius: var(--radius-full);
    background: rgb(10 10 16 / 0.28);
    color: transparent;
    opacity: 0;
    cursor: pointer;
    transition:
      opacity var(--motion-micro) var(--ease-out),
      scale var(--motion-standard) var(--ease-spring);
    backdrop-filter: blur(4px);
  }
  .vcard:hover .check,
  .vcard.sel .check,
  .vcard:focus-visible .check {
    opacity: 1;
  }
  .check:active {
    scale: 0.88;
  }
  .vcard.sel .check {
    border-color: var(--accent);
    background: var(--accent);
    color: var(--accent-text);
  }
  .ring {
    position: absolute;
    inset: 0;
    display: grid;
    place-items: center;
    background: rgb(10 10 16 / 0.32);
  }
  .ring circle {
    fill: none;
    stroke-width: 3;
  }
  .tr {
    stroke: rgb(255 255 255 / 0.3);
  }
  .ar {
    stroke: #fff;
    stroke-linecap: round;
    transform: rotate(-90deg);
    transform-origin: 18px 18px;
  }
  .flag {
    position: absolute;
    top: 8px;
    right: 8px;
    display: inline-flex;
    align-items: center;
    gap: 4px;
    height: 22px;
    padding: 0 8px;
    border: 0;
    border-radius: var(--radius-full);
    background: rgb(10 10 16 / 0.58);
    color: #fff;
    font-size: var(--text-2xs);
    font-weight: var(--weight-semibold);
    backdrop-filter: blur(6px);
  }
  .flag.warn {
    background: var(--warning);
    color: var(--accent-text);
    cursor: pointer;
  }
  .info {
    display: flex;
    flex-direction: column;
    gap: 2px;
    min-width: 0;
    height: 70px;
    padding: 9px 12px 0;
  }
  .nm {
    display: -webkit-box;
    -webkit-line-clamp: 2;
    line-clamp: 2;
    -webkit-box-orient: vertical;
    overflow: hidden;
    font-size: var(--text-md);
    font-weight: var(--weight-medium);
    line-height: 18px;
    overflow-wrap: anywhere;
  }
  .mt {
    overflow: hidden;
    color: var(--text-secondary);
    font-size: var(--text-xs);
    line-height: 16px;
    text-overflow: ellipsis;
    white-space: nowrap;
    font-variant-numeric: tabular-nums;
  }
  .rename {
    width: 100%;
    height: 26px;
    margin: -2px 0 0 -4px;
    padding: 0 4px;
    border: 0;
    border-radius: var(--radius-sm);
    background: var(--surface);
    box-shadow:
      inset 0 0 0 1.5px var(--focus-ring),
      0 0 0 3px color-mix(in oklab, var(--focus-ring) 24%, transparent);
    color: var(--text-primary);
    font-size: var(--text-md);
    outline: none;
  }
  .rename[aria-invalid='true'] {
    box-shadow: inset 0 0 0 1.5px var(--warning);
  }
  .rerr {
    color: var(--warning);
    font-size: var(--text-2xs);
    line-height: 1.3;
  }

  /* ------------------------------------------------------------------ list: rows like the sidebar's tab rows */
  .lhead,
  .lrow {
    display: grid;
    grid-template-columns: minmax(200px, 3fr) minmax(80px, 1.3fr) minmax(90px, 1fr) 84px minmax(90px, 1fr) minmax(90px, 1fr);
    align-items: center;
    gap: var(--space-3);
    height: 34px;
    padding: 0 var(--space-3);
  }
  .lhead {
    position: sticky;
    top: calc(-1 * var(--space-2));
    z-index: 1;
    box-shadow: 0 1px var(--border);
    background: var(--bg);
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
  }
  .lhead button {
    margin: 0 -6px;
    padding: 3px 6px;
    border: 0;
    border-radius: var(--radius-sm);
    background: none;
    color: inherit;
    font: inherit;
    cursor: pointer;
  }
  .lhead button:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .lhead [aria-sort='ascending'] button::after {
    content: ' ↑';
  }
  .lhead [aria-sort='descending'] button::after {
    content: ' ↓';
  }
  .lhead [aria-sort]:not([aria-sort='none']) {
    color: var(--text-primary);
  }
  .lrow {
    margin-top: 0;
    border-radius: var(--radius-md);
    font-size: var(--text-md);
    transition:
      background-color var(--motion-micro) var(--ease-out),
      scale var(--motion-standard) var(--ease-spring);
  }
  .lrow:hover:not(.sel) {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  .lrow:active {
    scale: 0.995;
  }
  .lrow.sel {
    box-shadow: inset 0 0 0 1px color-mix(in oklab, var(--sel-ring) 60%, transparent);
  }
  .lrow.dim {
    color: var(--text-secondary);
  }
  .lrow > span {
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .c-name {
    display: flex;
    align-items: center;
    gap: 10px;
  }
  .lrow .nm {
    display: block;
    flex: 0 1 auto;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    font-weight: var(--weight-regular);
  }
  .lrow .rename {
    flex: 1;
    margin: 0;
  }
  .c-tags {
    display: flex;
    gap: 4px;
  }
  .more {
    color: var(--text-secondary);
    font-size: var(--text-2xs);
  }
  .c-mod,
  .c-size,
  .c-kind,
  .c-dev {
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
  }
  .r {
    text-align: right;
  }
  .badge {
    flex: none;
    padding: 0 6px;
    border-radius: var(--radius-full);
    background: var(--skeleton);
    color: var(--text-secondary);
    font-size: var(--text-2xs);
    line-height: 18px;
  }
  .badge.warn {
    color: var(--warning);
  }
  @media (max-width: 760px) {
    .lhead,
    .lrow {
      grid-template-columns: minmax(160px, 3fr) minmax(80px, 1fr) 72px;
    }
    .lhead > :nth-child(2),
    .lrow > :nth-child(2),
    .lhead > :nth-child(5),
    .lrow > :nth-child(5),
    .dev {
      display: none;
    }
  }
  @media (max-width: 600px) {
    .vitems {
      padding: var(--space-2) var(--space-4) var(--space-5);
    }
  }
  @media (forced-colors: active) {
    .vcard,
    .lrow {
      border: 1px solid CanvasText;
    }
    .vcard.sel,
    .lrow.sel {
      outline: 3px solid Highlight;
      outline-offset: -3px;
    }
    .check {
      forced-color-adjust: none;
    }
  }
</style>
