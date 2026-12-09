// Data layer of the System section of veyra://settings/#system (lazily loaded with SystemSection.svelte). Contract:
// docs/bridge/reliability.md (REL-002, REL-003, REL-005, REL-007, REL-009, SES-005, SES-010). Every reply is untrusted input and
// is validated here.
import { api } from './api';

export type DbState = 'ok' | 'unavailable' | 'damaged' | 'newer' | 'closed';
const STATES: readonly DbState[] = ['ok', 'unavailable', 'damaged', 'newer', 'closed'];

export interface Backup {
  name: string;
  timeMs: number;
  sizeBytes: number;
}

export interface DbInfo {
  file: string;
  label: string;
  sizeBytes: number;
  state: DbState;
  detail: string;
  diskFull: boolean;
  restoredFromMs: number;
  autoRestored: boolean;
  pendingRestore: boolean;
  backups: Backup[];
}

export interface SystemStatus {
  databases: DbInfo[];
  lastCheckMs: number;
  lastCheckOk: boolean;
  backupProblem: string;
  backupsKept: number;
  diskFull: boolean;
  crashes: { enabled: boolean; count: number; newestMs: number; sizeBytes: number };
  logBytes: number;
  /** SES-005, app-wide: the saved choice (next start), this run's state, GPU process restarts this run. */
  gpu: { enabled: boolean; activeThisRun: boolean; restartRequired: boolean; crashesThisRun: number };
}

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const num = (v: unknown): number => (typeof v === 'number' && Number.isFinite(v) && v >= 0 ? v : 0);
const str = (v: unknown, max = 256): string => (typeof v === 'string' ? v.slice(0, max) : '');
const FILE = /^[A-Za-z0-9_-]{1,60}\.db$/;
const BACKUP = /^[A-Za-z0-9_-]{1,60}-\d{8}-\d{6}\.db$/;

function parseDb(v: unknown): DbInfo | null {
  if (!isObj(v) || typeof v.file !== 'string' || !FILE.test(v.file)) return null;
  const backups = (Array.isArray(v.backups) ? v.backups : []).flatMap((b): Backup[] =>
    isObj(b) && typeof b.name === 'string' && BACKUP.test(b.name)
      ? [{ name: b.name, timeMs: num(b.timeMs), sizeBytes: num(b.sizeBytes) }]
      : [],
  );
  return {
    file: v.file,
    label: str(v.label, 64) || v.file,
    sizeBytes: num(v.sizeBytes),
    state: STATES.includes(v.state as DbState) ? (v.state as DbState) : 'closed',
    detail: str(v.detail, 200),
    diskFull: v.diskFull === true,
    restoredFromMs: num(v.restoredFromMs),
    autoRestored: v.autoRestored === true,
    pendingRestore: v.pendingRestore === true,
    backups: backups.slice(0, 20),
  };
}

export function parseStatus(v: unknown): SystemStatus {
  if (!isObj(v) || !Array.isArray(v.databases)) throw new Error('malformed status');
  const c = isObj(v.crashReports) ? v.crashReports : {};
  const g = isObj(v.hardwareAcceleration) ? v.hardwareAcceleration : {};
  return {
    databases: v.databases.map(parseDb).filter((d): d is DbInfo => d !== null).slice(0, 50),
    lastCheckMs: num(v.lastCheckMs),
    lastCheckOk: v.lastCheckOk !== false,
    backupProblem: str(v.backupProblem, 300),
    backupsKept: num(v.backupsKept),
    diskFull: v.diskFull === true,
    crashes: { enabled: c.enabled !== false, count: num(c.count), newestMs: num(c.newestMs), sizeBytes: num(c.sizeBytes) },
    logBytes: isObj(v.logs) ? num(v.logs.sizeBytes) : 0,
    gpu: {
      enabled: g.enabled !== false,
      activeThisRun: g.activeThisRun !== false,
      restartRequired: g.restartRequired === true,
      crashesThisRun: num(g.crashesThisRun),
    },
  };
}

/** REL-011: one crash report (a Crashpad minidump), newest first. */
export interface CrashItem {
  id: string;
  timeMs: number;
  processLabel: string;
  /** Veyra itself crashed (not a page or the GPU process). */
  browser: boolean;
  sizeBytes: number;
  isNew: boolean;
}
const DUMP = /^[A-Za-z0-9_.-]{1,80}\.dmp$/;

export function parseCrashes(v: unknown): CrashItem[] {
  if (!isObj(v) || !Array.isArray(v.items)) return [];
  return v.items
    .flatMap((c): CrashItem[] =>
      isObj(c) && typeof c.id === 'string' && DUMP.test(c.id) && !c.id.includes('..')
        ? [
            {
              id: c.id,
              timeMs: num(c.timeMs),
              processLabel: str(c.processLabel, 64) || 'A Veyra process',
              browser: c.browser === true,
              sizeBytes: num(c.sizeBytes),
              isNew: c.isNew === true,
            },
          ]
        : [],
    )
    .slice(0, 20);
}

export const system = {
  status: async () => parseStatus(await api.call('reliability.status')),
  crashes: async () => parseCrashes(await api.call('reliability.crashes')),
  /** Native Save dialog (Downloads suggested); resolves {cancelled} when the user backed out. */
  saveCrashReport: async (id: string): Promise<{ cancelled: boolean; path: string }> => {
    const r = await api.call('reliability.saveCrashReport', { id });
    return isObj(r) ? { cancelled: r.cancelled === true, path: str(r.path, 1024) } : { cancelled: true, path: '' };
  },
  runNow: async () => parseStatus(await api.call('reliability.runNow')),
  restore: (db: string, backup: string) => api.call('reliability.restore', { db, backup }),
  cancelRestore: (db: string) => api.call('reliability.cancelRestore', { db }),
  openFolder: (folder: 'backups' | 'crashes' | 'logs') => api.call('reliability.openFolder', { folder }),
  setHardwareAcceleration: (enabled: boolean) => api.call('reliability.setHardwareAcceleration', { enabled }),
};

/** "1.2 MB", "340 KB". */
export function size(bytes: number): string {
  if (bytes >= 1024 * 1024) return `${(bytes / (1024 * 1024)).toFixed(1)} MB`;
  return `${Math.max(1, Math.round(bytes / 1024))} KB`;
}

/** Local date and time, e.g. "Nov 22, 3:30 PM". */
export const when = (ms: number): string =>
  ms > 0 ? new Date(ms).toLocaleString(undefined, { month: 'short', day: 'numeric', hour: 'numeric', minute: '2-digit' }) : 'never';
