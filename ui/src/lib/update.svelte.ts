// Update-ready state for the sidebar (UPD-001, UPD-006; docs/bridge/update.md). Deliberately tiny: the sidebar
// only needs to know whether a staged update waits for a restart and whether it is a security fix. Filled by
// components/menu/UpdatePrompt.svelte from update.status and update.changed; the full status is the settings
// page's business.
export const update = $state({ ready: false, critical: false });

/** Applies an UpdateStatus reply or event (untrusted: anything malformed counts as "nothing ready"). */
export function applyUpdateStatus(v: unknown): void {
  const r = typeof v === 'object' && v !== null ? (v as { ready?: unknown }).ready : null;
  update.ready = typeof r === 'object' && r !== null;
  update.critical = update.ready && (r as { critical?: unknown }).critical === true;
}
