<script lang="ts">
  // veyra://screenshot/ (PG-007): the screenshot tool, in its overlay exactly over the page area
  // (app/features/screenshot/screenshot_overlay.h). The page under it is frozen: the browser hands over the
  // picture it took when the tool opened (screenshot.init) and this page shows it 1:1, so what the user selects is
  // what was on the screen. Steps: pick (a dragged region, the visible area, the full page or an element), then a
  // compact editor (crop, redact, highlight, arrow, undo), then Copy / Save / Vault. Esc closes at every step (the
  // browser handles it, so it works before this page has loaded).
  import { onMount, tick } from 'svelte';
  import { connectPage } from '../../lib/page-bridge';
  import {
    MIN_REGION,
    TOOLS,
    arrowHead,
    clip,
    cropOf,
    fromBase64,
    fromPoints,
    inside,
    parseInit,
    redactBlock,
    sizeLabel,
    stepFrom,
    strokeWidth,
    toBase64,
    toImagePixels,
    type InitReply,
    type Rect,
    type Step,
    type Tool,
  } from './shot';

  type Mode = 'region' | 'visible' | 'full' | 'element';
  type Stage = 'loading' | 'pick' | 'busy' | 'edit' | 'error';
  type Format = 'png' | 'jpeg';

  const bridge = connectPage();
  const MODES: { id: Mode; label: string; key: string }[] = [
    { id: 'region', label: 'Region', key: 'R' },
    { id: 'visible', label: 'Visible', key: 'V' },
    { id: 'full', label: 'Full page', key: 'F' },
    { id: 'element', label: 'Element', key: 'E' },
  ];
  const TOOL_LABEL: Record<Tool, string> = { crop: 'Crop', redact: 'Redact', box: 'Highlight', arrow: 'Arrow' };
  const ICON: Record<Tool | 'undo', string> = {
    crop: 'M7 3v14h14M3 7h14v14',
    redact: 'M4 4h6v6H4zM14 4h6v6h-6zM4 14h6v6H4zM14 14h6v6h-6z',
    box: 'M5 5h14v14H5z',
    arrow: 'M5 19L19 5M10 5h9v9',
    undo: 'M9 14L4 9l5-5M4 9h10a6 6 0 0 1 0 12h-3',
  };
  const mac = new URLSearchParams(location.hash.slice(1)).get('mac') === '1';
  const mod = mac ? '⌘' : 'Ctrl+';

  let stage = $state<Stage>('loading');
  let mode = $state<Mode>('region');
  let info = $state.raw<InitReply | null>(null);
  let status = $state('');
  let format = $state<Format>(localStorage.getItem('screenshot.format') === 'jpeg' ? 'jpeg' : 'png');

  // Pick stage (overlay CSS px).
  let backdrop: HTMLCanvasElement | undefined = $state();
  let frozen: ImageBitmap | null = null;
  let drag = $state.raw<{ x0: number; y0: number; rect: Rect } | null>(null);
  let hover = $state.raw<{ rect: Rect; doc: Rect } | null>(null);
  let hitBusy = false;
  let hitNext: [number, number] | null = null;

  // Edit stage (picture px).
  let base: HTMLCanvasElement | null = null; // The picked picture, before any editing.
  let original: 'frozen' | 'capture' | null = null; // |base| is this picture unchanged (sent back without re-encoding).
  let scale = $state(1); // Device px per overlay CSS px.
  let view: HTMLCanvasElement | undefined = $state();
  let steps = $state.raw<Step[]>([]);
  let tool = $state<Tool>('box');
  let editDrag = $state.raw<{ x0: number; y0: number; x1: number; y1: number } | null>(null);
  let outSize = $state.raw({ width: 0, height: 0 });
  let truncated = $state(false);
  let working = $state(false);

  const regionLabel = $derived.by(() => {
    if (!drag || !info) return '';
    const px = toImagePixels(drag.rect, info.viewWidth, info.viewHeight, info.width, info.height);
    return sizeLabel(px.width, px.height);
  });

  function fail(message: string): void {
    status = message;
    stage = 'error';
  }

  async function bitmapOf(b64: string, mime = 'image/png'): Promise<ImageBitmap> {
    // The page's CSP allows no blob: images; a bitmap decodes the bytes without one.
    const bytes = fromBase64(b64);
    return createImageBitmap(new Blob([bytes.buffer as ArrayBuffer], { type: mime }));
  }

  // ------------------------------------------------------------------------------------------------ pick stage

  function local(e: PointerEvent): [number, number] {
    return [e.clientX, e.clientY];
  }

  function onPickDown(e: PointerEvent): void {
    if (stage !== 'pick' || e.button !== 0 || !info) return;
    if (mode === 'visible') return void pickVisible();
    if (mode === 'full') return void pickFull();
    if (mode === 'element') return void pickElement();
    const [x, y] = local(e);
    (e.currentTarget as HTMLElement).setPointerCapture(e.pointerId);
    drag = { x0: x, y0: y, rect: { x, y, width: 0, height: 0 } };
  }

  function onPickMove(e: PointerEvent): void {
    if (stage !== 'pick' || !info) return;
    const [x, y] = local(e);
    if (drag) {
      drag = { ...drag, rect: clip(fromPoints(drag.x0, drag.y0, x, y), info.viewWidth, info.viewHeight) };
    } else if (mode === 'element') {
      requestHit(x, y);
    }
  }

  function onPickUp(): void {
    if (!drag || !info) return;
    const r = drag.rect;
    drag = null;
    if (r.width < MIN_REGION || r.height < MIN_REGION) return;
    void edit(cut(toImagePixels(r, info.viewWidth, info.viewHeight, info.width, info.height)), null);
  }

  function requestHit(x: number, y: number): void {
    if (hitBusy) {
      hitNext = [x, y];
      return;
    }
    hitBusy = true;
    bridge
      .call('screenshot.hit', { x, y })
      .then((v) => {
        const o = v as { rect?: Rect; doc?: Rect };
        if (stage === 'pick' && mode === 'element') hover = o.rect && o.doc ? { rect: o.rect, doc: o.doc } : null;
      })
      .catch(() => (hover = null))
      .finally(() => {
        hitBusy = false;
        const next = hitNext;
        hitNext = null;
        if (next) requestHit(next[0], next[1]);
      });
  }

  /** The frozen picture's pixels |r| as a canvas. */
  function cut(r: Rect): HTMLCanvasElement {
    const c = document.createElement('canvas');
    c.width = Math.max(1, r.width);
    c.height = Math.max(1, r.height);
    c.getContext('2d')?.drawImage(frozen as ImageBitmap, r.x, r.y, r.width, r.height, 0, 0, r.width, r.height);
    return c;
  }

  function pickVisible(): void {
    if (!info) return;
    void edit(cut({ x: 0, y: 0, width: info.width, height: info.height }), 'frozen');
  }

  async function capture(args: Record<string, unknown>, label: string): Promise<void> {
    stage = 'busy';
    status = label;
    try {
      const v = (await bridge.call('screenshot.capture', args)) as { png?: string; truncated?: boolean };
      if (typeof v.png !== 'string') throw new Error('no picture');
      const bmp = await bitmapOf(v.png);
      const c = document.createElement('canvas');
      c.width = bmp.width;
      c.height = bmp.height;
      c.getContext('2d')?.drawImage(bmp, 0, 0);
      bmp.close();
      truncated = v.truncated === true;
      await edit(c, 'capture');
    } catch {
      fail('This page could not be captured.');
    }
  }

  function pickFull(): Promise<void> {
    return capture({ kind: 'full' }, 'Capturing the full page…');
  }

  async function pickElement(): Promise<void> {
    if (!hover || !info) return;
    const { rect, doc } = hover;
    hover = null;
    if (inside(rect, info.viewWidth, info.viewHeight)) {
      return edit(cut(toImagePixels(rect, info.viewWidth, info.viewHeight, info.width, info.height)), null);
    }
    return capture({ kind: 'element', doc }, 'Capturing the element…');
  }

  function setMode(next: Mode): void {
    mode = next;
    hover = null;
    drag = null;
    if (next === 'visible') pickVisible();
    else if (next === 'full') void pickFull();
  }

  // ------------------------------------------------------------------------------------------------ edit stage

  async function edit(picture: HTMLCanvasElement, from: 'frozen' | 'capture' | null): Promise<void> {
    base = picture;
    original = from;
    steps = [];
    status = '';
    stage = 'edit';
    if (from !== 'capture') truncated = false;
    await tick();
    render();
  }

  let accent = '';
  function annotationColor(): string {
    if (accent) return accent;
    const probe = document.createElement('span');
    probe.style.color = 'var(--accent)';
    document.body.append(probe);
    accent = getComputedStyle(probe).color || 'currentColor';
    probe.remove();
    return accent;
  }

  /** Draws |base| with |list| into |out| (sized to the crop). */
  function paint(out: HTMLCanvasElement, list: readonly Step[]): void {
    if (!base) return;
    const crop = cropOf(list, base.width, base.height);
    out.width = crop.width;
    out.height = crop.height;
    const ctx = out.getContext('2d');
    if (!ctx) return;
    ctx.drawImage(base, crop.x, crop.y, crop.width, crop.height, 0, 0, crop.width, crop.height);
    ctx.save();
    ctx.translate(-crop.x, -crop.y);
    const color = annotationColor();
    const lw = strokeWidth(scale);
    for (const s of list) {
      if (s.tool === 'redact') {
        const r = clip(s.rect, base.width, base.height);
        const b = redactBlock(scale);
        const w = Math.max(1, Math.ceil(r.width / b));
        const h = Math.max(1, Math.ceil(r.height / b));
        const tmp = document.createElement('canvas');
        tmp.width = w;
        tmp.height = h;
        const t = tmp.getContext('2d');
        if (!t || r.width < 1 || r.height < 1) continue;
        t.imageSmoothingQuality = 'high';
        t.drawImage(out, r.x - crop.x, r.y - crop.y, r.width, r.height, 0, 0, w, h);
        ctx.imageSmoothingEnabled = false;
        ctx.drawImage(tmp, 0, 0, w, h, r.x, r.y, r.width, r.height);
        ctx.imageSmoothingEnabled = true;
      } else if (s.tool === 'box') {
        ctx.strokeStyle = color;
        ctx.lineWidth = lw;
        ctx.lineJoin = 'round';
        ctx.strokeRect(s.rect.x + lw / 2, s.rect.y + lw / 2, Math.max(0, s.rect.width - lw), Math.max(0, s.rect.height - lw));
      } else if (s.tool === 'arrow') {
        const head = arrowHead(s.x0, s.y0, s.x1, s.y1, lw * 5);
        ctx.strokeStyle = color;
        ctx.fillStyle = color;
        ctx.lineWidth = lw;
        ctx.lineCap = 'round';
        ctx.beginPath();
        ctx.moveTo(s.x0, s.y0);
        // The line stops inside the head, so its round cap does not poke through the tip.
        ctx.lineTo((head[1][0] + head[2][0]) / 2, (head[1][1] + head[2][1]) / 2);
        ctx.stroke();
        ctx.beginPath();
        ctx.moveTo(...head[0]);
        ctx.lineTo(...head[1]);
        ctx.lineTo(...head[2]);
        ctx.closePath();
        ctx.fill();
      }
    }
    ctx.restore();
  }

  function render(): void {
    if (!view || !base) return;
    paint(view, steps);
    outSize = { width: view.width, height: view.height };
  }

  /** The picture px under a pointer event (in the uncropped picture's coordinates). */
  function picturePoint(e: PointerEvent): [number, number] {
    if (!view || !base) return [0, 0];
    const box = view.getBoundingClientRect();
    const crop = cropOf(steps, base.width, base.height);
    const sx = view.width / Math.max(1, box.width);
    const sy = view.height / Math.max(1, box.height);
    const x = Math.min(Math.max((e.clientX - box.left) * sx, 0), view.width) + crop.x;
    const y = Math.min(Math.max((e.clientY - box.top) * sy, 0), view.height) + crop.y;
    return [x, y];
  }

  function onEditDown(e: PointerEvent): void {
    if (e.button !== 0 || working) return;
    const [x, y] = picturePoint(e);
    (e.currentTarget as HTMLElement).setPointerCapture(e.pointerId);
    editDrag = { x0: x, y0: y, x1: x, y1: y };
  }

  function onEditMove(e: PointerEvent): void {
    if (!editDrag) return;
    const [x, y] = picturePoint(e);
    editDrag = { ...editDrag, x1: x, y1: y };
    if (view) paint(view, preview());
  }

  function preview(): Step[] {
    if (!editDrag) return steps;
    const s = stepFrom(tool, editDrag.x0, editDrag.y0, editDrag.x1, editDrag.y1, 1);
    // A crop in progress shows as a box (the picture shrinks only when the drag ends).
    if (s && s.tool === 'crop') return [...steps, { tool: 'box', rect: s.rect }];
    return s ? [...steps, s] : steps;
  }

  function onEditUp(): void {
    if (!editDrag) return;
    const s = stepFrom(tool, editDrag.x0, editDrag.y0, editDrag.x1, editDrag.y1, Math.max(4, 4 * scale));
    editDrag = null;
    if (s) steps = [...steps, s];
    render();
  }

  function undo(): void {
    if (!steps.length) return;
    steps = steps.slice(0, -1);
    render();
  }

  // ---------------------------------------------------------------------------------------------------- output

  async function encode(as: Format): Promise<Record<string, unknown>> {
    if (!steps.length && original && as === 'png') return { original };
    const out = document.createElement('canvas');
    paint(out, steps);
    const blob = await new Promise<Blob | null>((resolve) =>
      out.toBlob(resolve, as === 'jpeg' ? 'image/jpeg' : 'image/png', as === 'jpeg' ? 0.92 : undefined),
    );
    out.width = out.height = 0;
    if (!blob) throw new Error('encode');
    return { data: toBase64(new Uint8Array(await blob.arrayBuffer())) };
  }

  async function run(cmd: string, as: Format, done: (reply: Record<string, unknown>) => string): Promise<void> {
    if (working) return;
    working = true;
    status = 'Working…';
    try {
      const args = await encode(as);
      const reply = (await bridge.call(cmd, { ...args, format: as })) as Record<string, unknown>;
      status = done(reply);
    } catch {
      status = cmd === 'screenshot.copy' ? 'Could not copy the picture.' : cmd === 'screenshot.save' ? 'Could not save the picture.' : 'Could not send the picture to the Vault.';
    } finally {
      working = false;
    }
  }

  const copy = () => run('screenshot.copy', 'png', () => 'Copied to the clipboard');
  const save = () =>
    run('screenshot.save', format, (r) => `Saved to Downloads as ${typeof r.name === 'string' ? r.name : 'a picture'}`);
  const toVault = () => run('screenshot.vault', format, () => 'Sent to the Vault');
  const close = () => void bridge.call('screenshot.close').catch(() => undefined);

  function setFormat(next: Format): void {
    format = next;
    localStorage.setItem('screenshot.format', next);
  }

  function onkeydown(e: KeyboardEvent): void {
    // The browser closes the overlay on Esc before the page sees it; this is the fallback.
    if (e.key === 'Escape') return close();
    const primary = mac ? e.metaKey : e.ctrlKey;
    if (stage === 'pick' && !primary && !e.altKey) {
      const m = MODES.find((x) => x.key === e.key.toUpperCase());
      if (m && (e.target as HTMLElement | null)?.tagName !== 'SELECT') {
        e.preventDefault();
        setMode(m.id);
      }
      return;
    }
    if (stage !== 'edit' || !primary || e.altKey) return;
    const k = e.key.toLowerCase();
    if (k === 'z' && !e.shiftKey) undo();
    else if (k === 'c' && !e.shiftKey) void copy();
    else if (k === 's' && !e.shiftKey) void save();
    else return;
    e.preventDefault();
  }

  onMount(() => {
    void (async () => {
      try {
        const init = parseInit(await bridge.call('screenshot.init'));
        if (!init) return fail('This page could not be captured.');
        frozen = await bitmapOf(init.png);
        info = { ...init, png: '' };
        scale = init.width / init.viewWidth;
        stage = 'pick';
        await tick();
        if (backdrop) {
          backdrop.width = init.width;
          backdrop.height = init.height;
          backdrop.getContext('2d')?.drawImage(frozen, 0, 0);
        }
        document.documentElement.dataset.ready = '1';
      } catch {
        fail('This page could not be captured.');
      }
    })();
    return () => frozen?.close();
  });
</script>

<svelte:window {onkeydown} />

<div class="shot" class:editing={stage === 'edit' || stage === 'busy'}>
  {#if info}
    <canvas class="frozen" bind:this={backdrop} style:width="{info.viewWidth}px" style:height="{info.viewHeight}px" aria-hidden="true"></canvas>
  {/if}

  {#if stage === 'pick'}
    <!-- svelte-ignore a11y_no_static_element_interactions -->
    <div
      class="surface"
      class:cross={mode === 'region'}
      class:pointer={mode === 'element'}
      onpointerdown={onPickDown}
      onpointermove={onPickMove}
      onpointerup={onPickUp}
      onpointercancel={() => (drag = null)}
      onpointerleave={() => mode === 'element' && (hover = null)}
    >
      {#if drag && drag.rect.width > 0}
        <div class="hole" style:left="{drag.rect.x}px" style:top="{drag.rect.y}px" style:width="{drag.rect.width}px" style:height="{drag.rect.height}px">
          <span class="size" class:below={drag.rect.y < 32}>{regionLabel}</span>
        </div>
      {:else if hover}
        <div class="hole element" style:left="{hover.rect.x}px" style:top="{hover.rect.y}px" style:width="{hover.rect.width}px" style:height="{hover.rect.height}px"></div>
      {:else}
        <div class="dim"></div>
        <p class="hint">
          {mode === 'element' ? 'Point at a part of the page and click it' : 'Drag to select an area'}
        </p>
      {/if}
    </div>
  {/if}

  {#if stage === 'edit' || stage === 'busy'}
    <div class="dim solid"></div>
    {#if stage === 'edit'}
      <div class="stage">
        <canvas
          class="picture"
          bind:this={view}
          style:max-width="min(100%, {outSize.width / scale}px)"
          aria-label="Screenshot, {sizeLabel(outSize.width, outSize.height)} pixels. Drag on it to {TOOL_LABEL[tool].toLowerCase()}."
          onpointerdown={onEditDown}
          onpointermove={onEditMove}
          onpointerup={onEditUp}
          onpointercancel={() => {
            editDrag = null;
            render();
          }}
        ></canvas>
        {#if truncated}<p class="note">The page is very long: the picture keeps its top part.</p>{/if}
      </div>
    {/if}
  {/if}

  {#if stage !== 'loading'}
    <div class="bar" role="toolbar" aria-label="Screenshot" aria-orientation="horizontal">
      {#if stage === 'pick'}
        <div class="seg" role="radiogroup" aria-label="What to capture">
          {#each MODES as m (m.id)}
            <button
              type="button"
              role="radio"
              aria-checked={mode === m.id}
              class:on={mode === m.id}
              title="{m.label} ({m.key})"
              onclick={() => setMode(m.id)}>{m.label}</button
            >
          {/each}
        </div>
      {:else if stage === 'edit'}
        <div class="seg" role="radiogroup" aria-label="Edit tool">
          {#each TOOLS as t (t)}
            <button type="button" role="radio" aria-checked={tool === t} class="icon-btn" class:on={tool === t} title={TOOL_LABEL[t]} aria-label={TOOL_LABEL[t]} onclick={() => (tool = t)}>
              <svg width="16" height="16" viewBox="0 0 24 24" aria-hidden="true"><path d={ICON[t]} /></svg>
            </button>
          {/each}
        </div>
        <button type="button" class="icon-btn" title="Undo ({mod}Z)" aria-label="Undo" disabled={!steps.length} onclick={undo}>
          <svg width="16" height="16" viewBox="0 0 24 24" aria-hidden="true"><path d={ICON.undo} /></svg>
        </button>
        <span class="sep" aria-hidden="true"></span>
        <span class="dims" aria-hidden="true">{sizeLabel(outSize.width, outSize.height)}</span>
        <button type="button" class="act" disabled={working} title="Copy ({mod}C)" onclick={copy}>Copy</button>
        <div class="save">
          <button type="button" class="act" disabled={working} title="Save to Downloads ({mod}S)" onclick={save}>Save</button>
          <select aria-label="File type" value={format} onchange={(e) => setFormat((e.currentTarget as HTMLSelectElement).value === 'jpeg' ? 'jpeg' : 'png')}>
            <option value="png">PNG</option>
            <option value="jpeg">JPEG</option>
          </select>
        </div>
        {#if info?.vault}
          <button type="button" class="act" disabled={working} onclick={toVault}>Vault</button>
        {/if}
      {:else}
        <span class="status-only">{status}</span>
      {/if}
      <span class="sep" aria-hidden="true"></span>
      <button type="button" class="act quiet" title="Close (Esc)" onclick={close}>{stage === 'edit' ? 'Done' : 'Cancel'}</button>
    </div>
    <p class="status" role="status" aria-live="polite">{stage === 'edit' ? status : ''}</p>
  {/if}
</div>

<style>
  :global(html.screenshot-page),
  :global(html.screenshot-page body) {
    height: 100%;
    overflow: hidden;
    background: transparent;
  }
  :global(html.screenshot-page body) {
    user-select: none;
  }

  .shot {
    position: fixed;
    inset: 0;
    overflow: hidden;
  }

  .frozen {
    position: absolute;
    inset-block-start: 0;
    left: 0;
    display: block;
  }

  .surface {
    position: absolute;
    inset: 0;
    cursor: default;
    touch-action: none;
  }
  .surface.cross {
    cursor: crosshair;
  }
  .surface.pointer {
    cursor: pointer;
  }

  .dim {
    position: absolute;
    inset: 0;
    background: color-mix(in oklab, var(--bg) 28%, rgb(0 0 0 / 0.38));
  }
  .dim.solid {
    background: color-mix(in oklab, var(--bg) 70%, rgb(0 0 0 / 0.5));
  }

  /* A selection: the page shows through, everything around it is dimmed (one shadow, no extra layers). */
  .hole {
    position: absolute;
    box-shadow: 0 0 0 100vmax color-mix(in oklab, var(--bg) 28%, rgb(0 0 0 / 0.38));
    outline: 1px solid var(--accent);
    pointer-events: none;
  }
  .hole.element {
    outline-width: 2px;
    background: color-mix(in oklab, var(--accent) 10%, transparent);
  }

  .size {
    position: absolute;
    inset-block-end: calc(100% + 6px);
    inset-inline-start: 0;
    padding: 2px 8px;
    border-radius: var(--radius-sm);
    background: var(--surface-raised);
    box-shadow: var(--shadow-popover);
    color: var(--text-primary);
    font: var(--weight-medium) var(--text-xs) / 1.6 var(--font-ui);
    font-variant-numeric: tabular-nums;
    white-space: nowrap;
  }
  .size.below {
    inset-block: calc(100% + 6px) auto;
  }

  .hint {
    position: absolute;
    top: 38%;
    left: 50%;
    translate: -50% 0;
    margin: 0;
    padding: 8px 14px;
    border-radius: var(--radius-full);
    background: var(--surface-raised);
    box-shadow: var(--shadow-popover);
    color: var(--text-secondary);
    font-size: var(--text-sm);
    pointer-events: none;
  }

  .stage {
    position: absolute;
    inset: 16px 16px 76px;
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: var(--space-2);
    min-height: 0;
  }
  .picture {
    display: block;
    max-height: 100%;
    min-height: 0;
    object-fit: contain;
    border-radius: var(--radius-sm);
    box-shadow: var(--shadow-3);
    cursor: crosshair;
    touch-action: none;
  }
  .note {
    margin: 0;
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }

  .bar {
    position: absolute;
    bottom: 18px;
    left: 50%;
    translate: -50% 0;
    display: flex;
    align-items: center;
    gap: var(--space-1);
    max-width: calc(100% - 24px);
    padding: 5px;
    border: var(--border-w) solid var(--border);
    border-radius: var(--radius-lg);
    background: var(--surface-raised);
    box-shadow: var(--rim), var(--shadow-popover);
    color: var(--text-primary);
    font-size: var(--text-sm);
    white-space: nowrap;
  }
  @media (prefers-reduced-motion: no-preference) {
    .bar {
      animation: rise var(--motion-standard) var(--ease-out);
    }
  }
  @keyframes rise {
    from {
      opacity: 0;
      translate: -50% 6px;
    }
  }

  .seg {
    display: flex;
    gap: 2px;
    padding: 2px;
    border-radius: var(--radius-md);
    background: var(--surface);
  }

  button {
    height: 30px;
    padding: 0 12px;
    border: 0;
    border-radius: var(--radius-sm);
    background: transparent;
    color: var(--text-secondary);
    font-weight: var(--weight-medium);
    cursor: pointer;
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  button:hover:not(:disabled) {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  button:active:not(:disabled) {
    background: var(--surface-pressed);
  }
  button:disabled {
    color: var(--text-disabled);
    cursor: default;
  }
  button.on {
    background: var(--surface-raised);
    box-shadow: var(--shadow-1);
    color: var(--text-primary);
  }
  button:focus-visible,
  select:focus-visible {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 1px;
  }
  .icon-btn {
    display: grid;
    place-items: center;
    width: 32px;
    padding: 0;
  }
  .icon-btn svg {
    fill: none;
    stroke: currentColor;
    stroke-width: 1.8;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  .act {
    color: var(--text-primary);
  }
  .act.quiet {
    color: var(--text-secondary);
  }

  .save {
    display: flex;
    align-items: center;
  }
  select {
    height: 26px;
    padding: 0 4px;
    border: var(--border-w) solid var(--border);
    border-radius: var(--radius-sm);
    background: var(--surface);
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }

  .sep {
    width: 1px;
    height: 18px;
    margin: 0 4px;
    background: var(--border);
  }
  .dims {
    padding: 0 6px;
    color: var(--text-tertiary);
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
  }
  .status-only {
    padding: 0 10px;
    color: var(--text-secondary);
  }

  .status {
    position: absolute;
    bottom: 64px;
    left: 50%;
    translate: -50% 0;
    margin: 0;
    color: var(--text-primary);
    font-size: var(--text-sm);
    text-shadow: 0 1px 2px color-mix(in oklab, var(--bg) 80%, transparent);
    pointer-events: none;
  }
</style>
