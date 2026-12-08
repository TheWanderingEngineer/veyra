<script lang="ts">
  // The Dashboard page (WRK-005; docs/bridge/dashboard.md): one document per tab (veyra://dashboard/?id=<docId>), a
  // grid of widgets with an editable name. View mode uses the widgets; Edit arranges them (Grid.svelte). Changes save
  // by themselves (workspace autosaver, about 400 ms after the last one), Ctrl/Cmd+Z undoes the page's own edits.
  // The picker, the settings sheet and the starter layouts are lazy chunks.
  import { onMount, type Component } from 'svelte';
  import Grid from './Grid.svelte';
  import WIcon from './WIcon.svelte';
  import { autosaver, docIdFromUrl, isMissing, isRestorable, workspace, DEFAULT_TITLE } from '../../lib/workspace';
  import { setKindFavicon } from '../../lib/workspaceFavicon';
  import { findSpot, type Box } from './grid';
  import { MAX_WIDGETS, newId, REFRESH_EVENT, SPECS, toStored, type Cfg, type DashData, type Widget, type WidgetType } from './model';

  const id = docIdFromUrl();
  let status = $state<'loading' | 'ready' | 'missing' | 'restorable' | 'error'>('loading');
  let title = $state(DEFAULT_TITLE.dashboard);
  let data = $state.raw<DashData>({ v: 1, widgets: [] });
  let editing = $state(false);
  let announce = $state('');
  let toast = $state.raw<{ text: string; undo: boolean } | null>(null);
  let offline = $state(!navigator.onLine);
  let saver: ReturnType<typeof autosaver> | null = null;
  // Validation of stored data and the kinds' default settings (set once the document loaded).
  const schema = import('./schema');
  let S: typeof import('./schema') | null = null;

  // ---------------------------------------------------------------- lazy parts
  type Any = Component<any>; // eslint-disable-line @typescript-eslint/no-explicit-any
  let Picker = $state.raw<Any | null>(null);
  let Settings = $state.raw<Any | null>(null);
  let Starters = $state.raw<Any | null>(null);
  let pickerOpen = $state(false);
  let settingsId = $state<string | null>(null);
  const loadPicker = () => import('./Picker.svelte').then((m) => (Picker = m.default));
  const loadSettings = () => import('./Settings.svelte').then((m) => (Settings = m.default));

  // ---------------------------------------------------------------- document
  const today = new Intl.DateTimeFormat(undefined, { weekday: 'long', day: 'numeric', month: 'long' });
  let dateLine = $state(today.format(new Date()));

  function setDocTitle(t: string) {
    document.title = t.trim() || DEFAULT_TITLE.dashboard;
  }

  async function load() {
    if (!id) {
      status = 'missing';
      document.title = 'Dashboard not found';
      return;
    }
    try {
      // The document and its validation (schema.ts, a lazy chunk) load side by side.
      const [doc, s] = await Promise.all([workspace.get(id), schema]);
      S = s;
      data = s.normalizeData(doc.data);
      title = doc.title;
      setDocTitle(title);
      if (!saver) {
        saver = autosaver(id, doc.rev, (current) => {
          // Another tab saved meanwhile: take its rev and save this tab's state on top (the latest edit wins).
          saver?.reset(current.rev);
          saver?.schedule({ data: toStored(data), title: title.trim() || DEFAULT_TITLE.dashboard });
        });
      } else {
        saver.reset(doc.rev);
      }
      status = 'ready';
    } catch (e) {
      status = isRestorable(e) ? 'restorable' : isMissing(e) ? 'missing' : 'error';
      document.title = status === 'error' ? 'Dashboard' : 'Dashboard deleted';
    }
  }

  // ---------------------------------------------------------------- edits and undo
  const MAX_UNDO = 100;
  let undoStack: string[] = [];
  let redoStack: string[] = [];
  const snapshot = (d: DashData) => JSON.stringify(d.widgets.map(({ cache: _c, ...w }) => w));
  /** Back to a snapshot: widgets as they were, each with what it shows now (caches are never undone). */
  function restore(snap: string) {
    const caches = new Map(data.widgets.map((w) => [w.id, w.cache]));
    const widgets = (JSON.parse(snap) as Omit<Widget, 'cache'>[]).map((w) => ({ ...w, cache: caches.get(w.id) ?? {} }));
    if (S) data = S.normalizeData({ widgets });
    save();
  }

  function save() {
    saver?.schedule({ data: toStored(data) });
  }

  /** Replaces the document's widgets; |undo| records the previous state. */
  function commit(widgets: Widget[], undo = true) {
    if (undo) {
      undoStack.push(snapshot(data));
      if (undoStack.length > MAX_UNDO) undoStack.shift();
      redoStack = [];
    }
    data = { v: 1, widgets };
    save();
  }

  function undo() {
    const snap = undoStack.pop();
    if (snap === undefined) return;
    redoStack.push(snapshot(data));
    restore(snap);
    say('Undone');
  }
  function redo() {
    const snap = redoStack.pop();
    if (snap === undefined) return;
    undoStack.push(snapshot(data));
    restore(snap);
    say('Redone');
  }

  function say(text: string) {
    announce = '';
    queueMicrotask(() => (announce = text));
  }

  function onlayout(boxes: Box[]) {
    const at = new Map(boxes.map((b) => [b.id, b]));
    commit(data.widgets.map((w) => ({ ...w, ...(at.get(w.id) ?? {}) })));
  }

  function onupdate(wid: string, patch: Cfg, undoable = true) {
    commit(
      data.widgets.map((w) => (w.id === wid ? { ...w, cfg: { ...w.cfg, ...patch } } : w)),
      undoable,
    );
  }

  function onrename(wid: string, name: string) {
    commit(data.widgets.map((w) => (w.id === wid ? { ...w, title: name.trim().slice(0, 60) } : w)));
  }

  function oncache(wid: string, patch: Cfg) {
    const w = data.widgets.find((x) => x.id === wid);
    if (!w) return;
    const next = { ...w.cache, ...patch };
    if (JSON.stringify(next) === JSON.stringify(w.cache)) return;
    commit(
      data.widgets.map((x) => (x.id === wid ? { ...x, cache: next } : x)),
      false,
    );
  }

  let removed = $state<string | null>(null);
  function onremove(wid: string) {
    const w = data.widgets.find((x) => x.id === wid);
    if (!w) return;
    commit(data.widgets.filter((x) => x.id !== wid));
    removed = wid;
    showToast(`${w.title || SPECS[w.type as WidgetType]?.name || 'Widget'} removed`, true);
    say('Widget removed. Press Control Z to undo.');
  }

  let toastTimer: ReturnType<typeof setTimeout> | undefined;
  function showToast(text: string, undoable: boolean) {
    toast = { text, undo: undoable };
    clearTimeout(toastTimer);
    toastTimer = setTimeout(() => (toast = null), 6000);
  }

  function addWidget(type: WidgetType, cfg?: Cfg) {
    if (data.widgets.length >= MAX_WIDGETS) {
      showToast(`A dashboard holds at most ${MAX_WIDGETS} widgets`, false);
      return;
    }
    const s = SPECS[type];
    const spot = findSpot(data.widgets, s.w, s.h);
    const w: Widget = { id: newId(), type, ...spot, w: s.w, h: s.h, title: '', cfg: { ...(S?.defaultCfg(type) ?? {}), ...(cfg ?? {}) }, cache: {} };
    commit([...data.widgets, w]);
    pickerOpen = false;
    say(`${s.name} added`);
    // Bring it into view, then ask for what it needs.
    requestAnimationFrame(() => document.querySelector(`[data-id="${w.id}"]`)?.scrollIntoView({ block: 'nearest', behavior: 'smooth' }));
    void import('./registry').then((r) => r.needsSetup(w) && openSettings(w.id));
  }

  function applyStarter(widgets: Widget[]) {
    commit(widgets);
    say('Layout added');
  }

  function openSettings(wid: string) {
    void loadSettings().then(() => (settingsId = wid));
  }

  // ---------------------------------------------------------------- title
  function onTitle(e: Event) {
    title = (e.currentTarget as HTMLInputElement).value;
    setDocTitle(title);
    if (title.trim()) saver?.schedule({ title: title.trim() });
  }
  function onTitleDone(e: Event) {
    if (!title.trim()) {
      title = DEFAULT_TITLE.dashboard;
      (e.currentTarget as HTMLInputElement).value = title;
      setDocTitle(title);
      saver?.schedule({ title });
    }
  }

  // ---------------------------------------------------------------- background watching
  // A widget that notifies keeps the tab awake and checks every 15 min while hidden: a browser-side alarm (it fires
  // however long the tab is hidden; workspace.alarm, docs/bridge/workspace.md).
  const WATCH_MS = 15 * 60 * 1000;
  const watching = $derived(data.widgets.some((w) => w.type === 'watch' && w.cfg.notify !== 'off' && w.cfg.url));
  let armed = false;
  $effect(() => {
    if (status !== 'ready') return;
    if (watching) {
      armed = true;
      void workspace.alarm(Date.now() + WATCH_MS).catch(() => {});
    } else if (armed) {
      armed = false;
      void workspace.alarm(0).catch(() => {});
    }
  });

  // A dashboard that cannot be shown: its card is a lazy chunk.
  let Gone = $state.raw<Any | null>(null);
  $effect(() => {
    if ((status === 'missing' || status === 'restorable' || status === 'error') && !Gone) void import('./Gone.svelte').then((m) => (Gone = m.default));
  });

  // An empty dashboard offers the starter layouts (a lazy chunk).
  $effect(() => {
    if (status === 'ready' && !data.widgets.length && !Starters) void import('./Starters.svelte').then((m) => (Starters = m.default));
  });

  function refreshAll() {
    dispatchEvent(new Event(REFRESH_EVENT));
  }

  const hasLive = $derived(data.widgets.some((w) => SPECS[w.type as WidgetType]?.live));

  // ---------------------------------------------------------------- keys and events
  function onKey(e: KeyboardEvent) {
    const t = e.target as HTMLElement;
    const typing = t.isContentEditable || /^(INPUT|TEXTAREA|SELECT)$/.test(t.tagName);
    const mod = e.ctrlKey || e.metaKey;
    if (mod && !e.altKey && !typing && pickerOpen === false && settingsId === null) {
      const k = e.key.toLowerCase();
      if (k === 'z' && !e.shiftKey) {
        e.preventDefault();
        undo();
      } else if ((k === 'z' && e.shiftKey) || k === 'y') {
        e.preventDefault();
        redo();
      }
    }
    if (e.key === 'Escape' && editing && !pickerOpen && settingsId === null) {
      editing = false;
      say('Done editing');
    }
  }

  onMount(() => {
    setKindFavicon('dashboard');
    void load();
    workspace.subscribe((e) => {
      if (e.event === 'workspace.changed' && e.data.id === id) {
        if (e.data.deleted === true) status = 'restorable';
        else if (!saver?.dirty) void load();
      } else if (e.event === 'workspace.alarm') {
        refreshAll();
        if (watching) void workspace.alarm(Date.now() + WATCH_MS).catch(() => {});
      } else if (e.event === 'settings.changed') {
        // The accent may have changed: redraw the tab icon once the styles applied.
        requestAnimationFrame(() => setKindFavicon('dashboard'));
      }
    });
    const onOnline = () => (offline = !navigator.onLine);
    addEventListener('online', onOnline);
    addEventListener('offline', onOnline);
    // The date line stays right past midnight.
    const tick = setInterval(() => (dateLine = today.format(new Date())), 60_000);
    return () => {
      removeEventListener('online', onOnline);
      removeEventListener('offline', onOnline);
      clearInterval(tick);
    };
  });

  async function restoreDoc() {
    try {
      await workspace.restore(id);
      status = 'loading';
      await load();
    } catch {
      status = 'missing';
    }
  }
</script>

<svelte:window onkeydown={onKey} />

<main class="page" class:editing>
  {#if status === 'ready'}
    <header class="top">
      <div class="heading">
        <input
          class="title"
          aria-label="Dashboard name"
          maxlength="120"
          spellcheck="false"
          autocomplete="off"
          dir="auto"
          value={title}
          oninput={onTitle}
          onblur={onTitleDone}
          onkeydown={(e) => e.key === 'Enter' && (e.currentTarget as HTMLInputElement).blur()}
        />
        <p class="date">{dateLine}</p>
      </div>
      <div class="actions">
        {#if offline}<span class="pill" role="status"><WIcon name="offline" size={14} /> Offline</span>{/if}
        {#if hasLive && !editing}
          <button type="button" class="button ghost square" title="Refresh live widgets" aria-label="Refresh live widgets" onclick={refreshAll}>
            <WIcon name="refresh" size={17} />
          </button>
        {/if}
        <button type="button" class="button" onclick={() => void loadPicker().then(() => (pickerOpen = true))} data-action="add">
          <WIcon name="plus" size={16} /> Add widget
        </button>
        {#if data.widgets.length}
          <button type="button" class="button" class:primary={editing} aria-pressed={editing} onclick={() => (editing = !editing)} data-action="edit">
            <WIcon name={editing ? 'done' : 'edit'} size={16} />
            {editing ? 'Done' : 'Edit'}
          </button>
        {/if}
      </div>
    </header>
    {#if editing}
      <p class="hint">Drag a widget to move it, its corner to resize. With the keyboard: arrow keys move, Shift and arrow keys resize, Delete removes.</p>
    {/if}

    {#if data.widgets.length}
      <Grid
        widgets={data.widgets}
        {editing}
        {onlayout}
        {onremove}
        onsettings={openSettings}
        {onupdate}
        {oncache}
        onannounce={say}
      />
    {:else if Starters}
      <Starters onpick={applyStarter} onadd={() => void loadPicker().then(() => (pickerOpen = true))} />
    {/if}
  {:else if status === 'loading'}
    <div class="loading" aria-hidden="true"><span></span><span></span><span></span></div>
  {:else if Gone}
    <Gone {status} onrestore={restoreDoc} />
  {/if}
</main>

{#if Picker && pickerOpen}
  <Picker onadd={addWidget} onclose={() => (pickerOpen = false)} />
{/if}
{#if Settings && settingsId}
  {@const w = data.widgets.find((x) => x.id === settingsId)}
  {#if w}
    <Settings widget={w} update={(patch: Cfg, undoable?: boolean) => onupdate(w.id, patch, undoable)} rename={(name: string) => onrename(w.id, name)} onremove={() => { settingsId = null; onremove(w.id); }} onclose={() => (settingsId = null)} />
  {/if}
{/if}

{#if toast}
  <div class="toast" role="status">
    <span>{toast.text}</span>
    {#if toast.undo && removed}
      <button type="button" class="link-button" onclick={() => { undo(); toast = null; }}>Undo</button>
    {/if}
  </div>
{/if}
<div class="sr" aria-live="polite">{announce}</div>

<style>
  .page {
    max-width: 1480px;
    margin: 0 auto;
    padding: 36px clamp(16px, 4vw, 48px) 64px;
  }
  .top {
    display: flex;
    flex-wrap: wrap;
    align-items: flex-end;
    justify-content: space-between;
    gap: var(--space-3) var(--space-5);
    margin-bottom: 22px;
  }
  .heading {
    flex: 1 1 280px;
    min-width: 0;
  }
  .title {
    width: 100%;
    margin: 0 0 0 -6px;
    padding: 2px 6px;
    border: 0;
    border-radius: var(--radius-md);
    background: transparent;
    color: var(--text-primary);
    font-size: var(--text-3xl);
    font-weight: var(--weight-semibold);
    font-feature-settings: var(--font-display-features);
    letter-spacing: -0.02em;
    line-height: 1.2;
    text-overflow: ellipsis;
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .title:hover {
    background: var(--surface-hover);
  }
  .title:focus-visible {
    outline: none;
    background: var(--surface);
    box-shadow: inset 0 0 0 1.5px var(--focus-ring);
  }
  .date {
    margin: 2px 0 0;
    color: var(--text-secondary);
    font-size: var(--text-md);
  }
  .actions {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2);
  }
  .square {
    width: var(--control-h);
    padding: 0;
  }
  .pill {
    display: inline-flex;
    align-items: center;
    gap: 6px;
    height: 26px;
    padding: 0 10px;
    border-radius: var(--radius-full);
    background: color-mix(in oklab, var(--warning) 14%, transparent);
    color: var(--text-primary);
    font-size: var(--text-sm);
  }
  .hint {
    margin: -8px 0 18px;
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .loading {
    display: grid;
    grid-template-columns: repeat(3, 1fr);
    gap: 14px;
    margin-top: 90px;
  }
  .loading span {
    height: 160px;
    border-radius: var(--radius-xl);
    background: var(--skeleton);
  }
  .toast {
    position: fixed;
    bottom: 24px;
    left: 50%;
    z-index: 20;
    display: flex;
    align-items: center;
    gap: var(--space-3);
    padding: 10px 12px 10px 16px;
    border-radius: var(--radius-lg);
    background: var(--surface-raised);
    box-shadow: var(--rim), var(--shadow-popover);
    font-size: var(--text-md);
    translate: -50% 0;
    transition:
      opacity var(--motion-micro) var(--ease-out),
      translate var(--motion-standard) var(--ease-spring);
    @starting-style {
      opacity: 0;
      translate: -50% 8px;
    }
  }
  .sr {
    position: absolute;
    width: 1px;
    height: 1px;
    overflow: hidden;
    clip-path: inset(50%);
    white-space: nowrap;
  }
</style>
