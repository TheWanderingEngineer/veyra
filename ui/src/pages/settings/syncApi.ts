// Data layer of the Sync section of veyra://settings/ (lazily loaded with SyncSection.svelte). Contract:
// docs/bridge/sync.md. Every reply and event is untrusted input and is validated here.
import { api } from './api';
import { PageBridgeError } from '../../lib/page-bridge';

export type SyncState = 'loading' | 'signed_out' | 'signing_in' | 'ok' | 'syncing' | 'offline' | 'error' | 'removed';
export type FlowKind =
  | ''
  | 'register'
  | 'signin'
  | 'recover'
  | 'change_password'
  | 'pair_show'
  | 'pair_join'
  | 'delete'
  | 'signout';
export type FlowStep =
  | ''
  | 'working'
  | 'deriving'
  | 'recovery_kit'
  | 'new_password'
  | 'show_code'
  | 'compare'
  | 'waiting'
  | 'done'
  | 'error';

/** The dialogs of SyncDialog.svelte. */
export type DialogMode = 'register' | 'signin' | 'recover' | 'change' | 'pairShow' | 'pairJoin' | 'delete' | 'kit';

/** Data types a profile can sync (Settings -> Sync). */
export const TYPES = [
  { id: 'bookmarks', label: 'Bookmarks' },
  { id: 'history', label: 'History' },
  { id: 'tabs', label: 'Open tabs' },
  { id: 'settings', label: 'Settings' },
  { id: 'passwords', label: 'Passwords' },
] as const;

export interface Flow {
  kind: FlowKind;
  step: FlowStep;
  progress: number;
  error: string;
  recoveryKey: string;
  kitText: string;
  code: string;
  sas: string;
  peerName: string;
}

export interface SyncProfile {
  dir: string;
  name: string;
  color: string;
  avatar: string;
  current: boolean;
  enabled: boolean;
  types: string[];
  syncId: string;
}

export interface SyncStatus {
  state: SyncState;
  message: string;
  server: string;
  username: string;
  accountId: string;
  deviceId: string;
  deviceName: string;
  lastSync: number;
  lastError: number;
  connected: boolean;
  rollbackWarning: boolean;
  recoveryKitPending: boolean;
  pendingChanges: number;
  collections: string[];
  flow: Flow;
  profiles: SyncProfile[];
}

export interface Device {
  id: string;
  name: string;
  platform: string;
  created: number;
  lastSeen: number;
  current: boolean;
  revoked: boolean;
  verified: boolean;
  enrolledVia: string;
}

export interface Diagnostics {
  collections: { name: string; lastSeq: number; maxSeenSeq: number; records: number; pending: number; fullResync: boolean; lastSync: number }[];
  log: { time: number; kind: string; collection: string; message: string }[];
}

const STATES: readonly SyncState[] = ['loading', 'signed_out', 'signing_in', 'ok', 'syncing', 'offline', 'error', 'removed'];
const KINDS: readonly FlowKind[] = ['', 'register', 'signin', 'recover', 'change_password', 'pair_show', 'pair_join', 'delete', 'signout'];
const STEPS: readonly FlowStep[] = ['', 'working', 'deriving', 'recovery_kit', 'new_password', 'show_code', 'compare', 'waiting', 'done', 'error'];

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max: number): string => (typeof v === 'string' ? v.slice(0, max) : '');
const num = (v: unknown): number => (typeof v === 'number' && Number.isFinite(v) && v > 0 ? v : 0);
const strs = (v: unknown, max: number): string[] =>
  Array.isArray(v) ? v.filter((x): x is string => typeof x === 'string' && x.length <= 64).slice(0, max) : [];

function parseFlow(v: unknown): Flow {
  const o = isObj(v) ? v : {};
  return {
    kind: KINDS.includes(o.kind as FlowKind) ? (o.kind as FlowKind) : '',
    step: STEPS.includes(o.step as FlowStep) ? (o.step as FlowStep) : '',
    progress: Math.min(1, num(o.progress)),
    error: str(o.error, 500),
    recoveryKey: str(o.recoveryKey, 64),
    kitText: str(o.kitText, 4096),
    code: str(o.code, 16),
    sas: str(o.sas, 16),
    peerName: str(o.peerName, 80),
  };
}

function parseProfile(v: unknown): SyncProfile | null {
  if (!isObj(v) || typeof v.dir !== 'string' || !v.dir) return null;
  return {
    dir: v.dir.slice(0, 128),
    name: str(v.name, 120),
    color: str(v.color, 16),
    avatar: str(v.avatar, 32),
    current: v.current === true,
    enabled: v.enabled === true,
    types: strs(v.types, 16),
    syncId: str(v.syncId, 16),
  };
}

export function parseStatus(v: unknown): SyncStatus {
  if (!isObj(v) || !STATES.includes(v.state as SyncState)) throw new Error('malformed sync status');
  return {
    state: v.state as SyncState,
    message: str(v.message, 300),
    server: str(v.server, 512),
    username: str(v.username, 64),
    accountId: str(v.accountId, 64),
    deviceId: str(v.deviceId, 64),
    deviceName: str(v.deviceName, 80),
    lastSync: num(v.lastSync),
    lastError: num(v.lastError),
    connected: v.connected === true,
    rollbackWarning: v.rollbackWarning === true,
    recoveryKitPending: v.recoveryKitPending === true,
    pendingChanges: Math.floor(num(v.pendingChanges)),
    collections: strs(v.collections, 300),
    flow: parseFlow(v.flow),
    profiles: Array.isArray(v.profiles) ? v.profiles.map(parseProfile).filter((p): p is SyncProfile => p !== null).slice(0, 64) : [],
  };
}

function parseDevices(v: unknown): Device[] {
  if (!isObj(v) || !Array.isArray(v.devices)) throw new Error('malformed sync.devices reply');
  const out: Device[] = [];
  for (const d of v.devices) {
    if (!isObj(d) || typeof d.id !== 'string') continue;
    out.push({
      id: d.id.slice(0, 64),
      name: str(d.name, 80) || 'Unnamed device',
      platform: str(d.platform, 32),
      created: num(d.created),
      lastSeen: num(d.lastSeen),
      current: d.current === true,
      revoked: d.revoked === true,
      verified: d.verified === true,
      enrolledVia: str(d.enrolledVia, 32),
    });
  }
  return out;
}

function parseDiagnostics(v: unknown): Diagnostics {
  const o = isObj(v) ? v : {};
  const colls = Array.isArray(o.collections) ? o.collections : [];
  const log = Array.isArray(o.log) ? o.log : [];
  return {
    collections: colls.filter(isObj).map((c) => ({
      name: str(c.name, 64),
      lastSeq: num(c.lastSeq),
      maxSeenSeq: num(c.maxSeenSeq),
      records: Math.floor(num(c.records)),
      pending: Math.floor(num(c.pending)),
      fullResync: c.fullResync === true,
      lastSync: num(c.lastSync),
    })),
    log: log.filter(isObj).map((l) => ({ time: num(l.time), kind: str(l.kind, 16), collection: str(l.collection, 64), message: str(l.message, 300) })),
  };
}

/** The browser's own reason for a refused command ("Sign out first."). */
export function reason(e: unknown): string {
  const text = e instanceof Error ? e.message : String(e);
  return e instanceof PageBridgeError ? text.replace(/^.*? failed \(-?\d+\): /, '') : text;
}

/** Client-side password strength hint (the browser checks the real rules: length, common passwords, ...). */
export function passwordHint(pw: string, username: string): { score: number; text: string } {
  const len = [...pw].length;
  if (!pw) return { score: 0, text: '' };
  if (len < 10) return { score: 0, text: `${10 - len} more character${10 - len === 1 ? '' : 's'} needed` };
  if (username && pw.toLowerCase().includes(username.toLowerCase())) return { score: 0, text: "Don't use your username" };
  const classes = [/[a-z]/, /[A-Z]/, /[0-9]/, /[^A-Za-z0-9]/].filter((r) => r.test(pw)).length;
  const score = Math.min(4, Math.max(1, Math.floor(len / 6) + classes - 1));
  return { score, text: ['Too weak', 'Weak', 'Fair', 'Good', 'Strong'][score]! };
}

const status = async (cmd: string, args: Record<string, unknown> = {}) => parseStatus(await api.call(cmd, args));

export const sync = {
  get: () => status('sync.status'),
  syncNow: () => status('sync.syncNow'),
  setServer: (url: string) => status('sync.setServer', { url }),
  register: (server: string, username: string, password: string, password2: string) =>
    status('sync.register', { server, username, password, password2 }),
  signIn: (server: string, username: string, password: string, defaultProfile = '') =>
    status('sync.signIn', { server, username, password, defaultProfile }),
  recover: (server: string, who: string, recoveryKey: string) => status('sync.recover', { server, who, recoveryKey }),
  setNewPassword: (password: string, password2: string) => status('sync.setNewPassword', { password, password2 }),
  changePassword: (current: string, password: string, password2: string) =>
    status('sync.changePassword', { current, password, password2 }),
  confirmKit: () => status('sync.confirmKit'),
  recoveryKit: async () => {
    const r = await api.call('sync.recoveryKit');
    return isObj(r) ? str(r.text, 4096) : '';
  },
  startPairing: () => status('sync.startPairing'),
  confirmPairing: () => status('sync.confirmPairing'),
  joinPairing: (server: string, code: string) => status('sync.joinPairing', { server, code }),
  cancelFlow: () => status('sync.cancelFlow'),
  dismissFlow: () => status('sync.dismissFlow'),
  deleteAccount: (password: string) => status('sync.deleteAccount', { password }),
  signOut: async () => {
    const r = await api.call('sync.signOut');
    return isObj(r) ? str(r.serverError, 300) : '';
  },
  devices: async () => parseDevices(await api.call('sync.devices')),
  removeDevice: (id: string) => api.call('sync.removeDevice', { id }),
  setProfileSync: (dir: string, enabled: boolean, types: string[]) => status('sync.setProfileSync', { dir, enabled, types }),
  diagnostics: async () => parseDiagnostics(await api.call('sync.diagnostics')),
};

/** "Synced 2 min ago" */
export function ago(ms: number): string {
  if (!ms) return 'never';
  const d = Date.now() - ms;
  if (d >= 0 && d < 60_000) return 'just now';
  if (d >= 0 && d < 3_600_000) return `${Math.floor(d / 60_000)} min ago`;
  if (d >= 0 && d < 86_400_000) return `${Math.floor(d / 3_600_000)} h ago`;
  return new Date(ms).toLocaleString();
}
