<script lang="ts">
  // veyra://mindmap/?id=<doc> (WRK-004): one mind map per document (docs/bridge/workspace.md). The tree is laid out
  // by ./layout.ts in the shape the map keeps (balanced map, tree, org chart, timeline or free; measured with a
  // canvas so the page knows every size before it paints) and drawn as HTML nodes over one SVG of connectors;
  // positions and connector shapes are CSS transitions with the spring curve, so every change (add, fold, move,
  // undo, a new shape) settles smoothly. Pan by dragging the background (or Space+drag), zoom with the wheel or a
  // pinch. Editing a topic: double-click it, click it again once selected, F2, Enter, or just type. Keys, node
  // dragging and resizing: ./keys.ts; the layout code, the selection bar, the shape menu, notes and export are lazy
  // chunks (the page budget).
  import { onMount, tick } from 'svelte';
  import * as M from './map';
  import type { Layout, Placed } from './layout';
  import { openDoc, type DocSession } from '../../lib/docSession';
  import { inTextField, undoKey, undoStack } from '../../lib/undo';
  import { isCustomTone, inkFor } from '../../lib/tones';
  import { P } from '../kanban/icons';
  import I from '../kanban/I.svelte';
  import type { Host } from './keys';

  /** Main branch colors, in order around the map. */
  const BRANCH = ['blue', 'purple', 'pink', 'orange', 'teal', 'green', 'yellow'];
  /** The tree-shape icon of the toolbar. */
  const SHAPE_ICON = 'M4 10h4v4H4zM16 4h4v4h-4zM16 16h4v4h-4zM8 12h3M11 6v12M11 6h5M11 18h5';
  const EMPTY: Layout = { nodes: new Map(), order: [], bounds: { x: 0, y: 0, w: 1, h: 1 }, kind: 'map' };

  let status = $state<'loading' | 'ready' | 'gone'>('loading');
  let goneId = $state('');
  let goneError = $state('');
  let restorable = $state(false);
  let map = $state.raw<M.MindMap>({ v: M.VERSION, root: 'r', nodes: { r: M.node('r', '') } });
  let title = $state('');
  let session: DocSession<M.MindMap> | null = null;
  const history = undoStack<M.MindMap>();
  let canUndo = $state(false);
  let canRedo = $state(false);
  let sel = $state.raw<string[]>([]);
  let editing = $state<string | null>(null);
  let noteFor = $state<string | null>(null);
  let exportOpen = $state(false);
  let shapeOpen = $state(false);
  let drop = $state.raw<{ id: string; target: string; mode: 'in' | 'before' | 'after' } | null>(null);
  /** A branch being dragged: its topics follow the pointer by (dx, dy). */
  let drag = $state.raw<{ ids: Set<string>; dx: number; dy: number } | null>(null);
  /** A topic being resized: its width (and place, in the free shape) while the handle moves. */
  let sizing = $state.raw<{ id: string; w: number; x?: number } | null>(null);
  let view = $state({ x: 0, y: 0, k: 1 });
  let easing = $state(false);
  let size = $state({ w: 800, h: 600 });
  let fonts = $state(0);
  let live = $state('');
  let stage: HTMLElement | undefined = $state();

  // ------------------------------------------------------------------ measuring and layout

  /** The layout code (./layout.ts): loaded with the document. */
  let L = $state.raw<typeof import('./layout') | null>(null);
  const ctx = document.createElement('canvas').getContext('2d')!;
  let widths = new Map<string, number>();
  const width = (s: string, font: string) => {
    const k = `${font}|${s}`;
    let w = widths.get(k);
    if (w === undefined) {
      ctx.font = font;
      widths.set(k, (w = ctx.measureText(s).width));
    }
    return w;
  };
  const measure = (n: M.MNode, depth: number) => L!.boxFor(n, depth, width);
  /** The layout of the map (with the width being dragged), before any drag offset. */
  const base: Layout = $derived.by(() => {
    void fonts;
    if (!L) return EMPTY;
    const m = sizing ? M.setNode(map, sizing.id, sizing.x === undefined ? { w: sizing.w } : { w: sizing.w, x: sizing.x }) : map;
    return L.layout(m, measure);
  });
  /** What is drawn: the dragged branch moved along with the pointer. */
  const lay: Layout = $derived(drag && L ? L.shifted(base, drag.ids, drag.dx, drag.dy, map.edge ?? 'curve', map.style ?? 'rounded') : base);
  const cur = $derived(sel.length ? sel[sel.length - 1]! : null);

  /** The tone of a placed node: its own or its branch's color; the root's default is the accent. */
  const toneOf = (p: Placed) => p.tone || (p.branch >= 0 ? BRANCH[p.branch % BRANCH.length]! : '');
  const toneClass = (t: string) => (!t ? '' : isCustomTone(t) ? 'tone tone-custom' : `tone tone-${t}`);
  const hidden = (id: string): number => map.nodes[id]!.kids.reduce((n, k) => n + 1 + hidden(k), 0);
  /** Which side of a topic its children grow from (the fold button and the resize handle sit there). */
  const sideOf = (p: Placed) => (p.axis === 'v' && p.depth > 0 ? (p.dir < 0 ? 'up' : 'down') : p.dir < 0 ? 'left' : '');

  // ------------------------------------------------------------------ document

  onMount(() => {
    const ro = new ResizeObserver(([e]) => (size = { w: e!.contentRect.width, h: e!.contentRect.height }));
    if (stage) ro.observe(stage);
    document.fonts.addEventListener('loadingdone', () => {
      widths = new Map();
      fonts++;
    });
    void (async () => {
      const lmod = import('./layout');
      await document.fonts.ready;
      T = await import('./tree');
      const r = await openDoc<M.MindMap>({
        kind: 'mindmap',
        // A new map's central topic is the document's name.
        parse: (raw, t) => T.parseMap(raw, t),
        isNew: M.isEmptyData,
        toJson: M.toJson,
        onRemote: (data, t) => {
          history.clear();
          syncUndo();
          map = data;
          title = t;
          sel = sel.filter((id) => data.nodes[id]);
        },
        onGone: () => {
          goneId = session?.id ?? '';
          restorable = true;
          status = 'gone';
        },
      });
      if (!r.ok) {
        goneId = r.id;
        goneError = r.error ?? '';
        restorable = !!r.restorable;
        status = 'gone';
        return;
      }
      L = await lmod;
      session = r.session;
      title = session.title;
      map = session.data;
      sel = [map.root];
      status = 'ready';
      await tick();
      fit(false);
      setTimeout(loadKeys, 200);
    })();
    return () => ro.disconnect();
  });

  /** Validation and the rarer edits (./tree.ts): loaded with the document. */
  let T: typeof import('./tree');

  const syncUndo = () => {
    canUndo = history.canUndo;
    canRedo = history.canRedo;
  };

  function commit(next: M.MindMap, key = '') {
    if (next === map) return;
    history.record(map, key);
    map = next;
    session?.save(next);
    syncUndo();
  }

  function step(dir: 'undo' | 'redo') {
    const next = dir === 'undo' ? history.undo(map) : history.redo(map);
    if (!next) return;
    editing = null;
    map = next;
    session?.save(next);
    sel = sel.filter((id) => next.nodes[id]);
    if (!sel.length) sel = [next.root];
    syncUndo();
    say(dir === 'undo' ? 'Undone' : 'Redone');
  }

  function say(text: string) {
    live = '';
    queueMicrotask(() => (live = text));
  }

  function rename(t: string) {
    session?.rename(t);
    title = session?.title ?? t;
  }

  // ------------------------------------------------------------------ view

  const clampK = (k: number) => Math.min(2.5, Math.max(0.2, k));

  /** Shows the whole map (at most at 100 %). */
  function fit(animate = true) {
    const b = lay.bounds;
    const k = clampK(Math.min(1, (size.w - 120) / b.w, (size.h - 160) / b.h));
    setView({ k, x: -(b.x + b.w / 2) * k, y: -(b.y + b.h / 2) * k + 12 }, animate);
  }

  function setView(v: { x: number; y: number; k: number }, animate = true) {
    easing = animate && !matchMedia('(prefers-reduced-motion: reduce)').matches;
    view = v;
    if (easing) setTimeout(() => (easing = false), 400);
  }

  /** Zooms by `f` around a point of the stage (default: its center). */
  function zoom(f: number, cx = size.w / 2, cy = size.h / 2, animate = false) {
    const k = clampK(view.k * f);
    const wx = (cx - size.w / 2 - view.x) / view.k;
    const wy = (cy - size.h / 2 - view.y) / view.k;
    setView({ k, x: cx - size.w / 2 - wx * k, y: cy - size.h / 2 - wy * k }, animate);
  }

  // ------------------------------------------------------------------ editing

  function select(id: string, add = false) {
    sel = add ? (sel.includes(id) ? sel.filter((x) => x !== id) : [...sel, id]) : [id];
    if (!add) stage?.querySelector<HTMLElement>(`.node[data-id="${id}"]`)?.focus({ preventScroll: true });
  }

  let fresh = '';
  /** Opens a topic's text for typing: all of it selected, the caret at the end, or replaced by `text`. */
  async function startEdit(id: string, isNew = false, text?: string, caret: 'all' | 'end' = 'all') {
    if (!map.nodes[id] || status !== 'ready') return;
    fresh = isNew ? id : '';
    sel = [id];
    editing = id;
    await tick();
    kx?.reveal(host, id);
    const ta = stage?.querySelector<HTMLTextAreaElement>('textarea.edit');
    if (!ta) return;
    if (text !== undefined) {
      ta.value = text;
      commit(M.setNode(map, id, { text }), `text:${id}`);
    }
    ta.focus({ preventScroll: true });
    if (text === undefined && caret === 'all') ta.select();
    else ta.setSelectionRange(ta.value.length, ta.value.length);
  }

  function endEdit(keep = true) {
    const id = editing;
    if (!id) return;
    editing = null;
    // Escape on a node just added and still empty: it was not wanted.
    if (!keep && fresh === id && !map.nodes[id]?.text) {
      const parent = M.parents(map).get(id);
      step('undo');
      if (parent) sel = [parent];
    }
    fresh = '';
    void tick().then(() => select(sel[0] ?? map.root));
  }

  function editKey(e: KeyboardEvent) {
    e.stopPropagation();
    const id = editing!;
    if (e.isComposing) return;
    if (e.key === 'Enter' && !e.shiftKey) {
      // Enter: done (Shift+Enter: a new line in the topic).
      e.preventDefault();
      endEdit();
    } else if (e.key === 'Escape') {
      e.preventDefault();
      endEdit(false);
    } else if (e.key === 'Tab') {
      // Tab while typing: done here, and a child of it.
      e.preventDefault();
      endEdit();
      addChild(id);
    } else {
      const u = undoKey(e);
      if (u && !(e.target as HTMLTextAreaElement).value.length) {
        e.preventDefault();
        step(u);
      }
    }
  }

  /** In the free shape a new topic gets a place of its own, clear of the others. */
  function placed(next: M.MindMap, kid: string): M.MindMap {
    if (next.layout !== 'free' || !L) return next;
    const l = L.layout(next, measure);
    const p = l.nodes.get(kid);
    if (!p) return next;
    const c = L.clearance(l, new Set([kid]));
    return T.place(next, new Map([[kid, { x: p.x + c.dx, y: p.y + c.dy }]]));
  }

  function addChild(id: string) {
    const [next, kid] = M.addChild(map, id);
    if (!kid) return;
    commit(placed(next, kid));
    void startEdit(kid, true);
  }

  function addSibling(id: string) {
    const [next, kid] = M.addSibling(map, id);
    if (!kid) return;
    commit(placed(next, kid));
    void startEdit(kid, true);
  }

  function toggle(id: string) {
    const n = map.nodes[id];
    if (!n?.kids.length) return;
    commit(M.setNode(map, id, { fold: !n.fold }));
    say(n.fold ? 'Expanded' : `Collapsed, ${hidden(id)} hidden`);
  }

  /** A new tree shape, connector style or topic style. Into the free shape every topic keeps where it is now. */
  function reshape(patch: Pick<M.MindMap, 'layout' | 'edge' | 'style'>) {
    let next: M.MindMap = { ...map, ...patch };
    if (patch.layout === 'free' && map.layout !== 'free') next = T.place(next, new Map([...lay.nodes.values()].map((p) => [p.id, { x: p.x, y: p.y }])));
    commit(next);
    if (patch.layout) setTimeout(() => fit(), 60);
  }

  // ------------------------------------------------------------------ input (keys, node drags and resizing: ./keys.ts)

  let kx = $state.raw<typeof import('./keys') | null>(null);
  const loadKeys = () => import('./keys').then((m) => (kx = m));
  const withKeys = (f: (m: typeof import('./keys')) => void) => void (kx ? Promise.resolve(kx) : loadKeys()).then(f);
  let space = false;
  let spaceUsed = false;

  const host: Host = {
    get map() {
      return map;
    },
    get lay() {
      return base;
    },
    get sel() {
      return sel;
    },
    set drop(d: Host['drop']) {
      drop = d;
    },
    set drag(d: Host['drag']) {
      drag = d;
    },
    set sizing(s: Host['sizing']) {
      sizing = s;
    },
    get stage() {
      return stage;
    },
    get view() {
      return view;
    },
    get size() {
      return size;
    },
    measure,
    panBy: (dx, dy) => (view = { ...view, x: view.x + dx, y: view.y + dy }),
    commit,
    select,
    say,
    edit: startEdit,
    addChild,
    addSibling,
    toggle,
    zoom,
    fit,
    note: (id) => (noteFor = id),
  };

  function onPointerDown(e: PointerEvent) {
    if (status !== 'ready' || e.button !== 0) return;
    const t = e.target as HTMLElement;
    const node = t.closest<HTMLElement>('.node[data-id]');
    if (node && t.closest('[data-grip]')) {
      // The resize handle of the selected topic.
      e.preventDefault();
      if (editing) endEdit();
      const id = node.dataset.id!;
      withKeys((m) => m.resizeNode(host, e, id));
      return;
    }
    if (t.closest('button, textarea, input, .bar, .note, .shape-menu')) return;
    if (node && !space) {
      const id = node.dataset.id!;
      if (editing && editing !== id) endEdit();
      if (id === editing) return;
      e.preventDefault();
      const multi = e.shiftKey || e.ctrlKey || e.metaKey;
      // A click on the topic that is already the selected one opens it for typing.
      const again = !multi && sel.length === 1 && sel[0] === id;
      select(id, multi);
      if (again)
        addEventListener(
          'pointerup',
          (u) => {
            if (Math.hypot(u.clientX - e.clientX, u.clientY - e.clientY) < 4 && !drag && sel.length === 1 && sel[0] === id && !editing) void startEdit(id, false, undefined, 'end');
          },
          { once: true },
        );
      if (!multi) withKeys((m) => m.dragNode(host, e, id));
      return;
    }
    // The background (or anything with Space held): pan.
    e.preventDefault();
    if (editing) endEdit();
    spaceUsed = space;
    withKeys((m) => m.pan(host, e));
    // A plain click on the background clears the selection.
    addEventListener('pointerup', (u) => !node && Math.hypot(u.clientX - e.clientX, u.clientY - e.clientY) < 3 && (sel = []), { once: true });
  }

  function onKey(e: KeyboardEvent) {
    if (status !== 'ready' || editing || noteFor || exportOpen || shapeOpen) return;
    if (e.key === ' ' && !inTextField(e.target)) {
      e.preventDefault();
      if (!e.repeat) {
        space = true;
        spaceUsed = false;
        stage?.classList.add('space');
      }
      return;
    }
    if (inTextField(e.target)) return;
    const u = undoKey(e);
    if (u) {
      e.preventDefault();
      step(u);
    } else if (kx?.key(host, e)) e.preventDefault();
    else if (!kx && cur && (e.key === 'Enter' || e.key === 'F2')) {
      // The keys chunk is still loading: editing works already.
      e.preventDefault();
      void startEdit(cur, false, undefined, 'end');
    }
  }

  function onKeyUp(e: KeyboardEvent) {
    if (e.key !== ' ' || !space) return;
    space = false;
    stage?.classList.remove('space');
    // Space tapped (not held to pan): fold or unfold.
    if (!spaceUsed && cur && !editing) toggle(cur);
  }

  function onDblClick(e: MouseEvent) {
    const t = e.target as HTMLElement;
    const node = t.closest<HTMLElement>('.node[data-id]');
    if (t.closest('[data-grip]') && node) {
      // Double-click the resize handle: back to the automatic width.
      const id = node.dataset.id!;
      const n = map.nodes[id];
      if (n?.w) commit(M.setNode(map, id, { w: undefined }));
    } else if (node && !t.closest('button, textarea')) void startEdit(node.dataset.id!);
    else if (!node && !t.closest('.bar, .note, .shape-menu, button')) fit();
  }

  const ref = (el: HTMLElement) => {
    stage = el;
  };
  const pct = $derived(Math.round(view.k * 100));
</script>

<svelte:window onkeydown={onKey} onkeyup={onKeyUp} />

{#if status === 'gone'}
  {#await import('../kanban/Gone.svelte') then G}<G.default kind="mindmap" id={goneId} noun="map" error={goneError} {restorable} />{/await}
{:else}
  <div class="page s-{map.style ?? 'rounded'}" class:loading={status === 'loading'}>
    <header class="top">
      <input
        class="map-title display"
        dir="auto"
        aria-label="Map name"
        value={title}
        maxlength="120"
        onchange={(e) => rename(e.currentTarget.value)}
        onkeydown={(e) => e.key === 'Enter' && e.currentTarget.blur()}
      />
      <div class="tools">
        <button type="button" class="tool" aria-label="Undo" title="Undo" disabled={!canUndo} onclick={() => step('undo')}><I d={P.undo} /></button>
        <button type="button" class="tool" aria-label="Redo" title="Redo" disabled={!canRedo} onclick={() => step('redo')}><I d={P.redo} /></button>
        <span class="sep"></span>
        <button type="button" class="tool" aria-label="Shape and style" title="Shape and style" aria-haspopup="dialog" aria-expanded={shapeOpen} data-shape onclick={() => (shapeOpen = !shapeOpen)}><I d={SHAPE_ICON} /></button>
        <span class="sep"></span>
        <button type="button" class="tool" aria-label="Zoom out" title="Zoom out" onclick={() => zoom(1 / 1.25, undefined, undefined, true)}><I d={P.minus} /></button>
        <button type="button" class="tool pct" aria-label="Zoom {pct}%, fit to screen" title="Fit to screen" onclick={() => fit()}>{pct}%</button>
        <button type="button" class="tool" aria-label="Zoom in" title="Zoom in" onclick={() => zoom(1.25, undefined, undefined, true)}><I d={P.plus} /></button>
        <button type="button" class="tool" aria-label="Fit to screen" title="Fit to screen" onclick={() => fit()}><I d={P.fit} /></button>
        <span class="sep"></span>
        <button type="button" class="tool" aria-label="Export" title="Export" aria-haspopup="menu" aria-expanded={exportOpen} onclick={() => (exportOpen = !exportOpen)}><I d={P.download} /></button>
      </div>
    </header>

    <!-- svelte-ignore a11y_no_static_element_interactions -->
    <div class="stage" use:ref onpointerdown={onPointerDown} onwheel={(e) => (e.preventDefault(), kx?.wheel(host, e))} ondblclick={onDblClick}>
      <div
        class="world"
        class:easing
        role="tree"
        aria-label={title || 'Mind map'}
        aria-multiselectable="true"
        style:transform="translate({size.w / 2 + view.x}px, {size.h / 2 + view.y}px) scale({view.k})"
      >
        <svg class="links" width="1" height="1" aria-hidden="true">
          {#each lay.order as id (id)}
            {@const p = lay.nodes.get(id)!}
            {#if p.parent && L}
              {@const t = toneOf(p)}
              {@const s = L.pathStart(p.edge)}
              <path
                class="link {toneClass(t)}"
                class:live={drag?.ids.has(id)}
                data-for={id}
                style:--tone-fill={isCustomTone(t) ? t : null}
                style:d="path('{p.edge}')"
                style:--d0="path('{L.pointPath(s.x, s.y)}')"
                stroke-width={L.edgeWidth(p.depth)}
              />
            {/if}
          {/each}
        </svg>
        {#each lay.order as id (id)}
          {@const p = lay.nodes.get(id)!}
          {@const n = map.nodes[id]!}
          {@const t = toneOf(p)}
          {@const parent = p.parent ? lay.nodes.get(p.parent) : null}
          {@const mt = p.fs !== 1 && L ? L.metrics(p.depth, p.fs) : null}
          <div
            class="node d{Math.min(p.depth, 2)} {toneClass(t)} {sideOf(p)}"
            class:sel={sel.includes(id)}
            class:editing={editing === id}
            class:drop-in={drop?.target === id && drop.mode === 'in'}
            class:drop-before={drop?.target === id && drop.mode === 'before'}
            class:drop-after={drop?.target === id && drop.mode === 'after'}
            class:across={p.axis === 'v' && p.depth > 0}
            class:dragged={drag?.ids.has(id)}
            class:live={drag?.ids.has(id) || sizing?.id === id}
            data-id={id}
            role="treeitem"
            aria-level={p.depth + 1}
            aria-selected={sel.includes(id)}
            aria-expanded={n.kids.length ? !n.fold : undefined}
            tabindex={id === (cur ?? map.root) ? 0 : -1}
            style:translate="{p.x - p.w / 2}px {p.y - p.h / 2}px"
            style:width="{p.w}px"
            style:height="{p.h}px"
            style:font-size={mt ? `${mt.size}px` : null}
            style:line-height={mt ? `${mt.lh}px` : null}
            style:--fx="{(parent?.x ?? 0) - p.w / 2}px"
            style:--fy="{(parent?.y ?? 0) - p.h / 2}px"
            style:--tone-fill={isCustomTone(t) ? t : null}
            style:--tone-ink={isCustomTone(t) ? inkFor(t) : null}
          >
            {#if editing === id}
              <textarea
                class="edit"
                dir="auto"
                aria-label="Topic"
                value={n.text}
                placeholder={M.PLACEHOLDER}
                spellcheck="false"
                oninput={(e) => commit(M.setNode(map, id, { text: e.currentTarget.value }), `text:${id}`)}
                onkeydown={editKey}
                onblur={() => editing === id && endEdit()}
              ></textarea>
            {:else}
              <span class="txt" class:empty={!n.text} dir="auto">{n.text ? p.lines.join('\n') : M.PLACEHOLDER}</span>
            {/if}
            {#if n.note}
              <button type="button" class="note-dot" tabindex="-1" aria-label="Note" title={n.note.slice(0, 200)} onclick={() => (noteFor = id)}><I d={P.note} size={12} /></button>
            {/if}
            {#if n.kids.length}
              <button
                type="button"
                class="fold"
                class:folded={n.fold}
                tabindex="-1"
                aria-label={n.fold ? `Expand (${hidden(id)})` : 'Collapse'}
                onclick={() => toggle(id)}>{n.fold ? hidden(id) : ''}</button
              >
            {/if}
            {#if sel.length === 1 && sel[0] === id && !drag}
              <span class="grip" data-grip title="Drag to resize; double-click for the automatic width"></span>
            {/if}
          </div>
        {/each}
      </div>
    </div>

    {#if sel.length && !editing && kx}
      {#await import('./Bar.svelte') then B}
        <B.default {map} {sel} {commit} onnote={() => (noteFor = cur)} onadd={() => cur && addChild(cur)} onsibling={() => cur && addSibling(cur)} onedit={() => cur && startEdit(cur, false, undefined, 'end')} ontoggle={() => cur && toggle(cur)} ondelete={() => kx?.removeSel(host)} />
      {/await}
    {/if}
    {#if noteFor && map.nodes[noteFor]}
      {#await import('./Note.svelte') then N}
        <N.default {map} id={noteFor} {commit} onclose={() => {
          const id = noteFor;
          noteFor = null;
          if (id) void tick().then(() => select(id));
        }} />
      {/await}
    {/if}
    {#if exportOpen}
      {#await import('./ExportMenu.svelte') then X}
        <X.default {map} {lay} {title} stage={stage!} onclose={() => (exportOpen = false)} />
      {/await}
    {/if}
    {#if shapeOpen}
      {#await import('./Shape.svelte') then S}
        <S.default {map} onpick={reshape} onclose={() => (shapeOpen = false)} />
      {/await}
    {/if}
  </div>
{/if}
<div class="sr" aria-live="polite">{live}</div>

<style>
  :global(html, body) {
    height: 100%;
    overflow: hidden;
  }
  .page {
    position: relative;
    display: flex;
    flex-direction: column;
    height: 100vh;
    transition: opacity var(--motion-standard) var(--ease-out);
  }
  .page.loading {
    opacity: 0;
  }
  .top {
    position: absolute;
    z-index: 2;
    inset: 0 0 auto;
    display: flex;
    align-items: center;
    gap: var(--space-3);
    padding: var(--space-4) var(--space-6);
    pointer-events: none;
  }
  .top > * {
    pointer-events: auto;
  }
  .map-title {
    min-width: 0;
    max-width: min(560px, 50vw);
    height: 38px;
    padding: 0 12px;
    border: 0;
    border-radius: var(--radius-lg);
    background: transparent;
    font-size: var(--text-3xl);
    field-sizing: content;
    text-overflow: ellipsis;
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .map-title:hover {
    background: var(--surface-hover);
  }
  .map-title:focus-visible {
    outline: none;
    background: var(--surface);
    box-shadow: inset 0 0 0 1.5px var(--focus-ring);
  }
  .tools {
    display: flex;
    align-items: center;
    gap: 2px;
    margin-inline-start: auto;
    padding: 4px;
    border-radius: var(--radius-xl);
    background-color: var(--glass, color-mix(in oklab, var(--surface) 88%, transparent));
    backdrop-filter: var(--glass-blur, blur(12px));
    box-shadow: var(--rim), var(--shadow-1);
  }
  .sep {
    width: 1px;
    height: 18px;
    margin: 0 4px;
    background: var(--border);
  }
  .tool {
    display: inline-grid;
    place-items: center;
    min-width: 32px;
    height: 32px;
    padding: 0 6px;
    border: 0;
    border-radius: var(--radius-lg);
    background: transparent;
    color: var(--text-secondary);
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .tool:hover:not(:disabled),
  .tool[aria-expanded='true'] {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .tool:active:not(:disabled) {
    scale: 0.92;
  }
  .tool:disabled {
    color: var(--text-disabled);
    cursor: default;
  }
  .pct {
    min-width: 52px;
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
  }

  .stage {
    position: relative;
    flex: 1;
    overflow: hidden;
    cursor: default;
    touch-action: none;
    user-select: none;
    background-image: radial-gradient(circle at 1px 1px, color-mix(in oklab, var(--text-primary) 9%, transparent) 1px, transparent 0);
    background-size: 22px 22px;
  }
  .stage:global(.space),
  .stage:global(.space) .node {
    cursor: grab;
  }
  .stage:global(.panning),
  .stage:global(.panning) * {
    cursor: grabbing !important;
  }
  .world {
    position: absolute;
    inset: 0 auto auto 0;
    transform-origin: 0 0;
    will-change: transform;
  }
  .world.easing {
    transition: transform 380ms var(--ease-glide);
  }
  .links {
    position: absolute;
    overflow: visible;
  }
  .link {
    fill: none;
    stroke: var(--tone, var(--accent));
    stroke-linecap: round;
    stroke-linejoin: round;
    opacity: 0.85;
    transition: d 520ms var(--ease-spring);
    @starting-style {
      d: var(--d0);
    }
  }
  .link.live,
  .node.live {
    transition: none;
  }

  .node {
    position: absolute;
    top: 0;
    left: 0;
    display: flex;
    align-items: center;
    border-radius: 10px;
    background: var(--surface);
    box-shadow:
      var(--rim),
      inset 0 0 0 1px color-mix(in oklab, var(--tone, var(--border-strong)) 40%, transparent),
      0 1px 2px light-dark(rgb(19 18 26 / 0.06), rgb(0 0 0 / 0.3)),
      0 6px 16px -8px light-dark(rgb(19 18 26 / 0.16), rgb(0 0 0 / 0.5));
    color: var(--text-primary);
    cursor: default;
    transition:
      translate 520ms var(--ease-spring),
      width var(--motion-standard) var(--ease-glide),
      height var(--motion-standard) var(--ease-glide),
      border-radius var(--motion-standard) var(--ease-glide),
      background-color var(--motion-standard) var(--ease-standard),
      box-shadow var(--motion-micro) var(--ease-standard),
      opacity var(--motion-standard) var(--ease-out),
      scale var(--motion-emphasis) var(--ease-spring);
    @starting-style {
      translate: var(--fx) var(--fy);
      scale: 0.5;
      opacity: 0;
    }
  }
  .node:not(.d0):hover:not(.sel) {
    box-shadow:
      var(--rim),
      inset 0 0 0 1.5px color-mix(in oklab, var(--tone, var(--accent)) 70%, transparent),
      0 8px 20px -8px light-dark(rgb(19 18 26 / 0.22), rgb(0 0 0 / 0.55));
  }
  .node:focus-visible {
    outline: none;
  }
  .txt,
  .edit {
    width: 100%;
    font: inherit;
    line-height: inherit;
    white-space: pre;
  }
  .txt {
    overflow: hidden;
  }
  .txt.empty {
    color: var(--text-tertiary);
  }
  .d0 {
    padding: 13px 22px;
    border-radius: 16px;
    background: var(--accent);
    box-shadow:
      inset 0 0.5px 0 rgb(255 255 255 / 0.25),
      0 2px 4px color-mix(in oklab, var(--accent) 30%, transparent),
      0 14px 34px -10px color-mix(in oklab, var(--accent) 60%, transparent);
    color: var(--accent-text);
    font-size: 20px;
    font-weight: 600;
    line-height: 27px;
  }
  .d0.tone {
    background: var(--tone-fill);
    box-shadow:
      inset 0 0 0 1.5px var(--tone),
      0 14px 34px -12px color-mix(in oklab, var(--tone) 55%, transparent);
    color: var(--tone-ink);
  }
  .d0 .txt.empty {
    color: inherit;
    opacity: 0.6;
  }
  .d1 {
    padding: 8px 14px;
    background: color-mix(in oklab, var(--tone, var(--accent)) 16%, var(--surface));
    box-shadow:
      var(--rim),
      inset 0 0 0 1.5px color-mix(in oklab, var(--tone, var(--accent)) 75%, transparent),
      0 6px 18px -8px color-mix(in oklab, var(--tone, var(--accent)) 45%, transparent);
    font-size: 15px;
    font-weight: 500;
    line-height: 21px;
  }
  .d2 {
    padding: 6px 11px;
    border-radius: 8px;
    font-size: 14px;
    line-height: 19px;
  }
  /* Topic styles: pills, or text on an underline in the branch color (the central topic stays a card). */
  .s-pill .node:not(.d0) {
    border-radius: 999px;
  }
  .s-pill .d0 {
    border-radius: 999px;
  }
  :where(.s-line) .node:not(.d0) {
    border-radius: 4px 4px 0 0;
    background: transparent;
    box-shadow: inset 0 -2px 0 var(--tone, var(--accent));
  }
  :where(.s-line) .node.d1 {
    box-shadow: inset 0 -3px 0 var(--tone, var(--accent));
  }
  .s-line .node:not(.d0):hover:not(.sel) {
    background: color-mix(in oklab, var(--tone, var(--accent)) 10%, transparent);
    box-shadow: inset 0 -2px 0 var(--tone, var(--accent));
  }
  .node.sel {
    box-shadow:
      0 0 0 2px var(--bg),
      0 0 0 4px var(--focus-ring),
      0 10px 24px -10px light-dark(rgb(19 18 26 / 0.3), rgb(0 0 0 / 0.6));
  }
  .s-line .node.sel:not(.d0) {
    background: color-mix(in oklab, var(--tone, var(--accent)) 12%, transparent);
  }
  .node.editing {
    cursor: text;
  }
  .node.dragged {
    z-index: 3;
    scale: 1.03;
    box-shadow:
      var(--rim),
      0 18px 36px -12px light-dark(rgb(19 18 26 / 0.35), rgb(0 0 0 / 0.7));
  }
  .node.drop-in {
    scale: 1.06;
    box-shadow:
      0 0 0 2px var(--bg),
      0 0 0 4px var(--accent),
      0 12px 28px -10px color-mix(in oklab, var(--accent) 60%, transparent);
  }
  .node.drop-before::after,
  .node.drop-after::after {
    content: '';
    position: absolute;
    inset-inline: 4px;
    height: 3px;
    border-radius: 3px;
    background: var(--accent);
  }
  .node.drop-before::after {
    top: -8px;
  }
  .node.drop-after::after {
    bottom: -8px;
  }
  .node.across.drop-before::after,
  .node.across.drop-after::after {
    inset-inline: auto;
    inset-block: 4px;
    width: 3px;
    height: auto;
  }
  .node.across.drop-before::after {
    top: 4px;
    left: -8px;
  }
  .node.across.drop-after::after {
    top: 4px;
    right: -8px;
    bottom: 4px;
  }
  .edit {
    height: 100%;
    margin: 0;
    padding: 0;
    border: 0;
    outline: none;
    background: transparent;
    color: inherit;
    resize: none;
    overflow: hidden;
    white-space: pre-wrap;
    overflow-wrap: anywhere;
    caret-color: currentColor;
  }
  .fold {
    position: absolute;
    top: 50%;
    right: -9px;
    display: grid;
    place-items: center;
    min-width: 18px;
    height: 18px;
    margin-top: -9px;
    padding: 0 4px;
    border: 0;
    border-radius: var(--radius-full);
    background: var(--surface-raised);
    box-shadow:
      inset 0 0 0 1.5px var(--tone, var(--accent)),
      0 1px 3px rgb(0 0 0 / 0.2);
    color: var(--text-primary);
    font-size: 10px;
    font-weight: 600;
    font-variant-numeric: tabular-nums;
    cursor: pointer;
    opacity: 0;
    scale: 0.6;
    transition:
      opacity var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .fold::before {
    content: '';
    width: 7px;
    height: 1.5px;
    border-radius: 1px;
    background: currentColor;
  }
  .fold.folded::before {
    content: none;
  }
  .node.left .fold {
    right: auto;
    left: -9px;
  }
  .node.down .fold,
  .node.up .fold {
    top: auto;
    right: auto;
    bottom: -9px;
    left: 50%;
    margin: 0 0 0 -9px;
  }
  .node.up .fold {
    top: -9px;
    bottom: auto;
  }
  .d0 .fold {
    display: none;
  }
  .node:hover .fold,
  .node.sel .fold,
  .fold.folded {
    opacity: 1;
    scale: 1;
  }
  /* The resize handle: a slim bar on the side away from the parent (the right side for stacked shapes). */
  .grip {
    position: absolute;
    top: 50%;
    right: -4px;
    width: 8px;
    height: min(24px, calc(100% - 8px));
    translate: 0 -50%;
    border-radius: 4px;
    background: var(--surface-raised);
    box-shadow:
      inset 0 0 0 1.5px var(--focus-ring),
      0 1px 3px rgb(0 0 0 / 0.25);
    cursor: ew-resize;
    touch-action: none;
    transition: scale var(--motion-standard) var(--ease-spring);
    @starting-style {
      scale: 0.4;
    }
  }
  .grip::before {
    content: '';
    position: absolute;
    inset: -6px -7px;
  }
  .grip:hover {
    scale: 1.15;
  }
  .node.left .grip {
    right: auto;
    left: -4px;
  }
  .node:not(.left):has(.grip) .grip {
    right: -4px;
  }
  .node:has(.grip):not(.down):not(.up):not(.left) .fold {
    right: -26px;
  }
  .node.left:has(.grip) .fold {
    left: -26px;
  }
  .note-dot {
    position: absolute;
    top: -7px;
    right: -7px;
    display: grid;
    place-items: center;
    width: 20px;
    height: 20px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-full);
    background: var(--surface-raised);
    box-shadow: 0 1px 3px rgb(0 0 0 / 0.25);
    color: var(--text-secondary);
    cursor: pointer;
  }
  .node.left .note-dot {
    right: auto;
    left: -7px;
  }
  .sr {
    position: absolute;
    width: 1px;
    height: 1px;
    overflow: hidden;
    clip-path: inset(50%);
    white-space: nowrap;
  }
  @media (prefers-reduced-motion: reduce) {
    .node,
    .link {
      transition-duration: 1ms;
    }
  }
</style>
