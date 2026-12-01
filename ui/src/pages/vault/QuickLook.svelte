<script lang="ts">
  // Quick look (Space; VAULT_SPEC §12.1), a lazy chunk: the item at full size over the page — an image, a video or
  // an audio player (veyra://vault-file URLs from the browser, decrypted on the fly with Range), a note's text, a
  // link card; for other files the large icon. Left/Right go to the previous / next item, Esc closes, "Open in tab"
  // and "Download". PDFs and text files open in a tab (the page's CSP has no frames).
  import { onMount } from 'svelte';
  import VIcon from '../../components/stash/VIcon.svelte';
  import { bytes, fullDate } from '../../components/stash/format';
  import Thumb from './Thumb.svelte';
  import { ops as api } from './api2';
  import { hostOf, kindLabel } from './model';
  import { vault } from './store.svelte';
  import { download, open } from './ops';

  const item = $derived(vault.shown[vault.peek]);
  let note = $state('');
  let el: HTMLDivElement;

  $effect(() => {
    const it = item;
    note = '';
    if (it?.kind === 'note') void api.note(it.id).then((n) => it === item && (note = n.text), () => (note = it.notePreview ?? ''));
  });

  onMount(() => {
    const back = document.activeElement as HTMLElement | null;
    el.focus();
    return () => back?.isConnected && back.focus({ preventScroll: true });
  });

  const close = () => (vault.peek = -1);
  function step(d: number): void {
    const n = vault.shown.length;
    if (!n) return;
    vault.peek = (vault.peek + d + n) % n;
    vault.focus = vault.peek;
    const it = vault.shown[vault.peek];
    if (it) vault.sel = { ids: new Set([it.id]), anchor: vault.peek };
  }
  function onKey(e: KeyboardEvent): void {
    if (e.key === 'Escape' || e.key === ' ') close();
    else if (e.key === 'ArrowRight') step(1);
    else if (e.key === 'ArrowLeft') step(-1);
    else if (e.key === 'Enter' && item) {
      close();
      void open(item);
    } else return;
    e.preventDefault();
    e.stopPropagation();
  }
  const media = $derived(item && item.fileUrl && item.state !== 'damaged' && (item.category === 'image' || item.category === 'video' || item.category === 'audio') ? item.category : null);
</script>

<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
<div bind:this={el} class="ql" role="dialog" aria-modal="true" aria-label={item ? `Quick look: ${item.name}` : 'Quick look'} tabindex="-1" onkeydown={onKey}>
  <div class="scrim" role="presentation" onclick={close}></div>
  {#if item}
    <div class="stage">
      {#if media === 'image'}
        <img src={item.fileUrl} alt={item.name} draggable="false" />
      {:else if media === 'video'}
        <!-- svelte-ignore a11y_media_has_caption -->
        <video src={item.fileUrl} poster={item.thumb ?? undefined} controls autoplay></video>
      {:else if media === 'audio'}
        <div class="audio"><VIcon name="audio" size={48} /><audio src={item.fileUrl} controls autoplay></audio></div>
      {:else if item.kind === 'note'}
        <div class="note selectable">{note || item.notePreview || ''}</div>
      {:else if item.kind === 'link'}
        <div class="linkc"><VIcon name="link" size={40} /><span class="h">{item.url ? hostOf(item.url) : ''}</span><span class="u selectable">{item.url}</span></div>
      {:else}
        <div class="big"><Thumb {item} /></div>
      {/if}
    </div>
    <div class="cap">
      <div class="words">
        <span class="nm">{item.name}</span>
        <span class="sub">{kindLabel(item)}{item.kind === 'file' ? ` · ${bytes(item.size)}` : ''} · {fullDate(item.modifiedMs || item.createdMs)}</span>
      </div>
      <button class="ib" type="button" aria-label="Previous" title="Previous (←)" onclick={() => step(-1)}><VIcon name="chevron" size={16} /></button>
      <button class="ib" type="button" aria-label="Next" title="Next (→)" onclick={() => step(1)}><VIcon name="chevron" size={16} /></button>
      {#if (item.viewable || item.kind === 'link') && item.state !== 'damaged'}<button class="button small" type="button" onclick={() => open(item!)}><VIcon name="open" size={14} />Open in tab</button>{/if}
      {#if item.kind === 'file' && item.state !== 'damaged'}<button class="button small" type="button" onclick={() => download([item!.id])}><VIcon name="download" size={14} />Download</button>{/if}
      <button class="ib" type="button" aria-label="Close" title="Close (Esc)" onclick={close}><VIcon name="close" /></button>
    </div>
  {/if}
</div>

<style>
  .ql {
    position: fixed;
    inset: 0;
    z-index: 70;
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: var(--space-4);
    padding: var(--space-6);
    outline: none;
  }
  .scrim {
    position: absolute;
    inset: 0;
    background: rgb(8 8 12 / 0.82);
    backdrop-filter: blur(10px);
    animation: fade var(--motion-standard) var(--ease-out);
  }
  @keyframes fade {
    from {
      opacity: 0;
    }
  }
  .stage {
    position: relative;
    display: grid;
    place-items: center;
    max-width: 100%;
    min-height: 0;
    flex: 1;
    animation: zoom var(--motion-emphasis) var(--ease-spring);
  }
  @keyframes zoom {
    from {
      opacity: 0;
      scale: 0.97;
    }
  }
  img,
  video {
    max-width: min(1400px, 100%);
    max-height: calc(100vh - 140px);
    border-radius: var(--radius-xl);
    box-shadow: 0 0 0 0.5px rgb(255 255 255 / 0.08), 0 30px 80px rgb(0 0 0 / 0.5);
    object-fit: contain;
  }
  .note {
    width: min(720px, 90vw);
    max-height: calc(100vh - 160px);
    padding: var(--space-6) 28px;
    overflow: auto;
    border-radius: var(--radius-xl);
    background: var(--surface-raised);
    box-shadow: var(--rim), var(--shadow-3);
    color: var(--text-primary);
    font-size: var(--text-lg);
    line-height: 1.65;
    white-space: pre-wrap;
  }
  .audio,
  .linkc {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: var(--space-4);
    padding: var(--space-6) 40px;
    border-radius: var(--radius-xl);
    background: var(--surface-raised);
    box-shadow: var(--rim), var(--shadow-3);
    color: var(--text-primary);
  }
  .linkc .h {
    font-size: var(--text-2xl);
    font-weight: var(--weight-semibold);
  }
  .linkc .u {
    max-width: 60ch;
    color: var(--text-secondary);
    overflow-wrap: anywhere;
    text-align: center;
  }
  .big {
    width: min(320px, 60vw);
    border-radius: var(--radius-xl);
    overflow: hidden;
  }
  .cap {
    position: relative;
    display: flex;
    align-items: center;
    gap: 2px;
    width: min(900px, 100%);
    padding: 6px 6px 6px 20px;
    border-radius: var(--radius-full);
    background-color: var(--glass, var(--surface-raised));
    backdrop-filter: var(--glass-blur, none);
    box-shadow: var(--rim), var(--shadow-popover);
  }
  .cap .button {
    margin-left: var(--space-1);
  }
  .cap .ib:first-of-type :global(.vi) {
    transform: rotate(180deg);
  }
  .words {
    display: flex;
    flex: 1;
    flex-direction: column;
    min-width: 0;
  }
  .nm {
    overflow: hidden;
    font-weight: var(--weight-semibold);
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .sub {
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
  }
</style>
