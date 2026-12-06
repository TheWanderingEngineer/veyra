// Mirrored tab groups (docs/bridge/sharedgroups.md): reply validation (every reply is untrusted input) and the
// wording of the group header's mirror mark. Pure TypeScript without imports, so ui/tests/sharedgroups.test.mjs
// can load it directly.

export interface MirrorStatus {
  /** This window can mirror groups (a normal window; private windows never mirror). */
  available: boolean;
  /** Mirrored groups sync now: signed in, this profile linked, "Mirrored tab groups" on in Settings → Sync. */
  syncing: boolean;
  /** Mirrored groups of this profile, and the most it may have. */
  count: number;
  max: number;
}

export const NO_MIRROR: MirrorStatus = { available: false, syncing: false, count: 0, max: 0 };

const int = (v: unknown, min: number, max: number): number =>
  typeof v === 'number' && Number.isInteger(v) ? Math.min(max, Math.max(min, v)) : min;

export function parseStatus(reply: unknown): MirrorStatus {
  if (!reply || typeof reply !== 'object') return NO_MIRROR;
  const r = reply as Record<string, unknown>;
  if (r.available !== true) return NO_MIRROR;
  return { available: true, syncing: r.syncing === true, count: int(r.count, 0, 1000), max: int(r.max, 0, 1000) };
}

/** "Mirror on all devices" is offered for a group that is not mirrored while there is room for one more. */
export function canMirror(s: MirrorStatus): boolean {
  return s.available && s.count < s.max;
}

/** Tooltip and accessible text of a mirrored group's mark. */
export function markText(s: MirrorStatus): string {
  return s.syncing ? 'Mirrored on all your devices' : 'Mirroring paused: turn on sync for mirrored tab groups in Settings';
}
