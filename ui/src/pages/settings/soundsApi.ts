// Data layer of the Sound effects section of veyra://settings/ (lazily loaded with SoundsSection.svelte). Contract:
// docs/bridge/sounds.md (SFX-001..SFX-006). Every reply and event is untrusted input and is validated here.
import { api } from './api';

export interface SoundEvent {
  id: string;
  name: string;
  hint: string;
  on: boolean;
  volume: number;
  defaultVolume: number;
}

export interface SoundPack {
  id: string;
  name: string;
  description: string;
}

export interface SoundSettings {
  enabled: boolean;
  pack: string;
  volume: number;
  private: boolean;
  quietWhenBusy: boolean;
  events: SoundEvent[];
  packs: SoundPack[];
  /** False where the platform has no sound output (Windows and macOS have one). */
  available: boolean;
  /** The last output error ("" if none). */
  error: string;
}

export interface SoundsPatch {
  enabled?: boolean;
  pack?: string;
  volume?: number;
  private?: boolean;
  quietWhenBusy?: boolean;
  events?: Record<string, { on?: boolean; volume?: number }>;
}

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max: number): string => (typeof v === 'string' ? v.slice(0, max) : '');
const id = (v: unknown): string | null => (typeof v === 'string' && /^[a-zA-Z]{1,32}$/.test(v) ? v : null);
const volume = (v: unknown, fallback: number): number =>
  typeof v === 'number' && Number.isInteger(v) && v >= 0 && v <= 100 ? v : fallback;

export function parseSounds(v: unknown): SoundSettings {
  if (!isObj(v) || typeof v.enabled !== 'boolean' || !Array.isArray(v.events) || !Array.isArray(v.packs)) {
    throw new Error('malformed sound settings');
  }
  const events: SoundEvent[] = [];
  for (const e of v.events.slice(0, 32)) {
    const eid = isObj(e) ? id(e.id) : null;
    if (!eid || !isObj(e)) continue;
    const def = volume(e.defaultVolume, 70);
    events.push({
      id: eid,
      name: str(e.name, 80) || eid,
      hint: str(e.hint, 200),
      on: e.on !== false,
      volume: volume(e.volume, def),
      defaultVolume: def,
    });
  }
  const packs: SoundPack[] = [];
  for (const p of v.packs.slice(0, 16)) {
    const pid = isObj(p) ? id(p.id) : null;
    if (pid && isObj(p)) packs.push({ id: pid, name: str(p.name, 40) || pid, description: str(p.description, 200) });
  }
  const pack = id(v.pack) ?? packs[0]?.id ?? '';
  return {
    enabled: v.enabled,
    pack: packs.some((p) => p.id === pack) ? pack : (packs[0]?.id ?? ''),
    volume: volume(v.volume, 70),
    private: v.private === true,
    quietWhenBusy: v.quietWhenBusy !== false,
    events,
    packs,
    available: v.available !== false,
    error: str(v.error, 200),
  };
}

export interface PreviewResult {
  played: boolean;
  reason: string;
}

export const sounds = {
  get: async () => parseSounds(await api.call('sounds.getSettings')),
  set: async (patch: SoundsPatch) => parseSounds(await api.call('sounds.setSettings', patch as Record<string, unknown>)),
  reset: async () => parseSounds(await api.call('sounds.reset')),
  preview: async (event: string, pack?: string): Promise<PreviewResult> => {
    const r = await api.call('sounds.preview', pack ? { event, pack } : { event });
    return { played: isObj(r) && r.played === true, reason: isObj(r) ? str(r.reason, 32) : '' };
  },
};
