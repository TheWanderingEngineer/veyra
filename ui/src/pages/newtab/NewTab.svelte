<script lang="ts">
  // Veyra new tab page (veyra://newtab/): NTP-001 (fast, local only), NTP-003 (three styles with tweaks),
  // NTP-004 (recently closed widget), STR-001 (restore previous session). Nothing here is focused on load:
  // NTP-002 puts focus in the sidebar address field. Data: docs/bridge/newtab.md; history.* and session.* are
  // optional (their sections hide when the command fails).
  import {
    applyPatch,
    call,
    defaultConfig,
    errorText,
    inkFor,
    isAnimated,
    isLive,
    label,
    loadWallpaper,
    MAX_SHORTCUTS,
    openUrl,
    parseClosed,
    parseConfig,
    parseLastSession,
    parseShortcuts,
    parseSites,
    sameSite,
    subscribe,
    type ClockSize,
    type ClosedItem,
    type Config,
    type ConfigPatch,
    type LastSession,
    type Shortcut,
    type Site,
  } from './api';
  import Backdrop from './Backdrop.svelte';
  import Clock from './Clock.svelte';
  import FoldMark from './FoldMark.svelte';
  import Glyph from './Glyph.svelte';
  import SearchBox from './SearchBox.svelte';
  import Tiles, { type TileItem } from './Tiles.svelte';
  import { raiseToasts, toast } from '../../lib/toast';

  let config = $state<Config>(defaultConfig());
  let ready = $state(false);
  let shortcuts = $state<Shortcut[] | null>(null);
  let sites = $state<Site[] | null>(null);
  let session = $state<LastSession | null>(null);
  let sessionDismissed = $state(false);
  let closed = $state<ClosedItem[] | null>(null);
  let sessionFeature = $state(true); // False once session.* answered with an error.
  let customizing = $state(false);
  let editor = $state<{ target: Shortcut | null } | null>(null);
  // Loaded on first use (separate chunks): the first paint only parses what it shows (NTP-001).
  let CustomizePanel = $state.raw<typeof import('./Customize.svelte').default | null>(null);
  let ShortcutEditor = $state.raw<typeof import('./ShortcutDialog.svelte').default | null>(null);
  let RestoreAction = $state.raw<typeof import('./SessionRestore.svelte').default | null>(null);
  let ClosedWidget = $state.raw<typeof import('./RecentlyClosed.svelte').default | null>(null);
  let FocusWidget = $state.raw<typeof import('./FocusNote.svelte').default | null>(null);
  let QuoteWidget = $state.raw<typeof import('./Quote.svelte').default | null>(null);
  // The layouts of NTP-008 (Focus, Dashboard, Zen, Split, Agenda, Cinema): one lazy chunk that arranges the page's
  // own pieces (the snippets below), loaded when one of them is shown.
  let Layout = $state.raw<typeof import('./layouts/Layout.svelte').default | null>(null);
  // The user's own background image (newtab.getWallpaper), loaded only while a style uses it.
  let wallpaper = $state<string | null>(null);
  let wallpaperState: 'idle' | 'loading' | 'done' = 'idle';
  // The shown live background's tone (from its catalog entry, reported by the live chunk).
  let liveTone = $state<'dark' | 'light'>('dark');
  let pendingSaves = 0;

  // Private window (INC-001, INC-003): the browser serves this page with <html data-private>. The page then shows
  // the private explainer with the private tint (both in a lazy chunk), and no session restore offer or recently
  // closed list (the session feature also answers empty for private callers).
  const isPrivate = document.documentElement.hasAttribute('data-private');
  let PrivateIntro = $state.raw<typeof import('./PrivateIntro.svelte').default | null>(null);
  if (isPrivate) import('./PrivateIntro.svelte').then((m) => (PrivateIntro = m.default));
  // The reading list and usage meters widgets (NTP-004, MEM-008): a chunk that mounts itself (extras.ts).
  else import('./extras');

  // ------------------------------------------------------------------------------------------------------
  // Loading

  async function loadConfig() {
    try {
      config = parseConfig(await call('newtab.getConfig'));
      // An image background shows with the first paint (or the 250 ms fallback below), not after it.
      if (!isPrivate && config[config.style].background === 'image') await refreshWallpaper();
    } catch {
      /* Defaults stay. */
    } finally {
      ready = true;
    }
  }
  async function refreshWallpaper() {
    wallpaperState = 'loading';
    try {
      wallpaper = await loadWallpaper();
    } catch {
      wallpaper = null;
    }
    wallpaperState = 'done';
  }
  async function loadShortcuts() {
    try {
      shortcuts = parseShortcuts(await call('newtab.listShortcuts'));
    } catch {
      shortcuts = null;
    }
  }
  async function loadSites() {
    try {
      sites = parseSites(await call('history.topSites', { limit: 24 }));
    } catch {
      sites = null;
    }
  }
  async function loadSession() {
    try {
      session = parseLastSession(await call('session.lastSession'));
      if (session && !RestoreAction) RestoreAction = (await import('./SessionRestore.svelte')).default;
    } catch {
      session = null;
      sessionFeature = false;
    }
  }
  async function loadClosed() {
    try {
      closed = parseClosed(await call('session.recentlyClosed', { limit: 6 }));
    } catch {
      closed = null;
    }
  }

  loadConfig();
  loadShortcuts();
  loadSites();
  if (!isPrivate) loadSession();
  // Never leave the page blank if the browser is slow to answer: show the defaults.
  setTimeout(() => (ready = true), 250);

  let closedChunk: Promise<unknown> | null = null;
  $effect(() => {
    if (!config.recentlyClosed || isPrivate || !widgetsOn) return;
    loadClosed();
    closedChunk ??= import('./RecentlyClosed.svelte').then((m) => (ClosedWidget = m.default));
  });

  $effect(() => {
    if (background === 'image' && wallpaperState === 'idle') refreshWallpaper();
  });
  let focusChunk: Promise<unknown> | null = null;
  let quoteChunk: Promise<unknown> | null = null;
  $effect(() => {
    if (extended && !Layout) import('./layouts/Layout.svelte').then((m) => (Layout = m.default));
  });
  $effect(() => {
    if (!widgetsOn && style !== 'pomodoro') return;
    if (config.widgets.focus || style === 'pomodoro') focusChunk ??= import('./FocusNote.svelte').then((m) => (FocusWidget = m.default));
    if (config.widgets.quote) quoteChunk ??= import('./Quote.svelte').then((m) => (QuoteWidget = m.default));
  });

  async function openCustomize() {
    CustomizePanel ??= (await import('./Customize.svelte')).default;
    customizing = true;
  }
  async function openEditor(target: Shortcut | null) {
    ShortcutEditor ??= (await import('./ShortcutDialog.svelte')).default;
    editor = { target };
  }

  let sitesTimer = 0;
  subscribe((e) => {
    if (e.event === 'newtab.changed') {
      if (e.data.what === 'wallpaper') {
        if (wallpaperState !== 'idle') refreshWallpaper();
        return;
      }
      if (e.data.what !== 'shortcuts' && pendingSaves === 0) loadConfig();
      if (e.data.what !== 'config') loadShortcuts();
    } else if (e.event === 'newtab.live') {
      // Download progress of live backgrounds, for the live chunk (backdrop and Customize) if it is loaded.
      dispatchEvent(new CustomEvent('veyra:live', { detail: e.data }));
    } else if (e.event === 'history.changed') {
      clearTimeout(sitesTimer);
      sitesTimer = window.setTimeout(loadSites, 1000);
    } else if (e.event === 'session.changed' && !isPrivate) {
      loadSession();
      if (config.recentlyClosed) loadClosed();
    }
  });

  // ------------------------------------------------------------------------------------------------------
  // Derived layout

  const style = $derived(config.style);
  // One of the layouts drawn by the layouts/ chunk; layouts that show the widgets (recently closed, focus, quote).
  const extended = $derived(style !== 'search' && style !== 'minimal' && style !== 'clock');
  const widgetsOn = $derived(style !== 'minimal' && style !== 'pomodoro' && style !== 'zen' && style !== 'cinema');
  const tweaks = $derived.by(() => {
    if (style === 'clock' || style === 'search' || style === 'split') return config[style];
    const t = { ...config.search, rows: 2, density: 'compact' as const, topSites: true, shortcuts: false };
    if (style === 'dashboard') return { ...t, shortcuts: config.dashboard.shortcuts, topSites: config.dashboard.topSites };
    return style === 'zen' ? { ...t, rows: 1, shortcuts: config.zen.shortcuts } : t;
  });
  // Private: no background gradient over the private tint.
  const background = $derived(isPrivate ? 'none' : config[style].background);
  // What is drawn: an image background without a stored image shows the page's normal colors.
  const shown = $derived(background === 'image' && !wallpaper ? 'none' : background);
  const perRow = $derived(tweaks.density === 'compact' ? 8 : 6);
  const showTiles = $derived(tweaks.shortcuts);
  // Text color over the background (auto from the background's tone, dim and brightness, or forced).
  const ink = $derived(inkFor(shown, config.backdrop, !!wallpaper, liveTone));
  // Detailed backgrounds (an image, a scene or a video) get a soft shadow under the text and a light scrim.
  const busy = $derived(ink !== 'none' && (shown === 'image' || isAnimated(shown) || isLive(shown)));

  const tiles = $derived.by((): TileItem[] => {
    if (!showTiles) return [];
    const cap = tweaks.rows * perRow;
    const out: TileItem[] = [];
    const pinned = shortcuts ?? [];
    pinned.slice(0, cap).forEach((s, index) => out.push({ kind: 'shortcut', key: `s${s.id}`, shortcut: s, index }));
    const canAdd = shortcuts !== null && pinned.length < MAX_SHORTCUTS;
    const room = cap - out.length - (canAdd ? 1 : 0);
    if (tweaks.topSites && sites && room > 0) {
      const extra = sites.filter((site) => !pinned.some((s) => sameSite(s.url, site.url))).slice(0, room);
      for (const site of extra) out.push({ kind: 'site', key: `u${site.url}`, site });
    }
    if (canAdd && out.length < cap) out.push({ kind: 'add', key: 'add' });
    return out;
  });

  const showClosed = $derived(widgetsOn && config.recentlyClosed && sessionFeature && !!closed?.length);
  const showSession = $derived(!!session && !sessionDismissed);

  // ------------------------------------------------------------------------------------------------------
  // Actions

  // Failures and Undo are toasts (UI-031, lib/toast.ts), above the Customize button in the bottom right corner.
  raiseToasts();
  const fail = (text: string) => toast(text, { kind: 'error' });

  async function run(action: Promise<unknown>, failure: string) {
    try {
      await action;
      return true;
    } catch (e) {
      fail(`${failure} (${errorText(e)})`);
      return false;
    }
  }

  /** Live preview while a slider moves; the final value is saved on release (save). */
  function preview(patch: ConfigPatch) {
    config = applyPatch(config, patch);
  }

  async function save(patch: ConfigPatch) {
    config = applyPatch(config, patch);
    pendingSaves++;
    try {
      const saved = parseConfig(await call('newtab.setConfig', patch as Record<string, unknown>));
      if (pendingSaves === 1) config = saved;
    } catch (e) {
      fail(`Could not save the setting (${errorText(e)})`);
      pendingSaves--;
      await loadConfig();
      return;
    }
    pendingSaves--;
  }

  function open(url: string, background: boolean) {
    run(openUrl(url, background), 'Could not open the page');
  }

  async function remove(s: Shortcut) {
    const index = shortcuts?.findIndex((x) => x.id === s.id) ?? -1;
    if (!(await run(call('newtab.removeShortcut', { id: s.id }), 'Could not remove the shortcut'))) return;
    await loadShortcuts();
    // Keyboard focus moves to the tile that took the removed one's place.
    requestAnimationFrame(() => document.querySelectorAll<HTMLElement>('.tiles .link')[Math.max(index, 0)]?.focus());
    toast(`Removed “${label(s.title, s.url)}”`, {
      action: {
        label: 'Undo',
        run: async () => {
          await run(call('newtab.addShortcut', { title: s.title, url: s.url, index: Math.max(index, 0) }), 'Could not restore the shortcut');
          await loadShortcuts();
        },
      },
    });
  }

  async function move(s: Shortcut, index: number) {
    if (!shortcuts || index < 0 || index >= shortcuts.length) return;
    try {
      const list = parseShortcuts(await call('newtab.moveShortcut', { id: s.id, index }));
      if (list) shortcuts = list;
      // Keep keyboard focus on the moved tile's menu button.
      requestAnimationFrame(() => document.getElementById(`more-s${s.id}`)?.focus());
    } catch (e) {
      fail(`Could not move the shortcut (${errorText(e)})`);
    }
  }

  async function pin(site: Site) {
    if (await run(call('newtab.addShortcut', { title: site.title.slice(0, 80), url: site.url }), 'Could not pin the site')) {
      await loadShortcuts();
    }
  }

  async function restoreSession() {
    if (await run(call('session.restoreLast'), 'Could not restore the session')) session = null;
  }

  async function reopen(item: ClosedItem) {
    if (await run(call('session.reopen', { id: item.id }), 'Could not reopen')) loadClosed();
  }
</script>

<!-- The page's pieces, placed by the three original layouts here and by the others in layouts/Layout.svelte. -->
{#snippet clockView(size: ClockSize, greeting: boolean)}
  <Clock
    h24={config.clock24h}
    seconds={config.clock.seconds}
    {greeting}
    name={config.greetingName}
    weight={config.clock.weight}
    {size}
    face={config.clockFace}
    date={config.clockDate}
  />
{/snippet}
{#snippet searchView()}<SearchBox variant={config.layout.searchBox} />{/snippet}
{#snippet focusView()}
  {#if FocusWidget && (config.widgets.focus || style === 'pomodoro')}
    <FocusWidget focus={config.focus} onChange={(focus) => save({ focus })} />
  {/if}
{/snippet}
{#snippet introView()}
  {#if PrivateIntro}<PrivateIntro />{/if}
  {#if showSession && session && RestoreAction}
    <RestoreAction {session} onRestore={restoreSession} onDismiss={() => (sessionDismissed = true)} />
  {/if}
{/snippet}
{#snippet tilesView()}
  {#if showTiles && tiles.length}
    <Tiles
      {tiles}
      density={tweaks.density}
      shape={config.tiles.shape}
      labels={config.tiles.labels}
      shortcutCount={shortcuts?.length ?? 0}
      onOpen={open}
      onAdd={() => openEditor(null)}
      onEdit={openEditor}
      onRemove={remove}
      onMove={move}
      onPin={pin}
    />
  {/if}
{/snippet}
{#snippet closedView()}
  {#if showClosed && closed && ClosedWidget}<ClosedWidget items={closed} onReopen={reopen} />{/if}
{/snippet}
{#snippet quoteView()}
  {#if QuoteWidget && config.widgets.quote && widgetsOn}<QuoteWidget />{/if}
{/snippet}

<!-- A private page stays hidden until its tint (in the PrivateIntro chunk) has loaded, a layout until its chunk has. -->
<main
  class="page ink-{ink} align-{config.layout.align}"
  class:busy
  class:ready={ready && (!isPrivate || !!PrivateIntro) && (!extended || !!Layout)}
>
  <Backdrop background={shown} backdrop={config.backdrop} image={wallpaper} onTone={(t) => (liveTone = t)} />

  <div class="stage style-{style}">
    {#if style === 'minimal'}
      <div class="mark"><FoldMark size={72} /></div>
    {:else if style === 'clock'}
      {@render clockView(config.clock.size, config.clock.greeting)}
    {:else if style === 'search'}
      <h1 class="sr-only">New Tab</h1>
      {@render searchView()}
    {:else if Layout}
      <Layout
        {style}
        {config}
        {sites}
        {isPrivate}
        onChange={save}
        onOpen={open}
        clock={clockView}
        search={searchView}
        tiles={tilesView}
        focus={focusView}
        closed={closedView}
        quote={quoteView}
        intro={introView}
      />
    {/if}

    {#if !extended}
      {#if style !== 'minimal'}{@render focusView()}{/if}
      {@render introView()}
      {@render tilesView()}
      {@render closedView()}
      {@render quoteView()}
    {/if}
  </div>

  <button type="button" class="customize" onclick={openCustomize}>
    <Glyph name="sliders" size={16} /><span>Customize</span>
  </button>
</main>

{#if customizing && CustomizePanel}
  <CustomizePanel
    {config}
    {wallpaper}
    {isPrivate}
    widgets={sessionFeature}
    onChange={save}
    onPreview={preview}
    onWallpaper={(image) => {
      wallpaper = image;
      wallpaperState = 'done';
    }}
    onClose={() => (customizing = false)}
  />
{/if}
{#if editor && ShortcutEditor}
  <ShortcutEditor target={editor.target} onDone={loadShortcuts} onClose={() => (editor = null)} />
{/if}

<style>
  /* The page's ink over the plain window (the ink-* classes below override them over a background), and its two
     transitions: a state change, and a spring for what moves. */
  .page {
    --ink: var(--text-primary);
    --ink-2: var(--text-secondary);
    --field-bg: var(--surface);
    --field-border: var(--border);
    --field-hover: var(--border-strong);
    --tile-hover: var(--surface-hover);
    --pill: #0000;
    --ring: var(--focus-ring);
    --t: var(--motion-micro) var(--ease-standard);
    --s: var(--motion-standard) var(--ease-spring);
    position: relative;
    min-height: 100vh;
    color: var(--text-primary);
    visibility: hidden;
  }
  .page.ready {
    visibility: visible;
  }
  /* Text over a background: light ink on dark backgrounds, dark ink on light ones, theme-following ink on
     adaptive ones (inkFor in config.ts). The variables are page-local, so dialogs and menus (which use the normal
     tokens) are unaffected. */
  .ink-light {
    --ink: #ffffff;
    --ink-on: #17161f;
    --ink-2: rgb(255 255 255 / 0.8);
    --ink-warn: #ffd59a;
    --field-bg: rgb(255 255 255 / 0.14);
    --field-border: rgb(255 255 255 / 0.2);
    --field-hover: rgb(255 255 255 / 0.38);
    --field-focus: rgb(255 255 255 / 0.75);
    --tile-hover: rgb(255 255 255 / 0.13);
    /* The Customize pill and the focus ring over any dark background or scene. */
    --pill: rgb(0 0 0 / 0.22);
    --ring: #a49bff;
    --fold-front: #ffffff;
    --fold-back: rgb(255 255 255 / 0.62);
    color: var(--ink);
  }
  .ink-dark,
  .ink-adaptive {
    --ink: light-dark(#17161f, #ffffff);
    --ink-on: light-dark(#ffffff, #17161f);
    --ink-2: light-dark(rgb(23 22 31 / 0.72), rgb(255 255 255 / 0.8));
    --ink-warn: light-dark(#8a4b00, #ffd59a);
    --field-bg: light-dark(rgb(255 255 255 / 0.62), rgb(255 255 255 / 0.14));
    --field-border: light-dark(rgb(23 22 31 / 0.1), rgb(255 255 255 / 0.2));
    --field-hover: light-dark(rgb(23 22 31 / 0.24), rgb(255 255 255 / 0.38));
    --field-focus: light-dark(rgb(23 22 31 / 0.55), rgb(255 255 255 / 0.75));
    --tile-hover: light-dark(rgb(23 22 31 / 0.07), rgb(255 255 255 / 0.13));
    --pill: light-dark(rgb(255 255 255 / 0.5), rgb(0 0 0 / 0.22));
    color: var(--ink);
  }
  /* Forced dark ink stays dark in the dark theme too. */
  .ink-dark {
    color-scheme: light;
  }
  /* Detailed backgrounds: a soft shadow under the text (the scrim behind the content is in Backdrop.svelte). */
  .busy {
    --ink-shadow: 0 1px 2px rgb(0 0 0 / 0.25), 0 2px 18px rgb(0 0 0 / 0.3);
  }
  .busy.ink-dark {
    --ink-shadow: 0 0 18px rgb(255 255 255 / 0.5);
  }
  .stage {
    position: relative;
    z-index: 1;
    isolation: isolate;
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: var(--space-6);
    min-height: 100vh;
    padding: 19vh var(--space-6) 96px;
  }
  .style-minimal {
    justify-content: center;
    padding-top: 0;
  }
  .style-clock {
    padding-top: 15vh;
  }
  /* Centered: two flexible spacers around the content (the quote, if shown, sits after the second one). */
  .align-center .stage {
    padding-top: var(--space-6);
  }
  .align-center .stage::before,
  .align-center .stage::after {
    content: '';
    flex: 1 1 0;
  }
  .mark {
    opacity: 0.9;
  }
  .busy .mark {
    filter: drop-shadow(0 2px 14px rgb(0 0 0 / 0.3));
  }
  /* A quiet pill: no fill over the window; a soft tint under the text over a background, so it reads over any
     scene. */
  .customize {
    position: fixed;
    z-index: 1;
    right: var(--space-4);
    bottom: var(--space-4);
    display: inline-flex;
    align-items: center;
    gap: 6px;
    height: 30px;
    padding: 0 var(--space-3) 0 10px;
    border: 0;
    border-radius: var(--radius-full);
    background-color: var(--pill);
    box-shadow: inset 0 0 0 0.5px var(--field-border, transparent);
    color: var(--ink-2);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
    cursor: pointer;
    transition:
      background-color var(--t),
      color var(--t),
      scale var(--s);
  }
  .customize:hover {
    background-color: var(--tile-hover);
    color: var(--ink);
    transition-duration: var(--motion-instant);
  }
  .customize:active {
    scale: 0.97;
  }
</style>
