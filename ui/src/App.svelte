<script lang="ts">
  import { onMount } from 'svelte';
  import AddressBar from './components/AddressBar.svelte';
  import ExtensionBar from './components/ExtensionBar.svelte';
  import Footer from './components/Footer.svelte';
  import NavBar from './components/NavBar.svelte';
  import TabList from './components/TabList.svelte';
  import UpdatePrompt from './components/menu/UpdatePrompt.svelte';
  import { start, ui } from './lib/store.svelte';
  // Private window tint (INC-003, THM-010): applies while <html data-private> is set (see store.svelte.ts).
  import './styles/private.css';

  // Window chrome (WIN-002, OSW-001, VT-002): title strip colors, the tab panel's resize handle / icon rail and peek
  // are one lazy chunk (sidebar JS budget), mounted right after the bridge connects.
  let Chrome = $state.raw<typeof import('./components/PanelChrome.svelte').default | null>(null);

  onMount(() => {
    start().then(
      () => import('./components/PanelChrome.svelte').then((m) => (Chrome = m.default)),
      (err: unknown) => console.error('[veyra] bridge failed to start', err),
    );
  });

  // No page context menu on browser chrome (text fields keep theirs).
  function onContextMenu(e: MouseEvent): void {
    if (!(e.target instanceof HTMLInputElement)) e.preventDefault();
  }
</script>

<svelte:document oncontextmenu={onContextMenu} />

<aside
  class="sidebar"
  aria-label={ui.private ? 'Browser sidebar, private window' : 'Browser sidebar'}
  style:--inset="{ui.layout.inset}px"
>
  {#snippet privateLabel()}
    <!-- INC-003: always-visible private label (the tint alone is not enough). -->
    <p class="private-label" title="Private window: history, cookies and site data are not saved">
      <svg class="icon" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true">
        <path d="M3 10h18M6.5 10l1.6-5h7.8l1.6 5" />
        <circle cx="7.5" cy="16" r="3" />
        <circle cx="16.5" cy="16" r="3" />
        <path d="M10.5 16h3" />
      </svg>
      Private window
    </p>
  {/snippet}
  <!-- On top, except where the OS window buttons (macOS traffic lights, layout inset) sit level with the nav row. -->
  {#if ui.private && !ui.layout.inset}{@render privateLabel()}{/if}
  <NavBar />
  {#if ui.private && ui.layout.inset}{@render privateLabel()}{/if}
  {#if Chrome}<Chrome />{/if}
  <UpdatePrompt />
  <AddressBar />
  <!-- Extensions sit with the other browser controls, right under the address field.
       Private windows: extensions are off (INC-004), so no extension buttons. -->
  {#if !ui.private}<ExtensionBar />{/if}
  <TabList />
  {#if ui.mock}<p class="mock-badge" title="window.cefQuery is not available; using the development mock">Mock bridge</p>{/if}
  <Footer />
</aside>

<style>
  .sidebar {
    position: relative;
    display: flex;
    flex-direction: column;
    height: 100%;
    padding-top: var(--space-1);
  }
  /* Hairline separating the sidebar from the web content view to its right: its own layer over the rows (the
     sticky New tab row and the list scroll under it), under the resize grip, never hit-tested. */
  .sidebar::after {
    content: '';
    position: absolute;
    inset: 0 0 0 auto;
    z-index: 6;
    width: var(--border-w);
    background: var(--border);
    pointer-events: none;
  }
  .mock-badge {
    margin: 0 var(--space-3) var(--space-2);
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .private-label {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    margin: 0 var(--space-2) var(--space-1);
    padding: 3px var(--space-2);
    border-radius: var(--radius-md);
    background: var(--private-bg);
    color: var(--private-fg);
    font-size: var(--text-sm);
    font-weight: var(--weight-semibold);
  }
  @media (forced-colors: active) {
    .private-label {
      border: 1px solid CanvasText;
    }
  }
</style>
