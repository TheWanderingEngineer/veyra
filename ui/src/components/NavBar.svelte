<script lang="ts">
  import Icon from './Icon.svelte';
  import BookmarkStar from './bookmarks/BookmarkStar.svelte';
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
  <!-- Bookmark the current page (BMK-001, Ctrl+D); right end of the row. -->
  <span class="spacer"></span>
  <BookmarkStar />
</div>

<style>
  .nav {
    display: flex;
    align-items: center;
    gap: var(--space-1);
    height: 36px;
    padding: 0 var(--space-2);
    /* Above the tab list so the bookmark editor can drop down over it. */
    position: relative;
    z-index: 6;
  }
  .spacer {
    flex: 1;
  }
</style>
