// Shared profile helpers (PRF-001..003, PRF-007) for the sidebar, veyra://settings and veyra://profiles.
// Contract: docs/bridge/profiles.md. Replies are untrusted input and are validated here. Colors: the bridge sends
// palette ids; src/styles/profiles.css maps each id to light/dark values.

import { isPictureUrl } from './picture';

/** The preset palette, in the order the color pickers show it. */
export const COLORS = ['indigo', 'blue', 'teal', 'green', 'amber', 'orange', 'red', 'pink', 'slate'] as const;
export type ColorId = (typeof COLORS)[number];

export const COLOR_NAMES: Record<ColorId, string> = {
  indigo: 'Indigo',
  blue: 'Blue',
  teal: 'Teal',
  green: 'Green',
  amber: 'Amber',
  orange: 'Orange',
  red: 'Red',
  pink: 'Pink',
  slate: 'Slate',
};

export const isColor = (v: unknown): v is ColorId => typeof v === 'string' && (COLORS as readonly string[]).includes(v);

/** A color id from the bridge; an unknown one (a newer palette) shows as indigo instead of failing. */
export const colorOf = (v: unknown): ColorId => (isColor(v) ? v : 'indigo');

export interface Profile {
  id: number;
  name: string;
  color: ColorId;
  /** "" (show the initials of `name`) or one emoji. */
  avatar: string;
  /** "" or the profile picture: a WebP, PNG or JPEG data URL (lib/picture.ts isPictureUrl). */
  picture: string;
  isDefault: boolean;
  /** The profile has at least one window. */
  open: boolean;
  createdAt: number;
  lastUsed: number;
}

export interface ProfileList {
  profiles: Profile[];
  /** The calling window's profile; 0 in the startup picker window. */
  currentId: number;
  pickerAtStartup: boolean;
}

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const isId = (v: unknown): v is number => typeof v === 'number' && Number.isSafeInteger(v) && v > 0;
const num = (v: unknown): number => (typeof v === 'number' && Number.isFinite(v) ? v : 0);

export function parseProfile(v: unknown): Profile | null {
  if (!isObj(v) || !isId(v.id) || typeof v.name !== 'string' || typeof v.color !== 'string') return null;
  return {
    id: v.id,
    name: v.name.slice(0, 120),
    color: colorOf(v.color),
    avatar: typeof v.avatar === 'string' && v.avatar.length <= 32 ? v.avatar : '',
    picture: isPictureUrl(v.picture) ? v.picture : '',
    isDefault: v.isDefault === true,
    open: v.open === true,
    createdAt: num(v.createdAt),
    lastUsed: num(v.lastUsed),
  };
}

/** A `profiles.list` reply. Malformed or duplicate items are skipped; a malformed reply throws. */
export function parseProfileList(reply: unknown): ProfileList {
  if (!isObj(reply) || !Array.isArray(reply.profiles)) throw new Error('malformed profiles.list reply');
  const seen = new Set<number>();
  const profiles: Profile[] = [];
  for (const raw of reply.profiles) {
    const p = parseProfile(raw);
    if (p && !seen.has(p.id)) {
      seen.add(p.id);
      profiles.push(p);
    }
  }
  return {
    profiles,
    currentId: typeof reply.currentId === 'number' && Number.isSafeInteger(reply.currentId) ? reply.currentId : 0,
    pickerAtStartup: reply.pickerAtStartup === true,
  };
}

/** A `profiles.create` / `profiles.update` reply. */
export function parseProfileReply(reply: unknown): Profile {
  const p = isObj(reply) ? parseProfile(reply.profile) : null;
  if (!p) throw new Error('malformed profile reply');
  return p;
}

/** Emoji offered by the avatar pickers. */
export const EMOJI = ['🙂', '😎', '🐱', '🐶', '🦊', '🐼', '🌿', '🌸', '⭐', '🔥', '💼', '🎮', '🎵', '📚', '🏠', '✈️'];

const bytes = (s: string) => new TextEncoder().encode(s).length;

/**
 * Client-side check of a custom avatar, mirroring the browser's validation (docs/bridge/profiles.md): "" or one
 * emoji, at most 32 bytes and 8 code points, no letters or digits except in a keycap sequence, no whitespace or
 * control characters. Returns an error message, or null when the value is acceptable.
 */
export function avatarError(value: string): string | null {
  if (value === '') return null;
  const points = [...value];
  if (bytes(value) > 32 || points.length > 8) return 'Use a single emoji.';
  if (/[\s\p{Cc}]/u.test(value)) return 'Use a single emoji, without spaces.';
  const keycap = value.includes('⃣');
  if (!keycap && /[A-Za-z0-9]/.test(value)) return 'Use an emoji, not letters or digits.';
  if (!/\p{Extended_Pictographic}|\p{Regional_Indicator}|⃣/u.test(value)) return 'Use an emoji.';
  const graphemes = [...new Intl.Segmenter(undefined, { granularity: 'grapheme' }).segment(value)].length;
  if (graphemes !== 1) return 'Use a single emoji.';
  return null;
}

/** The message of a failed profiles.* command, in words for the user. */
export function profileErrorText(e: unknown): string {
  const code = isObj(e) && typeof e.code === 'number' ? e.code : 0;
  if (code === 409 && /name/i.test(String((e as Error).message))) return 'A profile with this name already exists.';
  return e instanceof Error ? e.message : String(e);
}
