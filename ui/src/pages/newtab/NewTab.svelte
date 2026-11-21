<script lang="ts">
  // Placeholder new tab page (Phase 2 foundation). The full page (NTP-001..: styles, shortcuts, top sites)
  // replaces this; it already proves the internal-page path: served from veyra://newtab/, bridge access
  // limited to the commands allowed for this host.
  import { connectPage } from '../../lib/page-bridge';

  const bridge = connectPage(async (cmd, args) => {
    console.info('[dev mock]', cmd, args);
    return { ok: true };
  });

  let text = $state('');
  let error = $state('');
  let version = $state('');

  // Bridge check: the "about" feature answers this page (allowed for veyra://newtab).
  bridge.call('about.version').then(
    (v) => {
      if (typeof v === 'object' && v !== null && typeof (v as { veyra?: unknown }).veyra === 'string') {
        version = `Veyra ${(v as { veyra: string }).veyra}`;
      }
    },
    () => {},
  );

  async function submit(event: SubmitEvent) {
    event.preventDefault();
    const value = text.trim();
    if (!value) return;
    try {
      await bridge.call('nav.go', { text: value });
    } catch (e) {
      error = e instanceof Error ? e.message : String(e);
    }
  }
</script>

<main>
  <form onsubmit={submit} role="search">
    <!-- svelte-ignore a11y_autofocus -->
    <input bind:value={text} type="search" placeholder="Search or enter address" aria-label="Search or enter address" autofocus />
  </form>
  {#if error}<p class="error" role="alert">{error}</p>{/if}
  {#if version}<p class="version">{version}</p>{/if}
</main>

<style>
  main {
    display: grid;
    place-items: center;
    align-content: center;
    gap: var(--space-3);
    min-height: 100vh;
    padding: var(--space-6);
  }
  form {
    width: min(560px, 100%);
  }
  input {
    width: 100%;
    height: 44px;
    padding: 0 var(--space-4);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-full);
    background: var(--surface);
  }
  .version {
    margin: 0;
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .error {
    margin: 0;
    color: var(--warning);
    font-size: var(--text-sm);
  }
</style>
