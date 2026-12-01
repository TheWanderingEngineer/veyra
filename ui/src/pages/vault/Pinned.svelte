<script lang="ts">
  // Pinned collections (VAULT_SPEC §12.1 Home, Collections): pinned folders and tags as cards with a 2×2 mosaic of
  // thumbnails (or a large icon), the name, the item count and size, and a "…" menu (Open, Unpin, Move earlier /
  // later). The last card explains how to pin. Folders that no longer exist offer Unpin.
  import type { Collection, PinRef } from '../../lib/vault-types';
  import VIcon from '../../components/stash/VIcon.svelte';
  import { bytes } from '../../components/stash/format';
  import { ops as api } from './api2';
  import { fail, go, load, openFolder, searchSoon, vault } from './store.svelte';

  let { pins, onmenu }: { pins: Collection[]; onmenu: (x: number, y: number, rows: { id: string; label: string; danger?: boolean }[], pick: (id: string) => void) => void } = $props();

  const ref = (c: Collection): PinRef => (c.kind === 'folder' ? { kind: 'folder', id: c.id! } : { kind: 'tag', tag: c.tag! });

  function openPin(c: Collection): void {
    if (c.missing) return;
    if (c.kind === 'folder') openFolder(c.id!);
    else {
      vault.tagFilters = [c.tag!];
      vault.query = '';
      if (vault.route.view !== 'home') go({ view: 'home', folderId: '' });
      searchSoon();
    }
  }

  async function reorder(i: number, d: number): Promise<void> {
    const list = pins.map(ref);
    const j = i + d;
    if (j < 0 || j >= list.length) return;
    [list[i], list[j]] = [list[j]!, list[i]!];
    try {
      await api.reorderPins(list);
      void load(true);
    } catch (e) {
      fail(e);
    }
  }

  function menu(e: MouseEvent, c: Collection, i: number): void {
    e.preventDefault();
    e.stopPropagation();
    const r = (e.currentTarget as HTMLElement).getBoundingClientRect();
    const rows = [
      ...(c.missing ? [] : [{ id: 'open', label: 'Open' }]),
      ...(i > 0 ? [{ id: 'left', label: 'Move earlier' }] : []),
      ...(i < pins.length - 1 ? [{ id: 'right', label: 'Move later' }] : []),
      { id: 'unpin', label: 'Unpin', danger: true },
    ];
    onmenu(e.type === 'contextmenu' ? e.clientX : r.left, e.type === 'contextmenu' ? e.clientY : r.bottom + 4, rows, (id) => {
      if (id === 'open') openPin(c);
      else if (id === 'left' || id === 'right') void reorder(i, id === 'left' ? -1 : 1);
      else void api.pin(ref(c), false).then(() => load(true), fail);
    });
  }
</script>

<div class="pins" role="list">
  {#each pins as c, i (c.kind + (c.id ?? c.tag))}
    <div class="pin" class:missing={c.missing} role="listitem" oncontextmenu={(e) => menu(e, c, i)}>
      <button class="hit" type="button" aria-label="Open {c.title}" onclick={() => openPin(c)} disabled={c.missing}></button>
      <span class="art" class:mosaic={c.covers.length >= 2} aria-hidden="true">
        {#if c.covers.length >= 2}
          {#each c.covers.slice(0, 4) as src, k (k)}<img {src} alt="" loading="lazy" decoding="async" draggable="false" />{/each}
        {:else if c.covers.length === 1}
          <img class="one" src={c.covers[0]} alt="" loading="lazy" decoding="async" draggable="false" />
        {:else}
          <span class="big"><VIcon name={c.kind === 'tag' ? 'tag' : 'folder'} size={34} /></span>
        {/if}
      </span>
      <span class="words">
        <span class="title">{c.title}</span>
        <span class="sub">{c.missing ? 'Folder no longer exists' : `${c.count.toLocaleString()} item${c.count === 1 ? '' : 's'}${c.size ? ` · ${bytes(c.size)}` : ''}`}</span>
      </span>
      <button class="ib more" type="button" aria-label="More for {c.title}" aria-haspopup="menu" onclick={(e) => menu(e, c, i)}><VIcon name="more" size={18} /></button>
    </div>
  {/each}
  <div class="pin hint" role="listitem">
    <span class="big"><VIcon name="pin" size={22} /></span>
    <span class="words">
      <span class="title">Pin a folder or tag</span>
      <span class="sub">Right-click a folder and choose Pin to Home, or pin a tag below.</span>
    </span>
  </div>
</div>

<style>
  .pins {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(176px, 1fr));
    gap: var(--gap);
  }
  .pin {
    position: relative;
    display: flex;
    flex-direction: column;
    gap: 10px;
    min-width: 0;
    padding: 6px 6px 10px;
    border-radius: var(--radius-xl);
    background-color: var(--surface);
    background-image: var(--sheen, none);
    box-shadow: var(--edge-highlight, 0 0 #0000), var(--sheet-shadow);
    transition:
      background-color var(--motion-micro) var(--ease-out),
      scale var(--motion-standard) var(--ease-spring);
  }
  .pin:not(.hint):hover {
    background-color: color-mix(in oklab, var(--surface), var(--text-primary) 3%);
    box-shadow:
      var(--edge-highlight, 0 0 #0000),
      var(--rim),
      inset 0 0 0 var(--border-w) var(--border-strong),
      0 4px 12px -6px light-dark(rgb(19 18 26 / 0.16), rgb(0 0 0 / 0.5));
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  .pin:not(.hint):has(.hit:active) {
    scale: 0.985;
  }
  .pin:focus-within {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 2px;
  }
  .hit {
    position: absolute;
    inset: 0;
    z-index: 1;
    border: 0;
    border-radius: inherit;
    background: none;
    cursor: pointer;
  }
  .hit:focus-visible {
    outline: none;
  }
  .art {
    display: grid;
    place-items: center;
    aspect-ratio: 16 / 10;
    border-radius: calc(var(--radius-xl) - 6px);
    background: color-mix(in oklab, var(--accent) 8%, var(--veil));
    color: var(--accent);
    overflow: hidden;
  }
  .mosaic {
    grid-template-columns: 1fr 1fr;
    grid-template-rows: 1fr 1fr;
    gap: 2px;
    place-items: stretch;
  }
  .art img {
    width: 100%;
    height: 100%;
    min-height: 0;
    object-fit: cover;
  }
  /* Two covers: side by side; three: the first one tall. */
  .mosaic img:first-child:nth-last-child(2),
  .mosaic img:first-child:nth-last-child(2) ~ img,
  .mosaic img:first-child:nth-last-child(3) {
    grid-row: span 2;
  }
  .one {
    grid-area: 1 / 1;
  }
  .words {
    display: flex;
    flex-direction: column;
    gap: 2px;
    min-width: 0;
    padding: 0 36px 0 6px;
  }
  .title {
    overflow: hidden;
    font-weight: var(--weight-medium);
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .sub {
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
  }
  .more {
    position: absolute;
    z-index: 2;
    right: 6px;
    bottom: 8px;
  }
  .missing {
    opacity: 0.7;
  }
  .hint {
    justify-content: center;
    align-items: flex-start;
    padding: var(--space-3) 10px;
    border: 1.5px dashed var(--border-strong);
    background: transparent;
    box-shadow: none;
    color: var(--text-secondary);
  }
  .hint .words {
    padding-right: 0;
  }
  .hint .big {
    display: grid;
    place-items: center;
    width: 40px;
    height: 40px;
    margin-left: 4px;
    border-radius: var(--radius-lg);
    background: var(--surface-hover);
  }
  .hint .sub {
    line-height: 1.45;
  }
</style>
