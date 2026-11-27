// Data layer of the Updates section of veyra://settings/ (lazily loaded with UpdatesSection.svelte). Contract:
// docs/bridge/update.md (UPD-001, UPD-006, UPD-008). Every reply and event is untrusted input and is validated here.
import { api } from './api';
import { PageBridgeError } from '../../lib/page-bridge';

export type UpdateState = 'off' | 'idle' | 'checking' | 'downloading' | 'verifying' | 'ready' | 'error';
export type OffReason = '' | 'not-installed' | 'no-feed' | 'no-key' | 'unsupported' | 'translocated' | 'not-writable';
export type Channel = 'stable' | 'dev';

export interface Release {
  version: string;
  critical: boolean;
  notes: string;
  published: string;
}

export interface UpdateStatus {
  state: UpdateState;
  off: OffReason;
  message: string;
  version: string;
  channel: Channel;
  feedUrl: string;
  feedLocked: boolean;
  autoCheck: boolean;
  lastCheck: number;
  error: string;
  progress: number;
  available: Release | null;
  ready: Release | null;
  installed: boolean;
}

/** Longest update server URL the bridge accepts. */
export const FEED_MAX = 512;

const STATES: readonly UpdateState[] = ['off', 'idle', 'checking', 'downloading', 'verifying', 'ready', 'error'];
const OFF: readonly OffReason[] = ['not-installed', 'no-feed', 'no-key', 'unsupported', 'translocated', 'not-writable'];

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max: number): string => (typeof v === 'string' ? v.slice(0, max) : '');
const time = (v: unknown): number => (typeof v === 'number' && Number.isFinite(v) && v > 0 ? v : 0);

function parseRelease(v: unknown): Release | null {
  if (!isObj(v) || typeof v.version !== 'string' || !v.version) return null;
  const published = str(v.published, 64);
  return {
    version: v.version.slice(0, 32),
    critical: v.critical === true,
    notes: str(v.notes, 8192),
    published: published && !Number.isNaN(Date.parse(published)) ? published : '',
  };
}

export function parseStatus(v: unknown): UpdateStatus {
  if (!isObj(v) || !STATES.includes(v.state as UpdateState)) throw new Error('malformed update status');
  const state = v.state as UpdateState;
  const progress = typeof v.progress === 'number' && Number.isFinite(v.progress) ? Math.min(1, Math.max(0, v.progress)) : 0;
  return {
    state,
    off: state === 'off' && OFF.includes(v.off as OffReason) ? (v.off as OffReason) : '',
    message: str(v.message, 300),
    version: str(v.version, 32),
    channel: v.channel === 'dev' ? 'dev' : 'stable',
    feedUrl: str(v.feedUrl, FEED_MAX),
    feedLocked: v.feedLocked === true,
    autoCheck: v.autoCheck === true,
    lastCheck: time(v.lastCheck),
    error: str(v.error, 500),
    progress,
    available: parseRelease(v.available),
    ready: parseRelease(v.ready),
    installed: v.installed === true,
  };
}

/** Client-side check of an update server URL (the browser checks again): '' or an absolute http(s) URL. */
export function feedUrlProblem(url: string): string {
  if (!url) return '';
  if (url.length > FEED_MAX) return `At most ${FEED_MAX} characters.`;
  let u: URL;
  try {
    u = new URL(url);
  } catch {
    return 'Enter a full address that starts with https:// or http://.';
  }
  if (u.protocol !== 'https:' && u.protocol !== 'http:') return 'Only https:// and http:// addresses are possible.';
  if (u.username || u.password) return 'The address cannot contain a user name or password.';
  if (u.hash || url.includes('#')) return 'The address cannot contain a fragment (#).';
  return '';
}

/** The browser's own reason for a failed command (for example the 409 "Update server not configured"). */
export function reason(e: unknown): string {
  const text = e instanceof Error ? e.message : String(e);
  return (e instanceof PageBridgeError ? text.replace(/^.*? failed \(-?\d+\): /, '') : text).replace(/ \(\d+\)$/, '');
}

const status = async (cmd: string, args: Record<string, unknown> = {}) => parseStatus(await api.call(cmd, args));

export const updates = {
  get: () => status('update.status'),
  check: () => status('update.check'),
  restart: () => api.call('update.restart'),
  setChannel: (channel: Channel) => status('update.setChannel', { channel }),
  setFeedUrl: (url: string) => status('update.setFeedUrl', { url }),
  setAutoCheck: (enabled: boolean) => status('update.setAutoCheck', { enabled }),
};
