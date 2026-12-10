<script lang="ts">
  // The widget grid (WRK-005): 12 columns of 72 px rows from 720 px wide (fewer columns below, read-only order),
  // every card placed by transform so moves glide (reduced motion: they jump). Edit mode: drag a card to move it
  // (the others make room and float up; a dashed outline shows where it lands), drag its corner to resize (snaps to
  // whole cells), arrow keys move the focused card, Shift+arrows resize it, Delete removes it, Enter opens its
  // settings. Layout math: grid.ts; moves and resizes: arrange.ts (loaded with edit mode).
  import { onMount } from 'svelte';
  import Frame from './Frame.svelte';
  import { columnsFor, COLS, metrics, reflow, toPixels, bottom, type Box } from './grid';
  import { isWidgetType, SPECS, type Cfg, type Widget } from './model';

  let {
    widgets,
    editing,
    onlayout,
    onremove,
    onsettings,
    onupdate,
    oncache,
    onannounce,
  }: {
    widgets: Widget[];
    editing: boolean;
    onlayout: (boxes: Box[]) => void;
    onremove: (id: string) => void;
    onsettings: (id: string) => void;
    onupdate: (id: string, patch: Cfg, undo?: boolean) => void;
    oncache: (id: string, patch: Cfg) => void;
    onannounce: (text: string) => void;
  } = $props();

  let el: HTMLDivElement;
  let width = $state(0);
  const rtl = getComputedStyle(document.documentElement).direction === 'rtl';
  const cols = $derived(columnsFor(width));
  const narrow = $derived(cols < COLS);
  const m = $derived(metrics(width || 960, cols));
  const boxes = $derived(widgets.map(({ id, x, y, w, h }) => ({ id, x, y, w, h })));

  interface Drag {
    id: string;
    mode: 'move' | 'resize';
    pointer: number;
    startX: number;
    startY: number;
    origin: Box[];
    box: Box;
    dx: number;
    dy: number;
  }
  let drag = $state.raw<Drag | null>(null);
  let preview = $state.raw<Box[] | null>(null);
  // The layout shown: the drag's preview, else the stored one (reflowed on narrow pages).
  const shown = $derived(preview ?? (narrow ? reflow(boxes, cols) : boxes));
  const byId = $derived(new Map(shown.map((b) => [b.id, b])));
  const rows = $derived(bottom(shown) + (drag ? 4 : 0));
  const height = $derived(rows ? rows * (m.rowH + m.gap) - m.gap : 0);

  // Cards that arrive after the first paint (added, undone, a layout picked) grow in (CSS @starting-style on .ready).
  let ready = $state(false);
  onMount(() => {
    const ro = new ResizeObserver(() => (width = el.clientWidth));
    ro.observe(el);
    width = el.clientWidth;
    const raf = requestAnimationFrame(() => requestAnimationFrame(() => (ready = true)));
    return () => {
      ro.disconnect();
      cancelAnimationFrame(raf);
    };
  });

  const limits = (w: Widget) => (isWidgetType(w.type) ? SPECS[w.type] : { minW: 1, minH: 1, maxW: COLS, maxH: 12 });

  // Moves and resizes (arrange.ts): loaded the first time edit mode starts.
  let A: typeof import('./arrange') | null = null;
  $effect(() => {
    if (editing && !A) void import('./arrange').then((m) => (A = m));
  });

  function down(e: PointerEvent, w: Widget, mode: 'move' | 'resize') {
    if (!editing || narrow || e.button !== 0 || !A) return;
    const t = e.target as HTMLElement;
    if (mode === 'move' && t.closest('button, input, a, select, textarea, [data-nodrag]')) return;
    e.preventDefault();
    (e.currentTarget as HTMLElement).setPointerCapture(e.pointerId);
    const box = boxes.find((b) => b.id === w.id);
    if (!box) return;
    startScroll = scrollY;
    drag = { id: w.id, mode, pointer: e.pointerId, startX: e.clientX, startY: e.clientY, origin: boxes, box, dx: 0, dy: 0 };
  }

  let scrollTimer: ReturnType<typeof setInterval> | undefined;
  let startScroll = 0;
  function move(e: PointerEvent) {
    const d = drag;
    if (!d || !A || e.pointerId !== d.pointer) return;
    const dx = (e.clientX - d.startX) * (rtl ? -1 : 1);
    const dy = e.clientY - d.startY + (scrollY - startScroll);
    drag = { ...d, dx, dy };
    preview = A.dragLayout(d, dx, dy, m, cols, limits(widgets.find((x) => x.id === d.id)!));
    // Near the window's bottom or top edge: scroll along.
    clearInterval(scrollTimer);
    const edge = e.clientY > innerHeight - 48 ? 12 : e.clientY < 48 ? -12 : 0;
    if (edge) scrollTimer = setInterval(() => scrollBy(0, edge), 16);
  }

  function up(e: PointerEvent) {
    const d = drag;
    if (!d || e.pointerId !== d.pointer) return;
    clearInterval(scrollTimer);
    const done = preview && A ? A.settle(preview, d.origin, d.id, d.mode) : null;
    drag = null;
    preview = null;
    if (done) {
      onlayout(done.layout);
      onannounce(done.text);
    }
  }

  function key(e: KeyboardEvent, w: Widget) {
    if (!editing || !A || e.target !== e.currentTarget) return;
    const next = narrow ? null : A.keyLayout(boxes, w.id, e.key, e.shiftKey, rtl, limits(w), cols);
    if (next) {
      e.preventDefault();
      const done = A.settle(next, boxes, w.id, e.shiftKey ? 'resize' : 'move');
      if (done) {
        onlayout(done.layout);
        onannounce(done.text);
      }
    } else if (e.key === 'Delete' || e.key === 'Backspace') {
      e.preventDefault();
      onremove(w.id);
    } else if (e.key === 'Enter' && isWidgetType(w.type)) {
      e.preventDefault();
      onsettings(w.id);
    }
  }
</script>

<div
  class="grid"
  class:ready
  class:editing
  class:dragging={!!drag}
  bind:this={el}
  style:height="{height}px"
  role="presentation"
  onpointermove={move}
  onpointerup={up}
  onpointercancel={up}
>
  {#if drag && preview}
    {@const target = preview.find((b) => b.id === drag?.id)}
    {#if target}
      {@const p = toPixels(target, m)}
      <div class="landing" aria-hidden="true" style:transform="translate({p.left * (rtl ? -1 : 1)}px, {p.top}px)" style:width="{p.width}px" style:height="{p.height}px"></div>
    {/if}
  {/if}
  {#each widgets as w (w.id)}
    {@const b = byId.get(w.id) ?? w}
    {#if b}
      {@const p = toPixels(drag?.id === w.id && drag.mode === 'move' ? drag.box : b, m)}
      {@const own = drag?.id === w.id}
      {@const size = own && drag?.mode === 'resize' ? { width: Math.max(m.colW, p.width + drag.dx), height: Math.max(m.rowH, p.height + drag.dy) } : p}
      <div
        class="cell"
        class:own
        data-widget={w.type}
        data-id={w.id}
        style:transform="translate({(p.left + (own && drag?.mode === 'move' ? drag.dx : 0)) * (rtl ? -1 : 1)}px, {p.top + (own && drag?.mode === 'move' ? drag.dy : 0)}px)"
        style:width="{size.width}px"
        style:height="{size.height}px"
      >
        <Frame
          widget={w}
          {editing}
          {narrow}
          ondown={(e) => down(e, w, 'move')}
          onresize={(e) => down(e, w, 'resize')}
          onkey={(e) => key(e, w)}
          onremove={() => onremove(w.id)}
          onsettings={() => onsettings(w.id)}
          update={(patch, undo) => onupdate(w.id, patch, undo)}
          setCache={(patch) => oncache(w.id, patch)}
        />
      </div>
    {/if}
  {/each}
</div>

<style>
  .grid {
    position: relative;
    min-height: 120px;
    transition: height var(--motion-standard) var(--ease-glide);
  }
  .cell {
    position: absolute;
    top: 0;
    inset-inline-start: 0;
    transition:
      transform var(--motion-emphasis) var(--ease-glide),
      width var(--motion-emphasis) var(--ease-glide),
      height var(--motion-emphasis) var(--ease-glide),
      opacity var(--motion-emphasis) var(--ease-out),
      scale var(--motion-emphasis) var(--ease-spring);
  }
  /* The lifted card's shadow (Frame.svelte lifts the card itself): outside the card, which clips its content. */
  .cell::before {
    content: '';
    position: absolute;
    inset: 4px 2px 0;
    border-radius: var(--radius-xl);
    box-shadow: 0 14px 34px -14px light-dark(rgb(19 18 26 / 0.28), rgb(0 0 0 / 0.75));
    opacity: 0;
    pointer-events: none;
    transition: opacity var(--motion-standard) var(--ease-standard);
  }
  .grid:not(.editing) .cell:is(:hover, :has(:global(.menu-open)))::before {
    opacity: 1;
  }
  .cell:has(:global(.menu-open)) {
    z-index: 2;
  }
  /* A new card grows in from its place; a removed one shrinks away (Dashboard.svelte marks it .leaving). */
  .ready .cell {
    @starting-style {
      opacity: 0;
      scale: 0.94;
    }
  }
  .cell:global(.leaving) {
    opacity: 0;
    scale: 0.94;
    pointer-events: none;
    transition-duration: var(--motion-emphasis), var(--motion-emphasis), var(--motion-emphasis), var(--motion-standard), var(--motion-standard);
    transition-timing-function: var(--ease-glide), var(--ease-glide), var(--ease-glide), var(--ease-exit), var(--ease-exit);
  }
  .cell.own {
    z-index: 3;
    transition: none;
  }
  .dragging {
    cursor: grabbing;
    user-select: none;
  }
  .landing {
    position: absolute;
    top: 0;
    inset-inline-start: 0;
    border-radius: var(--radius-xl);
    background: color-mix(in oklab, var(--accent) 9%, transparent);
    box-shadow: inset 0 0 0 1.5px color-mix(in oklab, var(--accent) 55%, transparent);
    transition:
      transform var(--motion-standard) var(--ease-glide),
      width var(--motion-standard) var(--ease-glide),
      height var(--motion-standard) var(--ease-glide);
  }
</style>
