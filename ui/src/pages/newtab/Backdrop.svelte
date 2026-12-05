<script lang="ts">
  // The page background (NTP-003): a static gradient or pattern (CSS class bg-<id>, newtab.css), the user's own
  // image, or an animated scene. An animated scene paints its static poster first; the scene code (WebGL) is a
  // lazy chunk fetched only after the page's first paint, when the page is idle (NTP-001 / PERF-004), and its canvas
  // fades in over the poster. A live background (a downloaded video loop) is the live/ chunk, loaded when one is
  // shown. Dim, blur and brightness apply to the background layer only.
  import { isAnimated, isLive, motionSpeed, type Background, type Config } from './config';

  let {
    background,
    backdrop,
    image,
    onTone,
  }: { background: Background; backdrop: Config['backdrop']; image: string | null; onTone: (t: 'dark' | 'light') => void } =
    $props();

  const scene = $derived(isAnimated(background) ? background : null);
  const live = $derived(isLive(background) ? background.slice(5) : null);
  const animated = $derived(scene !== null || live !== null);
  // Blur only matters on detailed backgrounds (an image or a scene); gradients stay sharp and cheap.
  const blur = $derived(animated || background === 'image' ? backdrop.blur : 0);
  const filter = $derived(
    [blur ? `blur(${blur}px)` : '', backdrop.brightness !== 100 ? `brightness(${backdrop.brightness / 100})` : '']
      .join(' ')
      .trim() || null,
  );

  let Live = $state.raw<typeof import('./live/LiveBackdrop.svelte').default | null>(null);
  $effect(() => {
    if (live && !Live) import('./live/LiveBackdrop.svelte').then((m) => (Live = m.default));
  });

  let Scene = $state.raw<typeof import('./scenes/Scene.svelte').default | null>(null);
  $effect(() => {
    if (!scene || Scene) return;
    // Two frames later the first paint is on screen; then fetch the scene chunk when the page is idle.
    const idle = (fn: () => void) =>
      'requestIdleCallback' in window ? requestIdleCallback(fn, { timeout: 300 }) : setTimeout(fn, 50);
    requestAnimationFrame(() =>
      requestAnimationFrame(() =>
        idle(() => import('./scenes/Scene.svelte').then((m) => (Scene = m.default))),
      ),
    );
  });
</script>

{#if background !== 'none'}
  <div class="backdrop" aria-hidden="true">
    <div class="layer bg-{background}" class:soft={blur > 0} style:filter>
      {#if background === 'image' && image}
        <img src={image} alt="" decoding="async" />
      {/if}
      {#if scene && Scene}
        {#key scene}<Scene id={scene} speed={motionSpeed(backdrop.motion)} />{/key}
      {/if}
    </div>
    {#if backdrop.dim > 0}<div class="dim" style:opacity={backdrop.dim / 100}></div>{/if}
    {#if animated || (background === 'image' && image)}<div class="scrim"></div>{/if}
    {#if live && Live}<Live id={live} motion={backdrop.motion} {filter} {onTone} />{/if}
  </div>
{/if}

<style>
  .backdrop {
    position: fixed;
    inset: 0;
    z-index: 0;
    overflow: hidden;
    pointer-events: none;
  }
  .layer,
  .dim,
  .scrim,
  img {
    position: absolute;
    inset: 0;
    width: 100%;
    height: 100%;
  }
  /* Blur pulls transparent edges in; a slight zoom keeps them off screen. */
  .layer.soft {
    inset: -4%;
    width: 108%;
    height: 108%;
  }
  img {
    object-fit: cover;
  }
  .dim {
    background: #000;
  }
  /* Detailed backgrounds: a soft scrim behind the content column keeps text readable. */
  .scrim {
    background: radial-gradient(60% 55% at 50% 35%, rgb(0 0 0 / 0.16), transparent 75%);
  }
  :global(.ink-dark) .scrim {
    background: radial-gradient(60% 55% at 50% 35%, rgb(255 255 255 / 0.22), transparent 75%);
  }
  :global(.ink-adaptive) .scrim {
    background: radial-gradient(60% 55% at 50% 35%, light-dark(rgb(255 255 255 / 0.22), rgb(0 0 0 / 0.16)), transparent 75%);
  }
</style>
