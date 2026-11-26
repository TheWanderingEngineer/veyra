// Saved logins of one tab (docs/bridge/passwords.md, `TabPasswords`), for the sidebar's key button and its account
// chooser. Shared by the lazy control.svelte.ts and PasswordPopover.svelte (never in the startup bundle). Replies and
// events are untrusted input: validated here.
export type Field = 'login' | 'new' | 'none';

export interface Account {
  id: string;
  username: string;
  host: string;
  exact: boolean;
}

export interface TabPasswords {
  tabId: number;
  applicable: boolean;
  origin: string;
  /** The host shown in the chooser's title ("Sign in to example.com"). */
  host: string;
  field: Field;
  /** 'identifier': the first step of an identifier-first sign-in (a pick fills the username only; the password
   * follows on the password step). */
  step: 'identifier' | 'password' | '';
  /** The account picked (or typed) on the identifier step of this sign-in: listed first and marked. */
  preselect: string;
  accounts: Account[];
  private: boolean;
}

const entryId = (v: unknown): string => (typeof v === 'string' && /^[0-9a-f]{32}$/.test(v) ? v : '');

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
export const field = (v: unknown): Field => (v === 'login' || v === 'new' ? v : 'none');

function account(v: unknown): Account | null {
  if (!isObj(v) || typeof v.id !== 'string' || !/^[0-9a-f]{32}$/.test(v.id) || typeof v.host !== 'string') return null;
  return {
    id: v.id,
    username: typeof v.username === 'string' ? v.username.slice(0, 1024) : '',
    host: v.host.slice(0, 260),
    exact: v.exact !== false,
  };
}

/** A `passwords.forTab` reply; null when malformed. Exact-origin accounts first, at most 100. */
export function parseTab(v: unknown): TabPasswords | null {
  if (!isObj(v) || !Number.isSafeInteger(v.tabId)) return null;
  const origin = typeof v.origin === 'string' && /^https?:\/\/[^/]+$/i.test(v.origin) ? v.origin : '';
  const list = (Array.isArray(v.accounts) ? v.accounts : []).map(account).filter((a): a is Account => a !== null);
  const sorted = [...list.filter((a) => a.exact), ...list.filter((a) => !a.exact)];
  const pre = entryId(v.preselect);
  const picked = sorted.find((a) => a.id === pre);
  return {
    tabId: v.tabId as number,
    applicable: v.applicable === true && origin !== '',
    origin,
    host: origin.replace(/^https?:\/\//i, ''),
    field: field(v.field),
    step: v.step === 'identifier' || v.step === 'password' ? v.step : '',
    preselect: picked ? pre : '',
    accounts: (picked ? [picked, ...sorted.filter((a) => a !== picked)] : sorted).slice(0, 100),
    private: v.private === true,
  };
}

/** A `passwords.field` event: {tabId, field, accounts, filled?, preselect?}; null when malformed. `filled`: the
 * browser filled the login picked on the identifier step into this password step (no chooser then). */
export function parseFieldEvent(
  v: unknown,
): { tabId: number; field: Field; accounts: number; filled: boolean; preselect: string } | null {
  if (!isObj(v) || !Number.isSafeInteger(v.tabId)) return null;
  const n = v.accounts;
  return {
    tabId: v.tabId as number,
    field: field(v.field),
    accounts: typeof n === 'number' && n > 0 ? Math.floor(n) : 0,
    filled: v.filled === true,
    preselect: entryId(v.preselect),
  };
}
