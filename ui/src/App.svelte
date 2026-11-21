<script lang="ts">
  import { onMount } from 'svelte';
  import AddressBar from './components/AddressBar.svelte';
  import ExtensionBar from './components/ExtensionBar.svelte';
  import Footer from './components/Footer.svelte';
  import NavBar from './components/NavBar.svelte';
  import TabList from './components/TabList.svelte';
  import { start, ui } from './lib/store.svelte';

  onMount(() => {
    start().catch((err: unknown) => console.error('[veyra] bridge failed to start', err));
  });

  // No page context menu on browser chrome (text fields keep theirs).
  function onContextMenu(e: MouseEvent): void {
    if (!(e.target instanceof HTMLInputElement)) e.preventDefault();
  }
</script>

<svelte:document oncontextmenu={onContextMenu} />

<aside class="sidebar" aria-label="Browser sidebar">
  <NavBar />
  <AddressBar />
  <!-- Extensions sit with the other browser controls, right under the address field. -->
  <ExtensionBar />
  <TabList />
  {#if ui.mock}<p class="mock-badge" title="window.cefQuery is not available; using the development mock">Mock bridge</p>{/if}
  <Footer />
</aside>

<style>
  .sidebar {
    display: flex;
    flex-direction: column;
    height: 100%;
    padding-top: var(--space-1);
    /* Hairline separating the sidebar from the web content view to its right. */
    box-shadow: inset calc(-1 * var(--border-w)) 0 0 var(--border);
  }
  .mock-badge {
    margin: 0 var(--space-3) var(--space-2);
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
</style>
