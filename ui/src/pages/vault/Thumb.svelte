<script lang="ts">
  // What an item looks like without words (VAULT_SPEC §12.1 grid cards and list rows): its WebP thumbnail (lazy,
  // object-fit cover), a small image shown directly when there is no thumbnail yet (≤ 8 MiB, the browser's own
  // veyra://vault-file URL; a thumbnail is then made in the background, ./thumbs.ts), the text of a note, the host of
  // a link, a folder glyph, or a letter tile in one of the --mono-* tints.
  import type { VaultItem } from '../../lib/vault-types';
  import VIcon from '../../components/stash/VIcon.svelte';
  import { hostOf, iconOf, tileOf } from './model';

  let { item, size = 'card' }: { item: VaultItem; size?: 'card' | 'row' } = $props();

  let broken = $state(false);
  const direct = $derived(!item.thumb && item.category === 'image' && !!item.fileUrl && item.size <= 8 * 1024 * 1024);
  const src = $derived(broken ? null : (item.thumb ?? (direct ? item.fileUrl : null)));
  const tile = $derived(tileOf(item));

  $effect(() => {
    // A missing thumbnail for a small image: made once from the viewer URL and handed to the browser.
    if (direct && size === 'card' && item.state === 'synced') void import('./thumbs').then((m) => m.backfill(item));
  });
</script>

<span class="th s-{size} k-{item.category}" class:img={!!src}>
  {#if src}
    <img {src} alt="" loading="lazy" decoding="async" draggable="false" onerror={() => (broken = true)} />
    {#if item.category === 'video' && size === 'card'}<span class="play" aria-hidden="true"><svg viewBox="0 0 24 24" width="14" height="14"><path d="M8 5.5v13l10-6.5z" /></svg></span>{/if}
  {:else if size === 'card' && item.kind === 'note'}
    <span class="paper" aria-hidden="true">{item.notePreview?.split('\n').slice(1).join('\n').trim() || item.notePreview || ''}</span>
    <span class="corner"><VIcon name="note" size={14} /></span>
  {:else if size === 'card' && item.kind === 'link'}
    <span class="linkcard" aria-hidden="true"><VIcon name="link" size={26} /><span class="host">{item.url ? hostOf(item.url) : ''}</span></span>
  {:else if item.kind === 'folder'}
    <span class="glyph folder"><VIcon name="folder" size={size === 'card' ? 44 : 18} /></span>
  {:else if size === 'card'}
    <span class="letter t{tile.tone}" aria-hidden="true"><VIcon name={iconOf(item)} size={30} /><span class="ext">{tile.text}</span></span>
  {:else}
    <span class="glyph t{tile.tone}"><VIcon name={iconOf(item)} size={16} /></span>
  {/if}
</span>

<style>
  .th {
    position: relative;
    display: grid;
    place-items: center;
    overflow: hidden;
    background: var(--veil);
    color: var(--text-secondary);
  }
  .s-card {
    width: 100%;
    aspect-ratio: 1;
    border-radius: inherit;
  }
  .s-row {
    width: 22px;
    height: 22px;
    border-radius: var(--radius-sm);
    background: none;
  }
  .s-row.img {
    background: var(--veil);
  }
  img {
    width: 100%;
    height: 100%;
    object-fit: cover;
  }
  .s-card img {
    transition: transform var(--motion-emphasis) var(--ease-standard);
  }
  :global(.cell:hover) .s-card img {
    transform: scale(1.035);
  }
  .play {
    position: absolute;
    right: 8px;
    bottom: 8px;
    display: grid;
    place-items: center;
    width: 26px;
    height: 26px;
    border-radius: var(--radius-full);
    background: rgb(10 10 16 / 0.58);
    color: #fff;
    backdrop-filter: blur(6px);
  }
  .play path {
    fill: currentColor;
  }
  .glyph.folder {
    color: var(--accent);
  }
  .s-card.k-folder {
    background: color-mix(in oklab, var(--accent) 7%, var(--veil));
  }
  .s-card.k-folder .glyph {
    filter: drop-shadow(0 6px 10px color-mix(in oklab, var(--accent) 25%, transparent));
  }
  .letter {
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: var(--space-2);
    width: 100%;
    height: 100%;
  }
  .ext {
    font-size: var(--text-xs);
    font-weight: var(--weight-semibold);
    letter-spacing: 0.06em;
  }
  .t0 {
    background: var(--mono-0-bg);
    color: var(--mono-0-fg);
  }
  .t1 {
    background: var(--mono-1-bg);
    color: var(--mono-1-fg);
  }
  .t2 {
    background: var(--mono-2-bg);
    color: var(--mono-2-fg);
  }
  .t3 {
    background: var(--mono-3-bg);
    color: var(--mono-3-fg);
  }
  .t4 {
    background: var(--mono-4-bg);
    color: var(--mono-4-fg);
  }
  .t5 {
    background: var(--mono-5-bg);
    color: var(--mono-5-fg);
  }
  .s-row .glyph {
    display: grid;
    place-items: center;
    width: 22px;
    height: 22px;
    border-radius: var(--radius-sm);
  }
  .s-row .glyph.folder {
    background: none;
  }
  .paper {
    align-self: stretch;
    justify-self: stretch;
    padding: 14px 14px 0;
    overflow: hidden;
    background: color-mix(in oklab, var(--mono-3-bg) 40%, var(--surface));
    color: var(--text-secondary);
    font-size: 10.5px;
    line-height: 1.5;
    white-space: pre-line;
    mask-image: linear-gradient(180deg, #000 70%, transparent);
  }
  .corner {
    position: absolute;
    top: 8px;
    right: 8px;
    color: var(--mono-3-fg);
  }
  .linkcard {
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: var(--space-2);
    width: 100%;
    height: 100%;
    background: var(--mono-1-bg);
    color: var(--mono-1-fg);
  }
  .host {
    max-width: 85%;
    overflow: hidden;
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
    text-overflow: ellipsis;
    white-space: nowrap;
  }
</style>
