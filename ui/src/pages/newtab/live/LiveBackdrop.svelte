<script lang="ts">
  // A live background on the page (the live/ chunk, loaded by Backdrop.svelte only when one is shown): the clip's
  // poster at once, then the muted loop fading in over it once it plays. Light by design: the video plays only
  // while the page is visible (paused, so not decoding, when it is hidden), "Slow" halves its speed, and "Still" or
  // the system's reduced-motion setting show the poster only (no video element at all). A clip that is not on this
  // device yet (chosen on another device, synced) is downloaded on its own; meanwhile the poster shows, with a quiet
  // progress note in the corner. Never a broken page: an unknown clip, no server or a failed download leave the
  // poster (or the plain dark backdrop).
  //
  // Rendered last inside .backdrop: the media sits below the background layer, dim and scrim (z-index -1 in the
  // backdrop's stacking context) and carries the backdrop's filter itself; the note sits above them, unfiltered.
  import { onMount } from 'svelte';
  import type { Motion } from '../config';
  import { isBusy, progressOf } from './parse';
  import { downloadLive, findLive, live, loadLive } from './store.svelte';

  let {
    id,
    motion,
    filter,
    onTone,
  }: { id: string; motion: Motion; filter: string | null; onTone: (tone: 'dark' | 'light') => void } = $props();

  const item = $derived(live.loaded ? findLive(id) : null);
  const reducedQuery = matchMedia('(prefers-reduced-motion: reduce)');
  let reduced = $state(reducedQuery.matches);
  let visible = $state(document.visibilityState === 'visible');
  const still = $derived(motion === 'off' || reduced);
  let video: HTMLVideoElement | undefined = $state();
  let playing = $state(false);
  let asked = '';

  onMount(() => {
    const onVisibility = () => (visible = document.visibilityState === 'visible');
    const onReduced = () => (reduced = reducedQuery.matches);
    document.addEventListener('visibilitychange', onVisibility);
    reducedQuery.addEventListener('change', onReduced);
    if (!live.loaded) void loadLive(false);
    return () => {
      document.removeEventListener('visibilitychange', onVisibility);
      reducedQuery.removeEventListener('change', onReduced);
    };
  });

  // Not on this device yet: fetch it (once per clip per page; a failed download is retried from Customize).
  $effect(() => {
    if (!item || !live.available || asked === item.id) return;
    if (item.state === 'none' || (item.posterState === 'none' && !item.poster)) {
      asked = item.id;
      downloadLive(item.id).catch(() => {});
    }
  });

  $effect(() => onTone(item?.tone ?? 'dark'));

  // A new clip fades in again.
  $effect(() => {
    void item?.video;
    playing = false;
  });

  // Play only while visible; the speed follows the motion setting.
  $effect(() => {
    const v = video;
    if (!v) return;
    const rate = motion === 'slow' ? 0.5 : 1;
    v.defaultPlaybackRate = rate;
    v.playbackRate = rate;
    if (visible) v.play().catch(() => {});
    else v.pause();
  });
</script>

<div class="media" class:soft={!!filter?.includes('blur')} style:filter>
  {#if item?.poster}
    <img src={item.poster} alt="" decoding="async" />
  {/if}
  {#if item?.video && !still}
    {#key item.video}
      <video
        bind:this={video}
        class:live={playing}
        src={item.video}
        muted
        loop
        playsinline
        preload="auto"
        disablepictureinpicture
        disableremoteplayback
        tabindex="-1"
        onplaying={() => (playing = true)}
      ></video>
    {/key}
  {/if}
</div>
{#if item && !item.video && isBusy(item)}
  <p class="getting">Getting “{item.name}” · {Math.round(progressOf(item) * 100)}%</p>
{/if}

<style>
  .media,
  img,
  video {
    position: absolute;
    inset: 0;
    width: 100%;
    height: 100%;
  }
  .media {
    z-index: -1;
    background: #15141c;
  }
  /* Blur pulls transparent edges in; a slight zoom keeps them off screen (as Backdrop.svelte's layer). */
  .media.soft {
    inset: -4%;
    width: 108%;
    height: 108%;
  }
  img,
  video {
    object-fit: cover;
  }
  video {
    opacity: 0;
    transition: opacity 1.2s var(--ease-standard);
  }
  video.live {
    opacity: 1;
  }
  .getting {
    position: fixed;
    left: var(--space-4);
    bottom: var(--space-4);
    margin: 0;
    padding: 6px var(--space-3);
    border-radius: var(--radius-full);
    background: rgb(0 0 0 / 0.28);
    color: rgb(255 255 255 / 0.85);
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
  }
  @media (prefers-reduced-motion: reduce) {
    video {
      transition: none;
    }
  }
</style>
