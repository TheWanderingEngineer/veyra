// Data layer of the ambient sounds UI (AMB-002, AMB-004, AMB-007): the mini-player (AmbientPopover.svelte) and the
// settings section (pages/settings/AmbientSection.svelte). Contract: docs/bridge/ambient.md. Every reply and event
// is untrusted input and is validated here. No imports: unit tested with node (ui/tests/ambient.test.mjs).

export interface Layer {
  sound: string;
  volume: number; // 0..1 slider position.
}
/** One YouTube source of a mix (docs/bridge/ambient.md, "YouTube sources"). */
export interface YtLayer {
  source: string; // The saved source's id.
  volume: number; // 0..1 slider position.
  muted: boolean;
  solo: boolean;
}
export interface Mix {
  master: number;
  layers: Layer[];
  yt: YtLayer[];
}
export type YtLoop = 'off' | 'all' | 'section';
export interface YtOptions {
  loop: YtLoop;
  start: number; // Seconds.
  a: number;
  b: number; // 0: the end of the video.
  speed: number;
  fadeInMs: number;
  fadeOutMs: number;
  fadeLoop: boolean;
}
/** A saved YouTube source. */
export interface YtSource {
  id: string;
  videoId: string;
  name: string;
  title: string;
  duration: number; // Seconds; 0: unknown or live.
  thumb: string; // A data: URL or ''.
  url: string; // The video's page on youtube.com.
  options: YtOptions;
}
export type YtStatusName = 'idle' | 'loading' | 'playing' | 'buffering' | 'paused' | 'ended' | 'error';
/** What the player of one YouTube layer does right now. */
export interface YtStatus {
  source: string;
  status: YtStatusName;
  error: string; // '' or a short code ("embed-disabled", "offline", ...).
  message: string; // The sentence for the user.
  position: number; // Seconds at |at|.
  duration: number;
  speed: number;
  at: number; // Wall-clock ms of |position|.
}
export interface Sound {
  id: string;
  name: string;
  group: string;
}
export interface NamedMix {
  id: string; // Preset id ("focus") or saved mix id ("12").
  name: string;
  mix: Mix;
}
export interface Library {
  sounds: Sound[];
  presets: NamedMix[];
  mixes: NamedMix[];
  youtube: YtSource[];
}
export type PausedBy = '' | 'user' | 'ducking' | 'timer' | 'error';
export interface AmbientState {
  playing: boolean;
  pausedBy: PausedBy;
  mix: Mix;
  youtube: YtStatus[]; // One per YouTube layer of the mix.
  source: string; // "preset:<id>", "mix:<id>", "custom" or "".
  name: string;
  ducked: boolean;
  otherAudio: boolean;
  timer: { endsAt: number; minutes: number } | null;
  error: string;
  showButton: boolean;
}
export type DuckMode = 'duck' | 'pause' | 'ignore';
export interface AmbientSettings {
  showButton: boolean;
  defaultMix: string;
  startOnLaunch: boolean;
  duckMode: DuckMode;
  duckLevel: number; // Percent 0..80.
  fadeInMs: number;
  fadeOutMs: number;
  timerFadeSec: number;
}

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max = 200): string => (typeof v === 'string' && v.length <= max ? v : '');
const unit = (v: unknown): number => (typeof v === 'number' && Number.isFinite(v) ? Math.min(1, Math.max(0, v)) : 0);
const int = (v: unknown, lo: number, hi: number, fallback: number): number =>
  typeof v === 'number' && Number.isInteger(v) && v >= lo && v <= hi ? v : fallback;

const num = (v: unknown, lo: number, hi: number, fallback: number): number =>
  typeof v === 'number' && Number.isFinite(v) ? Math.min(hi, Math.max(lo, v)) : fallback;
/** A positive integer id as a string, or ''. */
const idOf = (v: unknown): string => (typeof v === 'number' && Number.isInteger(v) && v > 0 ? String(v) : '');

const LOOPS: readonly YtLoop[] = ['off', 'all', 'section'];
const MAX_SECONDS = 48 * 3600;

export function parseYtOptions(v: unknown): YtOptions {
  const o = isObj(v) ? v : {};
  return {
    loop: LOOPS.includes(o.loop as YtLoop) ? (o.loop as YtLoop) : 'all',
    start: num(o.start, 0, MAX_SECONDS, 0),
    a: num(o.a, 0, MAX_SECONDS, 0),
    b: num(o.b, 0, MAX_SECONDS, 0),
    speed: num(o.speed, 0.25, 2, 1),
    fadeInMs: int(o.fadeInMs, 0, 10000, 1500),
    fadeOutMs: int(o.fadeOutMs, 0, 10000, 1500),
    fadeLoop: o.fadeLoop !== false,
  };
}

/** Only an image data: URL is ever shown as a thumbnail (the page's CSP allows nothing else anyway). */
const thumbOf = (v: unknown): string => {
  const t = str(v, 64 * 1024);
  return /^data:image\/(jpeg|png|webp);base64,[A-Za-z0-9+/=]+$/.test(t) ? t : '';
};

export function parseYtSource(v: unknown): YtSource | null {
  if (!isObj(v)) return null;
  const id = idOf(v.id);
  const videoId = str(v.videoId, 11);
  if (!id || !/^[A-Za-z0-9_-]{11}$/.test(videoId)) return null;
  const title = str(v.title, 300);
  return {
    id,
    videoId,
    name: str(v.name, 120) || title || 'YouTube video',
    title,
    duration: num(v.duration, 0, 1e7, 0),
    thumb: thumbOf(v.thumb),
    // Built here, never taken from the reply: the only link the UI opens for a source.
    url: `https://www.youtube.com/watch?v=${videoId}`,
    options: parseYtOptions(v.options),
  };
}

const YT_STATUS: readonly YtStatusName[] = ['idle', 'loading', 'playing', 'buffering', 'paused', 'ended', 'error'];

function parseYtStatus(v: unknown): YtStatus | null {
  if (!isObj(v)) return null;
  const source = idOf(v.source);
  if (!source) return null;
  return {
    source,
    status: YT_STATUS.includes(v.status as YtStatusName) ? (v.status as YtStatusName) : 'idle',
    error: str(v.error, 32),
    message: str(v.message, 200),
    position: num(v.position, 0, 1e7, 0),
    duration: num(v.duration, 0, 1e7, 0),
    speed: num(v.speed, 0.25, 2, 1),
    at: num(v.at, 0, Number.MAX_SAFE_INTEGER, 0),
  };
}

export function parseMix(v: unknown): Mix {
  if (!isObj(v)) return { master: 0.8, layers: [], yt: [] };
  const yt: YtLayer[] = [];
  if (Array.isArray(v.yt)) {
    for (const l of v.yt.slice(0, 8)) {
      if (!isObj(l)) continue;
      const source = idOf(l.source);
      if (source && !yt.some((x) => x.source === source)) {
        yt.push({ source, volume: unit(l.volume), muted: l.muted === true, solo: l.solo === true });
      }
    }
  }
  const layers: Layer[] = [];
  if (Array.isArray(v.layers)) {
    for (const l of v.layers.slice(0, 16)) {
      if (!isObj(l)) continue;
      const sound = str(l.sound, 32);
      if (sound && !layers.some((x) => x.sound === sound)) layers.push({ sound, volume: unit(l.volume) });
    }
  }
  return { master: unit(v.master), layers, yt };
}

const PAUSED: readonly PausedBy[] = ['', 'user', 'ducking', 'timer', 'error'];

export function parseState(v: unknown): AmbientState {
  const o = isObj(v) ? v : {};
  const t = isObj(o.timer) ? o.timer : null;
  return {
    playing: o.playing === true,
    pausedBy: PAUSED.includes(o.pausedBy as PausedBy) ? (o.pausedBy as PausedBy) : '',
    mix: parseMix(o.mix),
    youtube: (Array.isArray(o.youtube) ? o.youtube.slice(0, 8) : [])
      .map(parseYtStatus)
      .filter((y): y is YtStatus => y !== null),
    source: str(o.source, 64),
    name: str(o.name, 120),
    ducked: o.ducked === true,
    otherAudio: o.otherAudio === true,
    timer:
      t && typeof t.endsAt === 'number' && Number.isFinite(t.endsAt)
        ? { endsAt: t.endsAt, minutes: int(t.minutes, 0, 720, 0) }
        : null,
    error: str(o.error, 300),
    showButton: o.showButton !== false,
  };
}

function parseNamed(v: unknown, idKind: 'string' | 'number'): NamedMix | null {
  if (!isObj(v)) return null;
  const id = idKind === 'number' ? (typeof v.id === 'number' && Number.isInteger(v.id) && v.id > 0 ? String(v.id) : '') : str(v.id, 64);
  const name = str(v.name, 120);
  if (!id || !name) return null;
  return { id, name, mix: parseMix(v.mix) };
}

export function parseLibrary(v: unknown): Library {
  const o = isObj(v) ? v : {};
  const list = (x: unknown) => (Array.isArray(x) ? x.slice(0, 64) : []);
  const sounds: Sound[] = [];
  for (const s of list(o.sounds)) {
    if (!isObj(s)) continue;
    const id = str(s.id, 32);
    if (id) sounds.push({ id, name: str(s.name, 60) || id, group: str(s.group, 20) });
  }
  return {
    sounds,
    presets: list(o.presets).map((p) => parseNamed(p, 'string')).filter((p): p is NamedMix => p !== null),
    mixes: list(o.mixes).map((p) => parseNamed(p, 'number')).filter((p): p is NamedMix => p !== null),
    youtube: list(o.youtube).map(parseYtSource).filter((p): p is YtSource => p !== null),
  };
}

const DUCK: readonly DuckMode[] = ['duck', 'pause', 'ignore'];

export function parseSettings(v: unknown): AmbientSettings {
  if (!isObj(v)) throw new Error('malformed ambient settings');
  return {
    showButton: v.showButton !== false,
    defaultMix: str(v.defaultMix, 32) || 'focus',
    startOnLaunch: v.startOnLaunch === true,
    duckMode: DUCK.includes(v.duckMode as DuckMode) ? (v.duckMode as DuckMode) : 'duck',
    duckLevel: int(v.duckLevel, 0, 80, 20),
    fadeInMs: int(v.fadeInMs, 0, 10000, 2000),
    fadeOutMs: int(v.fadeOutMs, 0, 10000, 1500),
    timerFadeSec: int(v.timerFadeSec, 5, 300, 30),
  };
}

/** Minutes left on the sleep timer (rounded up), 0 if none or over. */
export function minutesLeft(timer: AmbientState['timer'], now: number): number {
  if (!timer) return 0;
  // A fresh 30 min timer reads "30 min", not 31 (the reply takes a moment).
  return Math.max(0, Math.ceil((timer.endsAt - now - 1000) / 60000));
}

/** "45 min", "1 h", "1 h 30 min". */
export function formatMinutes(m: number): string {
  if (m < 60) return `${m} min`;
  const h = Math.floor(m / 60);
  const rest = m % 60;
  return rest ? `${h} h ${rest} min` : `${h} h`;
}

/** One line under the mix name in the mini-player. */
export function statusText(s: AmbientState, now: number): string {
  if (s.error) return s.error;
  if (s.playing) {
    if (s.ducked) return 'Lowered while a tab plays sound';
    const left = minutesLeft(s.timer, now);
    return left ? `Stops in ${formatMinutes(left)}` : 'Playing';
  }
  if (s.pausedBy === 'ducking') return 'Paused while a tab plays sound';
  if (s.pausedBy === 'timer') return 'Stopped by the sleep timer';
  return 'Paused';
}

/** The mix's title: its preset or saved name, else "Custom mix". */
export function mixTitle(s: AmbientState): string {
  if (s.name) return s.name;
  return s.mix.layers.length || s.mix.yt.length ? 'Custom mix' : 'Choose sounds';
}

/** Short tile labels (the full names are the tiles' accessible names). */
export const SHORT: Record<string, string> = {
  rain: 'Rain',
  storm: 'Storm',
  wind: 'Wind',
  waves: 'Waves',
  stream: 'Stream',
  crickets: 'Crickets',
  fire: 'Fire',
  fan: 'Fan',
  white: 'White',
  pink: 'Pink',
  brown: 'Brown',
};

/** 24x24 stroke icons of the sounds (Icon.svelte's style). */
export const SOUND_ICONS: Record<string, readonly string[]> = {
  rain: ['M7.5 15.5a4 4 0 0 1-.4-8 5.5 5.5 0 0 1 10.6 1.4 3.4 3.4 0 0 1-.7 6.6', 'M8.5 18.5l-1 2', 'M12.5 18.5l-1 2', 'M16.5 18.5l-1 2'],
  storm: ['M7.5 15.5a4 4 0 0 1-.4-8 5.5 5.5 0 0 1 10.6 1.4 3.4 3.4 0 0 1-.7 6.6', 'M12.5 13.5l-2 3.5h3l-2 3.5'],
  wind: ['M3 8.5h10.5a2.5 2.5 0 1 0-2.5-2.5', 'M3 12.5h15a2.5 2.5 0 1 1-2.5 2.5', 'M3 16.5h6'],
  waves: ['M2.5 8q2.4-2.4 4.75 0t4.75 0 4.75 0 4.75 0', 'M2.5 13q2.4-2.4 4.75 0t4.75 0 4.75 0 4.75 0', 'M2.5 18q2.4-2.4 4.75 0t4.75 0 4.75 0 4.75 0'],
  stream: ['M12 3.5c3.2 4.1 5.5 7.2 5.5 10.2a5.5 5.5 0 0 1-11 0c0-3 2.3-6.1 5.5-10.2z', 'M9.6 14.2a2.4 2.4 0 0 0 2.4 2.4'],
  crickets: ['M19.5 14.6A7.8 7.8 0 1 1 9.4 4.5a6.2 6.2 0 0 0 10.1 10.1z', 'M17 3.5v3', 'M15.5 5h3'],
  fire: ['M12 21a6 6 0 0 0 6-6c0-3.6-2.6-5.8-3.6-9.5-1.9 1.6-2.9 3.6-2.9 5.6-.9-.7-1.4-1.7-1.5-2.8C7.6 10 6 12.3 6 15a6 6 0 0 0 6 6z'],
  fan: ['M12 3.5a8.5 8.5 0 1 0 0 17a8.5 8.5 0 1 0 0-17z', 'M12 12V7', 'M12 12l4.3 2.5', 'M12 12l-4.3 2.5'],
  white: ['M3 12h2.5l1.5-5 2 10 2-12 2 14 2-10 2 7 1.5-4H21'],
  pink: ['M3 12c1.5-4 3-4 4.5 0s3 4 4.5 0 3-4 4.5 0 3 4 4.5 0'],
  brown: ['M3 13c3-6 6-6 9 0s6 6 9 0'],
};

/** Calls |fn| at most every |ms|, always with the latest arguments (trailing). */
export function throttle<A extends unknown[]>(fn: (...args: A) => void, ms: number): (...args: A) => void {
  let last = 0;
  let timer: ReturnType<typeof setTimeout> | undefined;
  let pending: A | null = null;
  return (...args: A) => {
    pending = args;
    const wait = last + ms - Date.now();
    if (wait <= 0 && !timer) {
      last = Date.now();
      const a = pending;
      pending = null;
      fn(...a);
      return;
    }
    if (!timer) {
      timer = setTimeout(() => {
        timer = undefined;
        last = Date.now();
        if (pending) {
          const a = pending;
          pending = null;
          fn(...a);
        }
      }, Math.max(0, wait));
    }
  };
}
