// Data layer of the Passwords section of veyra://settings/ (lazily loaded with PasswordsSection.svelte). Contract:
// docs/bridge/passwords.md. The parsers and list helpers are ./passwordsModel.ts (pure, tests/passwords.test.mjs);
// every reply is validated there. Commands that ask the OS to confirm the user (reveal, copy password, update,
// export) may fail with 401 (the prompt was cancelled) or 409 (one is already showing): see `reauthMessage`.
import { api } from './api';
import {
  codeOf,
  parseCleared,
  parseCopy,
  parseEntryReply,
  parseExport,
  parseGenerated,
  parseImport,
  parseList,
  parseNever,
  parseRevealed,
  parseStatus,
  type GraceMinutes,
  type Reauth,
} from './passwordsModel';

export * from './passwordsModel';

export type SettingsPatch = {
  offerToSave?: boolean;
  generatorLength?: number;
  generatorSymbols?: boolean;
  reauthGraceMinutes?: GraceMinutes;
};

export const passwords = {
  status: async () => parseStatus(await api.call('passwords.status')),
  setSettings: async (patch: SettingsPatch) =>
    parseStatus(await api.call('passwords.setSettings', patch)),
  list: async () => parseList(await api.call('passwords.list')),
  reveal: async (id: string) => parseRevealed(await api.call('passwords.reveal', { id }), id),
  /** Milliseconds until the browser clears the clipboard. */
  copy: async (id: string, field: 'username' | 'password') => parseCopy(await api.call('passwords.copy', { id, field })),
  add: async (a: { url: string; username: string; password: string; notes?: string }) =>
    parseEntryReply(await api.call('passwords.add', a)),
  /** A new username gives the entry a new id (the reply). */
  update: async (id: string, patch: { username?: string; password?: string; notes?: string }) =>
    parseEntryReply(await api.call('passwords.update', { id, ...patch })),
  remove: (id: string) => api.call('passwords.delete', { id }),
  undoDelete: async (id: string) => parseEntryReply(await api.call('passwords.undoDelete', { id })),
  never: async () => parseNever(await api.call('passwords.listNever')),
  removeNever: async (origin: string) => parseNever(await api.call('passwords.removeNever', { origin })),
  /** Null when the user closed the file dialog. */
  import: async () => parseImport(await api.call('passwords.import')),
  /** The number of exported passwords; null when the user cancelled. */
  export: async () => parseExport(await api.call('passwords.export')),
  generate: async (opts: { length?: number; symbols?: boolean } = {}) =>
    parseGenerated(await api.call('passwords.generate', opts)),
  copyGenerated: async (password: string) => parseCopy(await api.call('passwords.copyGenerated', { password })),
  clearAll: async () => parseCleared(await api.call('passwords.clearAll')),
};

const message = (e: unknown) => (e instanceof Error ? e.message : String(e));

/**
 * A calm line for a failed command that needed the OS confirmation: the user closed the prompt (401) or one is
 * already open (409). Null for other failures (show those as errors).
 */
export function reauthMessage(e: unknown, reauth: Reauth): string | null {
  const who = reauth === 'mac' ? 'macOS' : reauth === 'windows' ? 'Windows' : 'Your computer';
  switch (codeOf(e)) {
    case 401:
      return `${who} did not confirm it is you, so nothing was shown or changed. Try again when you are ready.`;
    case 409:
      return `${who} is already asking you to confirm it is you. Finish or close that prompt first.`;
    default:
      return null;
  }
}

/** A failure as one line for a toast or a hint. */
export function failure(what: string, e: unknown): string {
  switch (codeOf(e)) {
    case 403:
      return `${what}: saved passwords are not available in a private window.`;
    case 404:
      return `${what}: the password manager is not available.`;
    default:
      return `${what}: ${message(e)}`;
  }
}
