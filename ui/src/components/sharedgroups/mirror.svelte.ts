// The mirrored-groups status of this window's profile (docs/bridge/sharedgroups.md), shared by the group header and
// the tab/group menus: asked once on first use, then kept current by sharedgroups.changed. Lazy chunk (imported by
// GroupHead and TabMenu only).
import { call, onFeatureEvent, ui } from '../../lib/store.svelte';
import { NO_MIRROR, parseStatus, type MirrorStatus } from './model';

let status = $state<MirrorStatus>(NO_MIRROR);
let started = false;

function refresh(): void {
  call('sharedgroups.status').then(
    (reply) => (status = parseStatus(reply)),
    () => (status = NO_MIRROR),
  );
}

/** The current status (reactive). Private windows never mirror (INC-001): no bridge call there. */
export function mirrorStatus(): MirrorStatus {
  if (!started && !ui.private) {
    started = true;
    onFeatureEvent('sharedgroups.changed', refresh);
    refresh();
  }
  return status;
}

/** Marks group |id| as mirrored; a message for a toast when that is not possible. */
export async function mirrorGroup(id: number): Promise<string | null> {
  try {
    await call('sharedgroups.mirror', { id });
    return null;
  } catch (e) {
    const code = (e as { code?: unknown })?.code;
    if (code === 409) return `You can mirror up to ${status.max || 10} groups`;
    if (code === 412) return 'Turn on sync for mirrored tab groups in Settings → Sync first';
    return 'Could not mirror the group';
  }
}

/** Stops mirroring group |id|: it stays here as a normal group; |closeElsewhere| closes it on the other devices. */
export function stopMirroring(id: number, closeElsewhere: boolean): void {
  call('sharedgroups.stop', { id, closeElsewhere }).catch((e) => console.warn('[veyra]', e));
}
