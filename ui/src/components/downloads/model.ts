// Download items from the downloads bridge (docs/bridge/downloads.md), shared by the sidebar indicator and
// veyra://downloads/. Replies and events are untrusted input: parsed here, malformed rows dropped.

export type DlState = 'in_progress' | 'paused' | 'complete' | 'cancelled' | 'interrupted';
export type Danger = 'safe' | 'archive' | 'dangerous';

export interface Download {
  id: number;
  url: string;
  fileName: string;
  path: string;
  totalBytes: number; // -1 when unknown
  receivedBytes: number;
  speed: number; // bytes per second
  state: DlState;
  danger: Danger;
  startTime: number;
  endTime: number;
  private: boolean;
  /** Controllable in this session (pause/resume/cancel). */
  live: boolean;
  /** "network" | "file" | "server" | "shutdown" | "crash" | "virus" | "blocked" | "security" | "removed" | "" for interrupted downloads. */
  error: string;
  /** Only from downloads.list, for complete downloads. */
  fileExists?: boolean;
  /** MIME type the server sent ("" if none). */
  mime: string;
  /** Category from the name and MIME type (DL-008; every item). */
  kind: Kind;
  /** Category from the file's first bytes (downloads.list only, finished files on disk); wins over |kind|. */
  fileKind?: Kind;
  /** DL-010: why it waits for Keep / Discard before it is saved ("" = not held). */
  held: HeldReason | '';
}

/** DL-010 (app/features/downloads/core/download_risk.h RiskReasonName). */
export type HeldReason = 'shell-file' | 'disguised' | 'insecure' | 'data-url' | 'foreign-blob' | 'no-gesture' | 'risky';
const HELD: HeldReason[] = ['shell-file', 'disguised', 'insecure', 'data-url', 'foreign-blob', 'no-gesture'];

/** DL-008 categories (app/features/downloads/core/file_kind.h). */
export type Kind = 'documents' | 'images' | 'video' | 'audio' | 'archives' | 'apps' | 'code' | 'other';
export const KINDS: Kind[] = ['documents', 'images', 'video', 'audio', 'archives', 'apps', 'code', 'other'];

export interface Changed {
  items: Download[];
  removed: number[];
  /** A private-window download changed: private windows list again (its details are not broadcast). */
  privateChanged: boolean;
}

const STATES: DlState[] = ['in_progress', 'paused', 'complete', 'cancelled', 'interrupted'];
const DANGERS: Danger[] = ['safe', 'archive', 'dangerous'];
const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const num = (v: unknown): number | null => (typeof v === 'number' && Number.isFinite(v) ? v : null);
const str = (v: unknown, max: number): string => (typeof v === 'string' ? v.slice(0, max) : '');

export function parseDownload(v: unknown): Download | null {
  if (!isObj(v)) return null;
  const id = num(v.id);
  const state = STATES.find((s) => s === v.state);
  if (id === null || !state) return null;
  const d: Download = {
    id,
    url: str(v.url, 8192),
    fileName: str(v.fileName, 512) || 'download',
    path: str(v.path, 4096),
    totalBytes: num(v.totalBytes) ?? -1,
    receivedBytes: num(v.receivedBytes) ?? 0,
    speed: num(v.speed) ?? 0,
    state,
    // Unknown danger values err on the side of caution.
    danger: DANGERS.find((x) => x === v.danger) ?? 'dangerous',
    startTime: num(v.startTime) ?? 0,
    endTime: num(v.endTime) ?? 0,
    private: v.private === true,
    live: v.live === true,
    error: str(v.error, 32),
    mime: str(v.mime, 128),
    kind: KINDS.find((k) => k === v.kind) ?? 'other',
    // An unknown reason still shows Keep / Discard (a newer browser's reason).
    held: typeof v.held === 'string' && v.held ? (HELD.find((h) => h === v.held) ?? 'risky') : '',
  };
  const fileKind = KINDS.find((k) => k === v.fileKind);
  if (fileKind) d.fileKind = fileKind;
  if (typeof v.fileExists === 'boolean' && state === 'complete') d.fileExists = v.fileExists;
  return d;
}

const parseItems = (v: unknown): Download[] =>
  Array.isArray(v) ? v.map(parseDownload).filter((d): d is Download => d !== null) : [];

export function parseList(reply: unknown): Download[] {
  if (!isObj(reply) || !Array.isArray(reply.items)) throw new Error('malformed downloads.list reply');
  return parseItems(reply.items);
}

export function parseChanged(data: Record<string, unknown>): Changed {
  return {
    items: parseItems(data.items),
    removed: Array.isArray(data.removed) ? data.removed.filter((x): x is number => num(x) !== null) : [],
    privateChanged: data.privateChanged === true,
  };
}

/** Applies an event to a list (newest first). Events do not carry fileExists or fileKind: the previous values are kept. */
export function merge(list: Download[], c: Changed): Download[] {
  const byId = new Map(list.map((d) => [d.id, d]));
  for (const id of c.removed) byId.delete(id);
  for (const d of c.items) {
    const old = byId.get(d.id);
    const exists = d.fileExists === undefined && old?.fileExists !== undefined && d.state === 'complete';
    const kind = !d.fileKind && d.state === 'complete' && old?.path === d.path ? old?.fileKind : undefined;
    byId.set(
      d.id,
      exists || kind ? { ...d, ...(exists ? { fileExists: old?.fileExists } : {}), ...(kind ? { fileKind: kind } : {}) } : d,
    );
  }
  return [...byId.values()].sort((a, b) => b.id - a.id);
}

export const isActive = (d: Download): boolean => d.state === 'in_progress' || d.state === 'paused';

const units = ['B', 'KB', 'MB', 'GB', 'TB'];
export function formatBytes(n: number): string {
  let v = Math.max(0, n);
  let u = 0;
  while (v >= 1024 && u < units.length - 1) {
    v /= 1024;
    u++;
  }
  return `${u === 0 || v >= 100 ? Math.round(v) : v.toFixed(1)} ${units[u]}`;
}

/** Remaining time ("12 s", "4 min", "1 h 5 min"), or "" if unknown. */
export function timeLeft(d: Download): string {
  if (d.state !== 'in_progress' || d.totalBytes <= 0 || d.speed <= 0) return '';
  const s = Math.ceil(Math.max(0, d.totalBytes - d.receivedBytes) / d.speed);
  if (s < 60) return `${s} s`;
  if (s < 3600) return `${Math.round(s / 60)} min`;
  return `${Math.floor(s / 3600)} h ${Math.round((s % 3600) / 60)} min`;
}

const ERRORS: Record<string, string> = {
  network: 'Network error',
  file: 'Could not save the file',
  server: 'Server error',
  shutdown: 'Veyra was closed',
  crash: 'Veyra stopped',
  virus: 'Blocked: your antivirus found a threat and removed it',
  blocked: 'Blocked by your computer’s security settings',
  security: 'Blocked: the security check failed',
  removed: 'Removed right after downloading, most likely by your antivirus',
};

/** The antivirus or a policy stopped it: never offered again (no Retry / Resume). */
export const isBlocked = (d: Download): boolean =>
  d.state === 'interrupted' && (d.error === 'virus' || d.error === 'blocked' || d.error === 'security' || d.error === 'removed');

/** One-line status: progress, result or failure reason. */
export function statusText(d: Download): string {
  const size = d.totalBytes > 0 ? `${formatBytes(d.receivedBytes)} of ${formatBytes(d.totalBytes)}` : formatBytes(d.receivedBytes);
  switch (d.state) {
    case 'in_progress': {
      if (d.held) return 'Waiting for you: keep or discard?';
      const left = timeLeft(d);
      return [size, d.speed > 0 ? `${formatBytes(d.speed)}/s` : '', left ? `${left} left` : ''].filter(Boolean).join(' · ');
    }
    case 'paused':
      return `Paused · ${size}`;
    case 'complete':
      return d.fileExists === false ? 'Deleted' : formatBytes(d.receivedBytes);
    case 'cancelled':
      return 'Cancelled';
    case 'interrupted':
      // No reason: still running when Veyra quit or crashed.
      return ERRORS[d.error] ? `Failed · ${ERRORS[d.error]}` : 'Interrupted';
  }
}

/** 0..1, or null if the size is unknown. */
export function fraction(d: Download): number | null {
  return d.totalBytes > 0 ? Math.min(1, d.receivedBytes / d.totalBytes) : null;
}

export function dangerMessage(d: Download): string {
  return d.danger === 'dangerous'
    ? `“${d.fileName}” can run programs or change your computer. Open it only if you trust where it came from.`
    : `“${d.fileName}” is an archive or disk image that may contain programs. Open it only if you trust where it came from.`;
}

/** DL-010: why a held download waits, in plain words (the notice bar says the same: downloads_feature.cc HeldText). */
export function heldMessage(d: Download): string {
  const name = `“${d.fileName}”`;
  switch (d.held) {
    case 'shell-file':
      return `${name} is a Windows shortcut-type file that can leak your Windows sign-in just by being shown in a folder. Sites almost never need to send it.`;
    case 'disguised':
      return `${name} is a program made to look like a document or picture.`;
    case 'insecure':
      return `${name} is a program sent over an unsecured connection (http): it could have been swapped on the way.`;
    case 'data-url':
      return `${name} is a program the page made up itself, not a file from its server.`;
    case 'foreign-blob':
      return `${name} is a program made by another site than the one you are on.`;
    case 'no-gesture':
      return `This site started downloading the program ${name} without a click from you.`;
    default:
      return `${name} looks risky.`;
  }
}
