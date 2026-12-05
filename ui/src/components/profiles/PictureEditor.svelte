<script lang="ts">
  // The profile picture editor (PRF-003): a modal dialog of the Profiles settings. Pick an image (file dialog or
  // drop it on the dialog), then place it under the round window: drag to move, wheel / slider / + and - to zoom,
  // arrow keys to move, 0 or Reset to start over. Save draws the square under the window at 256 x 256 on a canvas
  // and re-encodes it (lib/picture.ts encodePicture), so neither the original file nor its metadata leaves the page.
  // Geometry and limits: lib/picture.ts. Contract: docs/bridge/profiles.md (profiles.setPicture).
  import { onDestroy, onMount, tick } from 'svelte';
  import Slider from '../../lib/controls/Slider.svelte';
  import Avatar from './Avatar.svelte';
  import {
    clampCrop,
    drawRect,
    encodePicture,
    fileProblem,
    isPictureUrl,
    maxZoom,
    moveBy,
    OUTPUT_SIZE,
    sourceSquare,
    WORK_SIZE,
    zoomAt,
    type Crop,
    type Frame,
  } from '../../lib/picture';

  interface Props {
    name: string;
    color: string;
    avatar: string;
    /** Stores the new picture; resolves false (after reporting why) when it could not. */
    onSave: (picture: string) => Promise<boolean>;
    onClose: () => void;
  }
  let { name, color, avatar, onSave, onClose }: Props = $props();

  /** Keep in sync with --stage / --crop below. */
  const STAGE = 264;
  const CROP = 216;
  const PREVIEWS = [56, 32, 20] as const;

  let dialog: HTMLDialogElement | undefined = $state();
  let input: HTMLInputElement | undefined = $state();
  let view: HTMLCanvasElement | undefined = $state();
  let area: HTMLDivElement | undefined = $state();
  let chooseButton: HTMLButtonElement | undefined = $state();
  const previews: (HTMLCanvasElement | undefined)[] = $state([]);

  let image: ImageBitmap | null = $state.raw(null);
  let frame: Frame = $state.raw({ w: 1, h: 1, crop: CROP });
  let crop: Crop = $state.raw({ zoom: 1, x: 0, y: 0 });
  let error = $state('');
  let busy = $state(false);
  let over = $state(false);
  let dragging = $state(false);

  const top = $derived(image ? maxZoom(frame) : 1);
  // The slider runs over log(zoom), so each step feels the same at 1x and at 6x.
  const sliderValue = $derived(top > 1 ? Math.round((Math.log(crop.zoom) / Math.log(top)) * 1000) : 0);

  onMount(() => {
    dialog?.showModal();
    chooseButton?.focus();
  });
  onDestroy(() => image?.close());

  // ---- loading

  function choose(): void {
    if (input) {
      input.value = '';
      input.click();
    }
  }

  async function useFile(file: File | undefined): Promise<void> {
    if (!file || busy) return;
    error = '';
    busy = true;
    try {
      const bytes = new Uint8Array(await file.slice(0, Math.min(file.size, 512 * 1024)).arrayBuffer());
      const problem = fileProblem(file.size, bytes);
      if (problem) {
        error = problem;
        return;
      }
      let bmp: ImageBitmap;
      try {
        // GIF: the first frame. EXIF orientation is applied (the default), the rest of the metadata is ignored.
        bmp = await createImageBitmap(file);
      } catch {
        error = 'That image could not be opened. It may be damaged.';
        return;
      }
      const longest = Math.max(bmp.width, bmp.height);
      if (longest > WORK_SIZE) {
        const k = WORK_SIZE / longest;
        const small = await createImageBitmap(bmp, {
          resizeWidth: Math.max(1, Math.round(bmp.width * k)),
          resizeHeight: Math.max(1, Math.round(bmp.height * k)),
          resizeQuality: 'high',
        });
        bmp.close();
        bmp = small;
      }
      image?.close();
      image = bmp;
      frame = { w: bmp.width, h: bmp.height, crop: CROP };
      crop = clampCrop(frame, { zoom: 1, x: 0, y: 0 });
      await tick();
      area?.focus();
    } finally {
      busy = false;
    }
  }

  // ---- drawing (one frame per change)

  let raf = 0;
  $effect(() => {
    // Redraw whenever the image, the crop or the canvases change.
    void [image, crop, frame, view, ...previews];
    cancelAnimationFrame(raf);
    raf = requestAnimationFrame(draw);
    return () => cancelAnimationFrame(raf);
  });

  function sized(canvas: HTMLCanvasElement, css: number): CanvasRenderingContext2D | null {
    const px = Math.round(css * Math.max(1, window.devicePixelRatio || 1));
    if (canvas.width !== px) canvas.width = canvas.height = px;
    const ctx = canvas.getContext('2d');
    if (!ctx) return null;
    ctx.setTransform(px / css, 0, 0, px / css, 0, 0);
    ctx.imageSmoothingEnabled = true;
    ctx.imageSmoothingQuality = 'high';
    ctx.clearRect(0, 0, css, css);
    return ctx;
  }

  function draw(): void {
    if (!image) return;
    if (view) {
      const ctx = sized(view, STAGE);
      if (ctx) {
        const r = drawRect(frame, crop, STAGE);
        ctx.drawImage(image, r.dx, r.dy, r.dw, r.dh);
      }
    }
    const sq = sourceSquare(frame, crop);
    PREVIEWS.forEach((size, i) => {
      const c = previews[i];
      const ctx = c && sized(c, size);
      if (ctx) ctx.drawImage(image!, sq.sx, sq.sy, sq.side, sq.side, 0, 0, size, size);
    });
  }

  // ---- moving and zooming

  const set = (c: Crop) => (crop = c);
  const reset = () => image && set(clampCrop(frame, { zoom: 1, x: 0, y: 0 }));

  /** Pointer position relative to the window's centre. */
  function fromCentre(e: { clientX: number; clientY: number }): [number, number] {
    const r = view!.getBoundingClientRect();
    return [e.clientX - r.left - r.width / 2, e.clientY - r.top - r.height / 2];
  }

  let last: [number, number] | null = null;
  function onPointerDown(e: PointerEvent): void {
    if (!image || e.button !== 0) return;
    area?.setPointerCapture(e.pointerId);
    last = [e.clientX, e.clientY];
    dragging = true;
  }
  function onPointerMove(e: PointerEvent): void {
    if (!last) return;
    set(moveBy(frame, crop, e.clientX - last[0], e.clientY - last[1]));
    last = [e.clientX, e.clientY];
  }
  function onPointerUp(e: PointerEvent): void {
    if (area?.hasPointerCapture(e.pointerId)) area.releasePointerCapture(e.pointerId);
    last = null;
    dragging = false;
  }

  // The wheel zooms around the pointer. Registered by hand: it must not be passive (it keeps the page still).
  $effect(() => {
    const el = area;
    if (!el) return;
    const onWheel = (e: WheelEvent) => {
      if (!image) return;
      e.preventDefault();
      const step = e.deltaMode === 1 ? e.deltaY * 16 : e.deltaY;
      set(zoomAt(frame, crop, crop.zoom * Math.exp(-step * 0.0015), ...fromCentre(e)));
    };
    el.addEventListener('wheel', onWheel, { passive: false });
    return () => el.removeEventListener('wheel', onWheel);
  });

  function onKeydown(e: KeyboardEvent): void {
    if (!image || e.ctrlKey || e.metaKey || e.altKey) return;
    const d = e.shiftKey ? 24 : 4;
    const moves: Record<string, [number, number]> = { ArrowLeft: [-d, 0], ArrowRight: [d, 0], ArrowUp: [0, -d], ArrowDown: [0, d] };
    if (moves[e.key]) set(moveBy(frame, crop, ...moves[e.key]!));
    else if (e.key === '+' || e.key === '=') set(zoomAt(frame, crop, crop.zoom * 1.1));
    else if (e.key === '-' || e.key === '_') set(zoomAt(frame, crop, crop.zoom / 1.1));
    else if (e.key === '0') reset();
    else return;
    e.preventDefault();
  }

  function onSlider(e: Event & { currentTarget: HTMLInputElement }): void {
    set(zoomAt(frame, crop, Math.pow(top, e.currentTarget.valueAsNumber / 1000)));
  }

  // ---- drag and drop anywhere on the dialog

  function files(e: DragEvent): boolean {
    return [...(e.dataTransfer?.types ?? [])].includes('Files');
  }
  function onDragOver(e: DragEvent): void {
    if (!files(e)) return;
    e.preventDefault();
    if (e.dataTransfer) e.dataTransfer.dropEffect = 'copy';
    over = true;
  }
  function onDragLeave(e: DragEvent): void {
    if (!dialog?.contains(e.relatedTarget as Node | null)) over = false;
  }
  function onDrop(e: DragEvent): void {
    if (!files(e)) return;
    e.preventDefault();
    over = false;
    void useFile(e.dataTransfer?.files[0]);
  }

  // ---- saving

  /** Draws the chosen square at |size| pixels, halving step by step from large sources (sharper than one jump). */
  function render(size: number): HTMLCanvasElement | null {
    if (!image) return null;
    const sq = sourceSquare(frame, crop);
    let src: CanvasImageSource = image;
    let sx = sq.sx;
    let sy = sq.sy;
    let side = sq.side;
    while (side > size * 2) {
      const half = Math.ceil(side / 2);
      const step = document.createElement('canvas');
      step.width = step.height = half;
      const ctx = step.getContext('2d');
      if (!ctx) return null;
      ctx.imageSmoothingQuality = 'high';
      ctx.drawImage(src, sx, sy, side, side, 0, 0, half, half);
      src = step;
      sx = sy = 0;
      side = half;
    }
    const out = document.createElement('canvas');
    out.width = out.height = size;
    const ctx = out.getContext('2d');
    if (!ctx) return null;
    ctx.imageSmoothingQuality = 'high';
    ctx.drawImage(src, sx, sy, side, side, 0, 0, size, size);
    return out;
  }

  const asDataUrl = (blob: Blob) =>
    new Promise<string>((resolve, reject) => {
      const reader = new FileReader();
      reader.onload = () => resolve(String(reader.result));
      reader.onerror = () => reject(reader.error);
      reader.readAsDataURL(blob);
    });

  async function save(e: SubmitEvent): Promise<void> {
    if ((e.submitter as HTMLButtonElement | null)?.value !== 'ok') return;
    e.preventDefault();
    if (!image || busy) return;
    busy = true;
    error = '';
    try {
      const canvas = render(OUTPUT_SIZE);
      const blob = canvas && (await encodePicture((type, q) => new Promise((resolve) => canvas.toBlob(resolve, type, q))));
      const url = blob ? await asDataUrl(blob) : '';
      if (!isPictureUrl(url)) {
        error = 'The picture could not be prepared. Try another image.';
        return;
      }
      if (await onSave(url)) dialog?.close();
    } catch {
      error = 'The picture could not be prepared. Try another image.';
    } finally {
      busy = false;
    }
  }
</script>

<!-- Native modal: traps focus, Escape cancels. The sheet comes from the kit (styles/kit.css), sizes from dialog.css. -->
<dialog
  bind:this={dialog}
  class="st-dialog picture-dialog"
  class:over
  aria-labelledby="picture-title"
  aria-describedby="picture-hint"
  onclose={onClose}
  ondragenter={onDragOver}
  ondragover={onDragOver}
  ondragleave={onDragLeave}
  ondrop={onDrop}
>
  <form method="dialog" onsubmit={save}>
    <h2 id="picture-title">Profile picture</h2>
    <p class="hint" id="picture-hint">
      {image ? 'Drag to place it, scroll or use the slider to zoom.' : 'Choose an image, or drop one here. It is cropped to a circle.'}
    </p>

    <div class="layout">
      <div class="stage" class:empty={!image} class:dragging>
        {#if image}
          <!-- A two-dimensional control of its own (drag, wheel, arrows, + and -): ARIA's "application" role, which
               Svelte counts as non-interactive. -->
          <!-- svelte-ignore a11y_no_noninteractive_tabindex, a11y_no_noninteractive_element_interactions -->
          <div
            bind:this={area}
            class="crop"
            id="picture-crop"
            tabindex="0"
            role="application"
            aria-label="Crop area"
            aria-describedby="picture-keys"
            onpointerdown={onPointerDown}
            onpointermove={onPointerMove}
            onpointerup={onPointerUp}
            onpointercancel={onPointerUp}
            onkeydown={onKeydown}
          >
            <canvas bind:this={view} class="view" aria-hidden="true"></canvas>
          </div>
          <div class="mask" aria-hidden="true"></div>
          <div class="ring" aria-hidden="true"></div>
          <span class="sr-only" id="picture-keys">Arrow keys move the picture, plus and minus zoom, 0 resets.</span>
        {:else}
          <button bind:this={chooseButton} type="button" class="drop" onclick={choose} disabled={busy}>
            <svg class="icon" width="24" height="24" viewBox="0 0 24 24" aria-hidden="true">
              <rect x="3.5" y="4.5" width="17" height="15" rx="2.5" />
              <circle cx="9" cy="10" r="1.75" />
              <path d="M4 17l4.5-4.5l3.5 3.5l3-3l5 5" />
            </svg>
            <span class="drop-title">{busy ? 'Opening…' : 'Choose an image'}</span>
            <span class="drop-hint">or drop it here</span>
          </button>
        {/if}
      </div>

      <div class="side">
        <span class="side-label" id="picture-preview-label">Preview</span>
        <div class="previews" role="group" aria-labelledby="picture-preview-label">
          {#each PREVIEWS as size, i (size)}
            <span class="preview" data-size={size}>
              {#if image}
                <canvas bind:this={previews[i]} class="preview-canvas" aria-hidden="true"></canvas>
              {:else}
                <Avatar {name} {color} {avatar} />
              {/if}
            </span>
          {/each}
        </div>
        <span class="side-note">PNG, JPEG, WebP or GIF up to 15 MB. Saved as a small 256 × 256 picture; syncs with the profile.</span>
      </div>
    </div>

    <div class="zoom" class:disabled={!image}>
      <svg class="icon" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><circle cx="11" cy="11" r="6" /><path d="M8.5 11h5M20 20l-4.5-4.5" /></svg>
      <Slider
        id="picture-zoom"
        value={sliderValue}
        min={0}
        max={1000}
        step={1}
        label="Zoom"
        valuetext="{Math.round(crop.zoom * 100)} %"
        disabled={!image || top <= 1}
        oninput={onSlider}
        class="zoom-slider"
      />
      <svg class="icon" width="18" height="18" viewBox="0 0 24 24" aria-hidden="true"
        ><circle cx="11" cy="11" r="6" /><path d="M8.5 11h5M11 8.5v5M20 20l-4.5-4.5" /></svg
      >
    </div>

    <p class="error" role="alert">{error}</p>

    <div class="actions">
      {#if image}
        <button type="button" class="button ghost" onclick={choose} disabled={busy}>Choose another…</button>
        <button type="button" class="button ghost" onclick={reset} disabled={busy || (crop.zoom === 1 && crop.x === 0 && crop.y === 0)}>Reset</button>
      {/if}
      <span class="grow"></span>
      <button class="button" value="">Cancel</button>
      <button class="button primary" value="ok" disabled={!image || busy}>{busy && image ? 'Saving…' : 'Save'}</button>
    </div>
  </form>
  <input
    bind:this={input}
    id="picture-file"
    class="file"
    type="file"
    accept="image/png,image/jpeg,image/webp,image/gif"
    tabindex="-1"
    aria-hidden="true"
    onchange={(e) => void useFile(e.currentTarget.files?.[0])}
  />
</dialog>

<style>
  .picture-dialog {
    --stage: 264px;
    --crop: 216px;
  }
  :global(.st .st-dialog.picture-dialog) {
    width: min(540px, calc(100vw - 32px));
  }
  .picture-dialog.over {
    box-shadow:
      var(--rim),
      var(--shadow-3),
      0 0 0 2px var(--accent);
  }
  .layout {
    display: flex;
    gap: var(--space-6);
    margin-top: var(--space-4);
  }

  /* The stage: the image under a round window; outside the window it is dimmed. */
  .stage {
    position: relative;
    flex: none;
    width: var(--stage);
    height: var(--stage);
    overflow: hidden;
    border-radius: var(--radius-lg);
    background:
      repeating-conic-gradient(light-dark(rgb(19 18 26 / 0.05), rgb(247 247 250 / 0.05)) 0 25%, transparent 0 50%) 0 0 /
        16px 16px,
      var(--surface);
    box-shadow: inset 0 0 0 0.5px var(--border-strong);
  }
  .stage.empty {
    background: var(--st-inset, var(--surface-hover));
  }
  .crop {
    width: var(--stage);
    height: var(--stage);
    cursor: grab;
    touch-action: none;
    outline: none;
  }
  .view {
    display: block;
    width: var(--stage);
    height: var(--stage);
  }
  .stage.dragging .crop {
    cursor: grabbing;
  }
  .mask,
  .ring {
    position: absolute;
    pointer-events: none;
  }
  .mask {
    inset: 0;
    background: radial-gradient(
      circle at center,
      transparent calc(var(--crop) / 2 - 0.5px),
      light-dark(rgb(19 18 26 / 0.5), rgb(0 0 0 / 0.6)) calc(var(--crop) / 2)
    );
  }
  .ring {
    top: calc((var(--stage) - var(--crop)) / 2);
    left: calc((var(--stage) - var(--crop)) / 2);
    width: var(--crop);
    height: var(--crop);
    border-radius: 50%;
    box-shadow:
      0 0 0 1px rgb(255 255 255 / 0.85),
      0 0 0 2px rgb(0 0 0 / 0.12);
    transition: box-shadow var(--motion-micro) var(--ease-standard);
  }
  .crop:focus-visible ~ .ring {
    box-shadow:
      0 0 0 1px rgb(255 255 255 / 0.9),
      0 0 0 3px var(--focus-ring);
  }
  .stage:not(.empty) {
    animation: picture-in var(--motion-standard) var(--ease-out);
  }
  @keyframes picture-in {
    from {
      opacity: 0;
    }
  }

  /* Before an image: one large, quiet target. */
  .drop {
    display: grid;
    place-content: center;
    justify-items: center;
    gap: var(--space-1);
    width: 100%;
    height: 100%;
    border: 0;
    border-radius: inherit;
    background: none;
    color: var(--text-secondary);
    font: inherit;
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard);
  }
  .drop::before {
    content: '';
    position: absolute;
    top: calc((var(--stage) - var(--crop)) / 2);
    left: calc((var(--stage) - var(--crop)) / 2);
    width: var(--crop);
    height: var(--crop);
    border-radius: 50%;
    border: 1.5px dashed var(--border-strong);
    transition: border-color var(--motion-micro) var(--ease-standard);
    pointer-events: none;
  }
  .drop:hover,
  .over .drop {
    background: var(--surface-hover);
    color: var(--text-primary);
    transition-duration: var(--motion-instant);
  }
  .drop:hover::before,
  .over .drop::before {
    border-color: var(--accent);
  }
  .drop:focus-visible {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: -4px;
  }
  .drop .icon {
    width: 24px;
    height: 24px;
    margin-bottom: var(--space-1);
  }
  .drop-title {
    color: var(--text-primary);
    font-size: var(--text-base);
    font-weight: var(--weight-medium);
  }
  .drop-hint {
    font-size: var(--text-sm);
  }

  .side {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
    min-width: 0;
    padding-top: var(--space-1);
  }
  .side-label {
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
  }
  .previews {
    display: flex;
    align-items: flex-end;
    gap: var(--space-4);
  }
  .preview {
    display: grid;
    place-items: center;
    overflow: hidden;
    border-radius: 50%;
    box-shadow: 0 0 0 0.5px var(--border-strong);
  }
  .preview[data-size='56'] {
    --avatar-size: 56px;
    width: 56px;
    height: 56px;
  }
  .preview[data-size='32'] {
    --avatar-size: 32px;
    width: 32px;
    height: 32px;
  }
  .preview[data-size='20'] {
    --avatar-size: 20px;
    width: 20px;
    height: 20px;
  }
  .preview-canvas {
    display: block;
    width: 100%;
    height: 100%;
  }
  .side-note {
    margin-top: auto;
    color: var(--text-tertiary);
    font-size: var(--text-sm);
    line-height: 1.45;
  }

  .zoom {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    width: var(--stage);
    margin-top: var(--space-4);
    color: var(--text-secondary);
  }
  .zoom.disabled {
    color: var(--text-disabled);
  }
  .zoom :global(.zoom-slider) {
    flex: 1;
    min-width: 0;
  }
  .error {
    min-height: 18px;
    margin: var(--space-2) 0 0;
    color: var(--danger);
    font-size: var(--text-sm);
  }
  .error:empty {
    visibility: hidden;
  }
  .actions .grow {
    flex: 1;
  }
  .st-dialog .actions {
    margin-top: var(--space-3);
  }
  .file {
    display: none;
  }

  @media (max-width: 560px) {
    .layout {
      flex-direction: column;
      gap: var(--space-4);
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .stage:not(.empty) {
      animation: none;
    }
    .ring,
    .drop,
    .drop::before {
      transition: none;
    }
  }
  @media (forced-colors: active) {
    .ring {
      forced-color-adjust: none;
      box-shadow: 0 0 0 2px Highlight;
    }
    .mask {
      forced-color-adjust: none;
    }
  }
</style>
