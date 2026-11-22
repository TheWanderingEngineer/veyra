<script lang="ts">
  import Icon from './Icon.svelte';
  import BookmarkStar from './bookmarks/BookmarkStar.svelte';
  import DownloadsButton from './downloads/DownloadsButton.svelte';
  import MainMenu from './menu/MainMenu.svelte';
  import ShieldsButton from './shields/ShieldsButton.svelte';
  import { send, ui } from '../lib/store.svelte';

  const hasTab = $derived(ui.activeId !== null);
</script>

<div class="nav" role="toolbar" aria-label="Navigation">
  <button
    class="icon-button"
    type="button"
    aria-label="Back"
    title="Back"
    disabled={!ui.nav.canGoBack}
    onclick={() => send('nav.back', {})}
  >
    <Icon name="back" />
  </button>
  <button
    class="icon-button"
    type="button"
    aria-label="Forward"
    title="Forward"
    disabled={!ui.nav.canGoForward}
    onclick={() => send('nav.forward', {})}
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
  <ShieldsButton />
  <DownloadsButton />
  <BookmarkStar />
  <MainMenu />
</div>

<style>
  .nav {
    display: flex;
    align-items: center;
    gap: var(--space-1);
    height: 36px;
    /* --inset: room for the macOS traffic lights (layout event), 0 on Windows. */
    padding: 0 var(--space-2) 0 calc(var(--space-2) + var(--inset, 0px));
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
</style>
