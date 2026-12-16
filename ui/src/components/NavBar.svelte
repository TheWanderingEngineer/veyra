<script lang="ts">
  import Icon from './Icon.svelte';
  import BookmarkStar from './bookmarks/BookmarkStar.svelte';
  import DownloadsButton from './downloads/DownloadsButton.svelte';
  import MainMenu from './menu/MainMenu.svelte';
  import PasswordButton from './passwords/PasswordButton.svelte';
  import ShieldsButton from './shields/ShieldsButton.svelte';
  import { send, ui } from '../lib/store.svelte';

  const hasTab = $derived(ui.activeId !== null);

  // PG-001: right click (or the context menu key) or a press held 500 ms on Back / Forward lists the pages in that
  // direction (HistoryMenu.svelte, mounted by historyOpen.ts: one lazy chunk). A disabled button has nothing to
  // list and opens nothing. No attribute spreads or blocks here: the sidebar's eager bundle is nearly full.
  let timer: ReturnType<typeof setTimeout> | undefined;
  let held = false;
  const history = (b: HTMLElement, forward: boolean) => void import('./historyOpen').then((m) => m.openHistory(b, forward));
  function press(e: PointerEvent, forward: boolean) {
    held = false;
    clearTimeout(timer);
    const b = e.currentTarget as HTMLElement;
    if (!e.button) timer = setTimeout(() => ((held = true), history(b, forward)), 500);
  }
  const release = () => clearTimeout(timer);
  function menu(e: MouseEvent, forward: boolean) {
    e.preventDefault();
    history(e.currentTarget as HTMLElement, forward);
  }
  // The release after a hold opened the menu is not a click.
  const go = (forward: boolean) => (held ? (held = false) : send(forward ? 'nav.forward' : 'nav.back', {}));
</script>

{#snippet tools()}
  <PasswordButton />
  <ShieldsButton />
  <DownloadsButton />
  <BookmarkStar />
  <MainMenu />
{/snippet}

<!-- macOS (layout inset > 0: the traffic lights' room): two rows, since the lights and all eight buttons do not fit
     a 264 px row. The first is the title bar row: the lights' corner (a drag area) and the tools on the right; Back /
     Forward / Reload go below. Windows (inset 0): one row. -->
<div class="nav" class:two={ui.layout.inset > 0} role="toolbar" aria-label="Navigation">
  {#if ui.layout.inset}
    <span class="lights" aria-hidden="true"></span>
    {@render tools()}
    <span class="break" aria-hidden="true"></span>
  {/if}
  <button
    class="icon-button"
    type="button"
    aria-label="Back"
    title="Back (right-click or hold for history)"
    disabled={!ui.nav.canGoBack}
    onpointerdown={(e) => press(e, false)}
    onpointerup={release}
    onpointerleave={release}
    oncontextmenu={(e) => menu(e, false)}
    onclick={() => go(false)}
  >
    <Icon name="back" />
  </button>
  <button
    class="icon-button"
    type="button"
    aria-label="Forward"
    title="Forward (right-click or hold for history)"
    disabled={!ui.nav.canGoForward}
    onpointerdown={(e) => press(e, true)}
    onpointerup={release}
    onpointerleave={release}
    oncontextmenu={(e) => menu(e, true)}
    onclick={() => go(true)}
  >
    <Icon name="forward" />
  </button>
  <!-- One element for reload/stop so keyboard focus survives the swap. -->
  <button
    class="icon-button"
    type="button"
    aria-label={ui.nav.loading ? 'Stop loading' : 'Reload'}
    title={ui.nav.loading ? 'Stop loading' : 'Reload'}
    disabled={!hasTab}
    onclick={() => send(ui.nav.loading ? 'nav.stop' : 'nav.reload', {})}
  >
    <Icon name={ui.nav.loading ? 'stop' : 'reload'} />
  </button>
  <!-- Right end of the row: downloads (DL-005, only while there are recent
       downloads), bookmark star (BMK-001, Ctrl+D), main menu (UI-050). -->
  <span class="spacer"></span>
  {#if !ui.layout.inset}{@render tools()}{/if}
</div>

<style>
  .nav {
    display: flex;
    align-items: center;
    gap: var(--space-1);
    /* 34 px (UI-001: slimmer top chrome, 0.4.0; was 36): the Mac's traffic lights are centred on this row
       (app/core/window_layout.h kMacTitlebarHeight = 4 + 34 + 4). */
    height: 34px;
    padding: 0 var(--space-2);
    /* Near the minimum width (200 px) all eight buttons still fit: no gaps, narrower buttons. */
    @media (max-width: 255px) {
      gap: 0;
      padding: 0 var(--space-1);
      & :global(.icon-button) {
        width: 24px;
      }
    }
    /* Above the tab list so the bookmark editor can drop down over it. */
    position: relative;
    z-index: 6;
  }
  /* The empty part of the row moves the window (WIN-002): the browser process reads -webkit-app-region regions
     of this document only. Buttons stay clickable around it. */
  .spacer {
    flex: 1;
    align-self: stretch;
    -webkit-app-region: drag;
  }
  /* The two-row macOS variant (.two, .lights, .break) is styled by styles/mac.css, a lazy chunk. */
</style>
