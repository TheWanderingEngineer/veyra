// Development stand-in for the profiles.* commands (docs/bridge/profiles.md), shared by the sidebar mock
// (lib/mock.ts) and the dev mocks of veyra://settings and veyra://profiles. Only loaded outside CEF
// (`npm run dev`), always from lazy chunks. Imitates the browser's validation closely enough to exercise the UI.
import { avatarError, COLORS, isColor, type Profile } from './profiles';
import { isPictureUrl } from './picture';

const now = Date.now();
const profiles: Profile[] = [
  { id: 1, name: 'Personal', color: 'indigo', avatar: '', picture: '', isDefault: true, open: true, createdAt: now - 9e9, lastUsed: now },
  { id: 2, name: 'Work', color: 'teal', avatar: '💼', picture: '', isDefault: false, open: false, createdAt: now - 5e9, lastUsed: now - 4e7 },
  { id: 3, name: 'Side Project', color: 'amber', avatar: '', picture: '', isDefault: false, open: false, createdAt: now - 1e9, lastUsed: now - 9e8 },
];
let nextId = 4;
let pickerAtStartup = false;
// macOS only in the real app (profiles.getKeepRunning); the mock shows the row everywhere.
let keepRunning = false;
const listeners = new Set<() => void>();

/** Called after every change of the mock list (the sidebar mock then emits profiles.changed and a state). */
export function onMockProfilesChanged(listener: () => void): void {
  listeners.add(listener);
}

/** The mock list, for the sidebar mock's state snapshot. */
export const mockProfiles = (): readonly Profile[] => profiles;

const fail = (code: number, message: string) => Object.assign(new Error(`${message} (${code})`), { code });

function find(id: unknown): Profile {
  const p = profiles.find((x) => x.id === id);
  if (!p) throw fail(404, 'unknown profile');
  return p;
}

function checkName(name: unknown, self?: Profile): string {
  if (typeof name !== 'string' || !name.trim() || name.trim().length > 40) throw fail(400, 'name must be 1 to 40 characters');
  const n = name.trim();
  if (profiles.some((p) => p !== self && p.name.toLowerCase() === n.toLowerCase())) throw fail(409, 'a profile with this name exists');
  return n;
}

function apply(p: Profile, args: Record<string, unknown>): void {
  if (args.color !== undefined && !isColor(args.color)) throw fail(400, 'unknown color');
  if (args.avatar !== undefined && (typeof args.avatar !== 'string' || avatarError(args.avatar))) throw fail(400, 'avatar must be "" or one emoji');
  if (args.name !== undefined) p.name = checkName(args.name, p);
  if (args.color !== undefined) p.color = args.color as Profile['color'];
  if (args.avatar !== undefined) p.avatar = args.avatar as string;
}

/** Answers one profiles.* command; |currentId| is the calling window's profile (0: the picker). */
export function profilesMock(cmd: string, args: Record<string, unknown>, currentId = 1): unknown {
  let reply: unknown = { ok: true };
  switch (cmd) {
    case 'profiles.list':
      return { profiles: profiles.map((p) => ({ ...p })), currentId, pickerAtStartup };
    case 'profiles.create': {
      let n = profiles.length + 1;
      while (profiles.some((p) => p.name === `Profile ${n}`)) n++;
      const used = new Set(profiles.map((p) => p.color));
      const p: Profile = {
        id: nextId,
        name: args.name === undefined ? `Profile ${n}` : checkName(args.name),
        color: COLORS.find((c) => !used.has(c)) ?? 'indigo',
        avatar: '',
        picture: '',
        isDefault: false,
        open: args.open === true,
        createdAt: Date.now(),
        lastUsed: Date.now(),
      };
      apply(p, { color: args.color, avatar: args.avatar });
      nextId++;
      profiles.push(p);
      if (p.open) console.info(`[dev mock] a window of "${p.name}" would open`);
      reply = { profile: { ...p } };
      break;
    }
    case 'profiles.update': {
      const p = find(args.id);
      apply(p, args);
      reply = { profile: { ...p } };
      break;
    }
    case 'profiles.setPicture': {
      const p = find(args.id);
      if (args.picture !== '' && !isPictureUrl(args.picture)) throw fail(400, 'picture: expected "" or a WebP, PNG or JPEG data URL of at most 40 KiB');
      p.picture = args.picture as string;
      reply = { profile: { ...p } };
      break;
    }
    case 'profiles.delete': {
      const p = find(args.id);
      if (p.isDefault) throw fail(409, 'the default profile cannot be deleted');
      profiles.splice(profiles.indexOf(p), 1);
      console.info(`[dev mock] "${p.name}" deleted: its windows close and its data is removed`);
      break;
    }
    case 'profiles.open': {
      const p = find(args.id);
      console.info(`[dev mock] profiles.open: a window of "${p.name}" would open or get focus`);
      p.open = true;
      p.lastUsed = Date.now();
      break;
    }
    case 'profiles.reorder': {
      const ids = args.ids;
      if (!Array.isArray(ids) || ids.length !== profiles.length || new Set(ids).size !== ids.length) throw fail(400, 'ids must list every profile once');
      const sorted = ids.map(find);
      profiles.splice(0, profiles.length, ...sorted);
      break;
    }
    case 'profiles.getKeepRunning':
      reply = { supported: true, enabled: keepRunning };
      break;
    case 'profiles.setKeepRunning':
      if (typeof args.enabled !== 'boolean') throw fail(400, 'enabled must be a boolean');
      keepRunning = args.enabled;
      break;
    case 'profiles.setPickerAtStartup':
      if (typeof args.enabled !== 'boolean') throw fail(400, 'enabled must be a boolean');
      pickerAtStartup = args.enabled;
      break;
    default:
      throw fail(404, `dev mock: unknown command ${cmd}`);
  }
  for (const listener of listeners) listener();
  return reply;
}
