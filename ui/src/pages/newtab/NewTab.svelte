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
    label,
    MAX_SHORTCUTS,
    openUrl,
    parseClosed,
    parseConfig,
    parseLastSession,
    parseShortcuts,
    parseSites,
    sameSite,
    subscribe,
    type ClosedItem,
    type Config,
    type ConfigPatch,
    type LastSession,
    type Shortcut,
    type Site,
  } from './api';
  import Clock from './Clock.svelte';
  import FoldMark from './FoldMark.svelte';
  import Glyph from './Glyph.svelte';
  import SearchBox from './SearchBox.svelte';
  import Tiles, { type TileItem } from './Tiles.svelte';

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
  let toast = $state<{ text: string; undo?: () => void } | null>(null);
  let pendingSaves = 0;

  // Private window (INC-001, INC-003): the browser serves this page with <html data-private>. The page then shows
  // the private explainer with the private tint (both in a lazy chunk), and no session restore offer or recently
  // closed list (the session feature also answers empty for private callers).
  const isPrivate = document.documentElement.hasAttribute('data-private');
  let PrivateIntro = $state.raw<typeof import('./PrivateIntro.svelte').default | null>(null);
  if (isPrivate) import('./PrivateIntro.svelte').then((m) => (PrivateIntro = m.default));

  // ------------------------------------------------------------------------------------------------------
  // Loading

  async function loadConfig() {
    try {
      config = parseConfig(await call('newtab.getConfig'));
    } catch {
      /* Defaults stay. */
    } finally {
      ready = true;
    }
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
    if (!config.recentlyClosed || isPrivate) return;
    loadClosed();
    closedChunk ??= import('./RecentlyClosed.svelte').then((m) => (ClosedWidget = m.default));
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
      if (e.data.what !== 'shortcuts' && pendingSaves === 0) loadConfig();
      if (e.data.what !== 'config') loadShortcuts();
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
  const tweaks = $derived(style === 'clock' ? config.clock : config.search);
  // Private: no background gradient over the private tint.
  const background = $derived(isPrivate ? 'none' : config[style].background);
  const perRow = $derived(tweaks.density === 'compact' ? 8 : 6);
  const showTiles = $derived(style !== 'minimal' && tweaks.shortcuts);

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

  const showClosed = $derived(style !== 'minimal' && config.recentlyClosed && sessionFeature && !!closed?.length);
  const showSession = $derived(!!session && !sessionDismissed);

  // ------------------------------------------------------------------------------------------------------
  // Actions

  let toastTimer = 0;
  function notify(text: string, undo?: () => void) {
    toast = { text, undo };
    clearTimeout(toastTimer);
    toastTimer = window.setTimeout(() => (toast = null), undo ? 8000 : 5000);
  }

  async function run(action: Promise<unknown>, failure: string) {
    try {
      await action;
      return true;
    } catch (e) {
      notify(`${failure} (${errorText(e)})`);
      return false;
    }
  }

  async function save(patch: ConfigPatch) {
    config = applyPatch(config, patch);
    pendingSaves++;
    try {
      const saved = parseConfig(await call('newtab.setConfig', patch as Record<string, unknown>));
      if (pendingSaves === 1) config = saved;
    } catch (e) {
      notify(`Could not save the setting (${errorText(e)})`);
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
    notify(`Removed “${label(s.title, s.url)}”`, async () => {
      toast = null;
      await run(call('newtab.addShortcut', { title: s.title, url: s.url, index: Math.max(index, 0) }), 'Could not restore the shortcut');
      await loadShortcuts();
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
      notify(`Could not move the shortcut (${errorText(e)})`);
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

<!-- A private page stays hidden until its tint (in the PrivateIntro chunk) has loaded. -->
<main class="page bg-{background}" class:on-bg={background !== 'none'} class:ready={ready && (!isPrivate || !!PrivateIntro)}>
  <div class="stage style-{style}">
    {#if style === 'minimal'}
      <div class="mark"><FoldMark size={72} /></div>
    {:else if style === 'clock'}
      <Clock h24={config.clock24h} seconds={config.clock.seconds} greeting={config.clock.greeting} name={config.greetingName} />
    {:else}
      <h1 class="sr-only">New Tab</h1>
      <SearchBox />
    {/if}

    {#if PrivateIntro}
      <PrivateIntro />
    {/if}

    {#if showSession && session && RestoreAction}
      <RestoreAction {session} onRestore={restoreSession} onDismiss={() => (sessionDismissed = true)} />
    {/if}

    {#if showTiles && tiles.length}
      <Tiles
        {tiles}
        density={tweaks.density}
        shortcutCount={shortcuts?.length ?? 0}
        onOpen={open}
        onAdd={() => openEditor(null)}
        onEdit={openEditor}
        onRemove={remove}
        onMove={move}
        onPin={pin}
      />
    {/if}

    {#if showClosed && closed && ClosedWidget}
      <ClosedWidget items={closed} onReopen={reopen} />
    {/if}
  </div>

  <button type="button" class="customize" onclick={openCustomize}>
    <Glyph name="sliders" size={16} /><span>Customize</span>
  </button>

  {#if toast}
    <div class="toast" role="status">
      <span>{toast.text}</span>
      {#if toast.undo}<button type="button" onclick={toast.undo}>Undo</button>{/if}
    </div>
  {/if}
</main>

{#if customizing && CustomizePanel}
  <CustomizePanel {config} widgets={sessionFeature} onChange={save} onClose={() => (customizing = false)} />
{/if}
{#if editor && ShortcutEditor}
  <ShortcutEditor target={editor.target} onDone={loadShortcuts} onClose={() => (editor = null)} />
{/if}

<style>
  .page {
    position: relative;
    min-height: 100vh;
    color: var(--text-primary);
    visibility: hidden;
  }
  .page.ready {
    visibility: visible;
  }
  /* Over a gradient: light text and translucent controls, in both themes. The variables are page-local, so
     dialogs and menus (which use the normal tokens) are unaffected. */
  .on-bg {
    --ink: #ffffff;
    --ink-2: rgb(255 255 255 / 0.78);
    --ink-warn: #ffd59a;
    --field-bg: rgb(255 255 255 / 0.14);
    --field-border: rgb(255 255 255 / 0.22);
    --field-hover: rgb(255 255 255 / 0.4);
    --field-focus: rgb(255 255 255 / 0.75);
    --tile-hover: rgb(255 255 255 / 0.12);
    --fold-front: #ffffff;
    --fold-back: rgb(255 255 255 / 0.62);
    color: var(--ink);
  }
  .stage {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: var(--space-6);
    min-height: 100vh;
    padding: 22vh var(--space-6) 96px;
  }
  .style-minimal {
    justify-content: center;
    padding-top: 0;
  }
  .style-clock {
    padding-top: 16vh;
  }
  .mark {
    opacity: 0.9;
  }
  .customize {
    position: fixed;
    right: var(--space-4);
    bottom: var(--space-4);
    display: inline-flex;
    align-items: center;
    gap: var(--space-2);
    height: var(--control-h);
    padding: 0 var(--space-3);
    border: 0;
    border-radius: var(--radius-full);
    background: none;
    color: var(--ink-2, var(--text-secondary));
    font-size: var(--text-md);
    cursor: pointer;
    opacity: 0.8;
  }
  .customize:hover,
  .customize:focus-visible {
    background: var(--tile-hover, var(--surface-hover));
    color: inherit;
    opacity: 1;
  }
  .toast {
    position: fixed;
    left: 50%;
    bottom: var(--space-6);
    display: flex;
    align-items: center;
    gap: var(--space-3);
    max-width: calc(100vw - 32px);
    padding: var(--space-2) var(--space-2) var(--space-2) var(--space-4);
    border-radius: var(--radius-lg);
    background: var(--text-primary);
    color: var(--bg);
    font-size: var(--text-md);
    box-shadow: 0 8px 28px rgb(19 18 26 / 0.24);
    transform: translateX(-50%);
  }
  .toast button {
    height: 28px;
    padding: 0 var(--space-3);
    border: 0;
    border-radius: var(--radius-md);
    background: none;
    color: inherit;
    font-weight: var(--weight-semibold);
    cursor: pointer;
  }
  .toast button:hover {
    background: color-mix(in oklab, var(--bg) 16%, transparent);
  }
  .toast:not(:has(button)) {
    padding-right: var(--space-4);
  }
</style>
