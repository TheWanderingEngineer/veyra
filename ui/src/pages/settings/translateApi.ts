// Data layer of the Translation section of veyra://settings/ (lazily loaded with TranslationSection.svelte).
// Contract: docs/bridge/translate.md (TRN-002, TRN-003, TRN-009, TRN-010). Every reply and event is untrusted input
// and is validated here.
import { api } from './api';

export type SelMode = 'auto' | 'modifier' | 'button' | 'off';
export type Modifier = 'alt' | 'ctrl' | 'shift';
export type Engine = 'local' | 'ai';
export type Provider = 'anthropic' | 'openai';

export interface TranslateConfig {
  selection: { mode: SelMode; delayMs: number; modifier: Modifier; from: string; to: string; both: boolean; speak: boolean };
  page: { target: string; offer: boolean; always: string[]; never: string[]; neverSites: string[] };
  engines: {
    order: Engine[];
    ai: { enabled: boolean; provider: Provider; anthropicModel: string; openaiBase: string; openaiModel: string };
  };
}

export interface Language {
  code: string;
  name: string;
  native: string;
  rtl: boolean;
  /** Translated on this device (to or from English). */
  local: boolean;
}

export type ModelState = 'ready' | 'downloading' | 'verifying' | 'queued' | 'failed' | 'none';

export interface ModelPair {
  id: string;
  from: string;
  to: string;
  version: string;
  quality: string;
  bytes: number;
  received: number;
  state: ModelState;
  error: string;
}

export interface Models {
  available: boolean;
  engine: { state: ModelState; bytes: number; received: number; version: string };
  pairs: ModelPair[];
}

export interface TranslateSettings {
  config: TranslateConfig;
  languages: Language[];
  keys: Record<Provider, boolean>;
  aiReady: boolean;
  models: Models;
}

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max: number): string => (typeof v === 'string' ? v.slice(0, max) : '');
const bool = (v: unknown, fallback: boolean): boolean => (typeof v === 'boolean' ? v : fallback);
const num = (v: unknown): number => (typeof v === 'number' && Number.isFinite(v) && v >= 0 ? v : 0);
const code = (v: unknown): string => (typeof v === 'string' && /^[a-z]{2,3}$/.test(v) ? v : '');
const codes = (v: unknown): string[] => (Array.isArray(v) ? v.map(code).filter(Boolean).slice(0, 200) : []);
const oneOf = <T extends string>(v: unknown, list: readonly T[], fallback: T): T =>
  list.includes(v as T) ? (v as T) : fallback;
const STATES: readonly ModelState[] = ['ready', 'downloading', 'verifying', 'queued', 'failed', 'none'];

export function parseModels(v: unknown): Models {
  if (!isObj(v) || !Array.isArray(v.pairs)) throw new Error('malformed translation models');
  const e = isObj(v.engine) ? v.engine : {};
  const pairs: ModelPair[] = [];
  for (const p of v.pairs.slice(0, 64)) {
    if (!isObj(p) || !/^[a-z]{4,6}$/.test(String(p.id))) continue;
    pairs.push({
      id: String(p.id),
      from: code(p.from),
      to: code(p.to),
      version: str(p.version, 20),
      quality: str(p.quality, 120),
      bytes: num(p.bytes),
      received: num(p.received),
      state: oneOf(p.state, STATES, 'none'),
      error: str(p.error, 200),
    });
  }
  return {
    available: v.available === true,
    engine: { state: oneOf(e.state, STATES, 'none'), bytes: num(e.bytes), received: num(e.received), version: str(e.version, 20) },
    pairs,
  };
}

export function parseSettings(v: unknown): TranslateSettings {
  if (!isObj(v) || !isObj(v.config) || !Array.isArray(v.languages)) throw new Error('malformed translation settings');
  const c = v.config;
  const s = isObj(c.selection) ? c.selection : {};
  const p = isObj(c.page) ? c.page : {};
  const en = isObj(c.engines) ? c.engines : {};
  const ai = isObj(en.ai) ? en.ai : {};
  const order = (Array.isArray(en.order) ? en.order : []).filter((x): x is Engine => x === 'local' || x === 'ai');
  const languages: Language[] = [];
  for (const l of v.languages.slice(0, 100)) {
    if (!isObj(l) || !code(l.code)) continue;
    languages.push({ code: code(l.code), name: str(l.name, 40), native: str(l.native, 40), rtl: l.rtl === true, local: l.local === true });
  }
  const keys = isObj(v.keys) ? v.keys : {};
  return {
    config: {
      selection: {
        mode: oneOf(s.mode, ['auto', 'modifier', 'button', 'off'] as const, 'auto'),
        delayMs: Math.min(1500, num(s.delayMs)),
        modifier: oneOf(s.modifier, ['alt', 'ctrl', 'shift'] as const, 'alt'),
        from: code(s.from) || 'en',
        to: code(s.to) || 'ar',
        both: bool(s.both, true),
        speak: bool(s.speak, true),
      },
      page: {
        target: code(p.target) || 'ar',
        offer: bool(p.offer, true),
        always: codes(p.always),
        never: codes(p.never),
        neverSites: Array.isArray(p.neverSites) ? p.neverSites.map((x) => str(x, 253)).filter(Boolean).slice(0, 200) : [],
      },
      engines: {
        order: order.length ? order : ['local', 'ai'],
        ai: {
          enabled: ai.enabled === true,
          provider: oneOf(ai.provider, ['anthropic', 'openai'] as const, 'anthropic'),
          anthropicModel: str(ai.anthropicModel, 80),
          openaiBase: str(ai.openaiBase, 300),
          openaiModel: str(ai.openaiModel, 120),
        },
      },
    },
    languages,
    keys: { anthropic: keys.anthropic === true, openai: keys.openai === true },
    aiReady: v.aiReady === true,
    models: parseModels(v.models),
  };
}

/** A partial TranslateConfig: only the fields to change. */
export type ConfigPatch = {
  selection?: Partial<TranslateConfig['selection']>;
  page?: Partial<TranslateConfig['page']>;
  engines?: { order?: Engine[]; ai?: Partial<TranslateConfig['engines']['ai']> };
};

export interface AiTest {
  translation: string;
  meaning: string;
  ms: number;
  remote: boolean;
}

export const translateApi = {
  get: async () => parseSettings(await api.call('translate.getConfig')),
  set: async (patch: ConfigPatch) => parseSettings(await api.call('translate.setConfig', { patch })),
  download: async (id: string) => parseModels(await api.call('translate.downloadModel', { id })),
  remove: async (id: string) => parseModels(await api.call('translate.deleteModel', { id })),
  setKey: async (provider: Provider, key: string) => parseSettings(await api.call('translate.setKey', { provider, key })),
  clearKey: async (provider: Provider) => parseSettings(await api.call('translate.clearKey', { provider })),
  test: async (): Promise<AiTest> => {
    const r = await api.call('translate.testAi');
    if (!isObj(r)) throw new Error('malformed answer');
    return { translation: str(r.translation, 400), meaning: str(r.meaning, 200), ms: num(r.ms), remote: r.remote === true };
  },
};

/** "48 MB" */
export function megabytes(bytes: number): string {
  return `${Math.max(1, Math.round(bytes / (1024 * 1024)))} MB`;
}
