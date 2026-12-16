<script lang="ts">
  // Settings → Import (IMP-001..003): bookmarks, history and search engines from Chrome, Edge and Brave on this
  // computer (components/import/ImportPanel.svelte). A lazy chunk (sections.ts). Passwords: the CSV guide of the
  // Passwords section (PWD-005). Contract: docs/bridge/import.md.
  import ImportPanel from '../../components/import/ImportPanel.svelte';
  import { connectPage } from '../../lib/page-bridge';

  const bridge = connectPage();
  const call = (cmd: string, args?: Record<string, unknown>) => bridge.call(cmd, args);
</script>

<div class="card pad" id="import-browsers">
  <ImportPanel {call} onpasswords={() => (location.hash = '#passwords-import')} />
</div>

<style>
  .pad {
    padding: var(--space-5);
  }
</style>
