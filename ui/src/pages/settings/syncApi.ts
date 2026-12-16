// Data layer of the Sync section of veyra://settings/ (lazily loaded with SyncSection.svelte). Contract:
// docs/bridge/sync.md. Every reply and event is untrusted input; the parsers are ../../lib/syncModel.ts (shared with
// veyra://sync-internals/, tests/sync.test.mjs).
import { api } from './api';
import { parseDevices, parseDiagnostics, parseStatus, type MeteredMode } from '../../lib/syncModel';

export {
  ago,
  parseStatus,
  platformName,
  reason,
  type Device,
  type Diagnostics,
  type Flow,
  type FlowKind,
  type FlowStep,
  type MeteredMode,
  type SyncProfile,
  type SyncState,
  type SyncStatus,
} from '../../lib/syncModel';

/** The dialogs of SyncDialog.svelte. */
export type DialogMode =
  | 'register'
  | 'signin'
  | 'recover'
  | 'change'
  | 'pairShow'
  | 'pairJoin'
  | 'delete'
  | 'kit'
  | 'remove'
  | 'rotate';

/** Data types a profile can sync (Settings -> Sync). */
export const TYPES = [
  { id: 'bookmarks', label: 'Bookmarks' },
  { id: 'history', label: 'History' },
  { id: 'tabs', label: 'Open tabs' },
  { id: 'settings', label: 'Settings' },
  { id: 'passwords', label: 'Passwords' },
  { id: 'sharedgroups', label: 'Mirrored tab groups' },
  { id: 'readinglist', label: 'Reading list' },
  { id: 'clipboard', label: 'Universal clipboard' },
  { id: 'pinnedtabs', label: 'Pinned tabs' },
  { id: 'ambient', label: 'Ambient mixes' },
  { id: 'spaces', label: 'Spaces' },
] as const;

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max: number): string => (typeof v === 'string' ? v.slice(0, max) : '');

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
  /** Starts flow `rotate` (new account keys and recovery kit); with |removeDeviceId| that device is removed first. */
  rotateKeys: (password: string, removeDeviceId?: string) =>
    status('sync.rotateKeys', removeDeviceId ? { password, removeDeviceId } : { password }),
  setMeteredMode: (mode: MeteredMode) => status('sync.setMeteredMode', { mode }),
  /** Opens veyra://sync-internals/ in a new tab. */
  openInternals: () => api.call('sync.openInternals'),
  /** Kept for the e2e scripts; the page itself shows veyra://sync-internals/. */
  diagnostics: async () => parseDiagnostics(await api.call('sync.diagnostics')),
};
