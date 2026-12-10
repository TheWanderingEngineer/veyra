// The Pomodoro page's logic (WRK-006), pure and tested by tests/pomodoro.test.mjs: the document's data (settings,
// the running timer, today's sessions), the timer's moves (start, pause, skip, reset, the end of a phase), the
// time left computed from wall-clock timestamps (never from counting ticks, so a hidden or throttled tab and a
// restart lose nothing), the title, and the day strip of the timeline.

export type Phase = 'focus' | 'short' | 'long';
export type RunState = 'idle' | 'running' | 'paused';
export type Mood = 'ember' | 'forest' | 'ocean' | 'dusk' | 'sand';
export type SoundId = 'bell' | 'chime' | 'bowl' | 'wood' | 'soft' | 'digital' | 'custom' | 'none';
export type Ambience = 'off' | 'rain' | 'brown' | 'waves';
export type SoundSlot = 'start' | 'break' | 'end';

export const PHASES: readonly Phase[] = ['focus', 'short', 'long'];
export const PHASE_LABEL: Record<Phase, string> = { focus: 'Focus', short: 'Short break', long: 'Long break' };
export const MOODS: readonly Mood[] = ['ember', 'forest', 'ocean', 'dusk', 'sand'];
export const MOOD_LABEL: Record<Mood, string> = { ember: 'Ember', forest: 'Forest', ocean: 'Ocean', dusk: 'Dusk', sand: 'Sand' };
export const SOUNDS: readonly SoundId[] = ['bell', 'chime', 'bowl', 'wood', 'soft', 'digital', 'custom', 'none'];
export const SOUND_LABEL: Record<SoundId, string> = {
  bell: 'Bell',
  chime: 'Chime',
  bowl: 'Singing bowl',
  wood: 'Wood block',
  soft: 'Soft rise',
  digital: 'Digital',
  custom: 'Your sound',
  none: 'None',
};
export const AMBIENCES: readonly Ambience[] = ['off', 'rain', 'brown', 'waves'];
export const AMBIENCE_LABEL: Record<Ambience, string> = { off: 'Off', rain: 'Rain', brown: 'Brown noise', waves: 'Waves' };

/** Lengths in minutes. */
export interface Settings {
  focus: number;
  short: number;
  long: number;
  /** A long break after every N focus sessions. */
  every: number;
  autoBreak: boolean;
  autoFocus: boolean;
  mood: Mood;
  /** 0..1 */
  volume: number;
  sounds: Record<SoundSlot, SoundId>;
  tick: boolean;
  ambience: Ambience;
}

export interface Run {
  phase: Phase;
  state: RunState;
  /** When this phase was first started (0 while idle). */
  startMs: number;
  /** running: when it ends. */
  endMs: number;
  /** paused: the time left. */
  leftMs: number;
  /** Focus sessions done since the last long break. */
  cycle: number;
  task: string;
}

/** One session of the day strip: a phase from its first start to its end, |ms| of it running. */
export interface Session {
  kind: Phase;
  start: number;
  end: number;
  ms: number;
  /** It ran to the end (not skipped or reset). */
  full: boolean;
  task?: string;
}

/** A sound file of the owner's (base64 in the document, at most MAX_SOUND_BYTES). */
export interface CustomSound {
  name: string;
  type: string;
  b64: string;
}

export interface PomoData {
  v: 1;
  settings: Settings;
  run: Run;
  log: Session[];
  custom: CustomSound | null;
}

export const MAX_SOUND_BYTES = 2 * 1024 * 1024;
export const MAX_TASK = 120;
/** Sessions shorter than this are not kept when skipped or reset. */
export const MIN_SESSION_MS = 60_000;
const LOG_DAYS = 14;
const LOG_MAX = 400;
const DAY = 86_400_000;

export const LIMITS: Record<'focus' | 'short' | 'long' | 'every', readonly [number, number]> = {
  focus: [1, 180],
  short: [1, 60],
  long: [1, 90],
  every: [2, 12],
};

export const defaultSettings = (): Settings => ({
  focus: 25,
  short: 5,
  long: 15,
  every: 4,
  autoBreak: true,
  autoFocus: false,
  mood: 'ember',
  volume: 0.7,
  sounds: { start: 'soft', break: 'bell', end: 'chime' },
  tick: false,
  ambience: 'off',
});

export const idleRun = (phase: Phase = 'focus', cycle = 0, task = ''): Run => ({ phase, state: 'idle', startMs: 0, endMs: 0, leftMs: 0, cycle, task });

export const defaultData = (): PomoData => ({ v: 1, settings: defaultSettings(), run: idleRun(), log: [], custom: null });

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const num = (v: unknown, fallback: number) => (typeof v === 'number' && Number.isFinite(v) ? v : fallback);
const clamp = (v: number, [lo, hi]: readonly [number, number]) => Math.min(hi, Math.max(lo, Math.round(v)));
const pick = <T extends string>(v: unknown, list: readonly T[], fallback: T): T => (list.includes(v as T) ? (v as T) : fallback);
export const cleanTask = (s: unknown) => (typeof s === 'string' ? s.replace(/[\u0000-\u001f\u007f]/g, ' ').slice(0, MAX_TASK) : '');

/** The document's data, checked and filled with defaults (anything else is dropped). */
export function parseData(raw: unknown): PomoData {
  const d = defaultData();
  if (!isObj(raw)) return d;
  const s = isObj(raw.settings) ? raw.settings : {};
  const sounds = isObj(s.sounds) ? s.sounds : {};
  const def = d.settings;
  const settings: Settings = {
    focus: clamp(num(s.focus, def.focus), LIMITS.focus),
    short: clamp(num(s.short, def.short), LIMITS.short),
    long: clamp(num(s.long, def.long), LIMITS.long),
    every: clamp(num(s.every, def.every), LIMITS.every),
    autoBreak: typeof s.autoBreak === 'boolean' ? s.autoBreak : def.autoBreak,
    autoFocus: typeof s.autoFocus === 'boolean' ? s.autoFocus : def.autoFocus,
    mood: pick(s.mood, MOODS, def.mood),
    volume: Math.min(1, Math.max(0, num(s.volume, def.volume))),
    sounds: {
      start: pick(sounds.start, SOUNDS, def.sounds.start),
      break: pick(sounds.break, SOUNDS, def.sounds.break),
      end: pick(sounds.end, SOUNDS, def.sounds.end),
    },
    tick: s.tick === true,
    ambience: pick(s.ambience, AMBIENCES, def.ambience),
  };
  const r = isObj(raw.run) ? raw.run : {};
  const phase = pick(r.phase, PHASES, 'focus');
  const state = pick(r.state, ['idle', 'running', 'paused'] as const, 'idle');
  const len = phaseMs(settings, phase);
  let run: Run = {
    phase,
    state,
    startMs: Math.max(0, num(r.startMs, 0)),
    endMs: Math.max(0, num(r.endMs, 0)),
    leftMs: Math.min(len, Math.max(0, num(r.leftMs, 0))),
    cycle: clamp(num(r.cycle, 0), [0, 99]),
    task: cleanTask(r.task),
  };
  if ((state === 'running' && !run.endMs) || (state === 'paused' && !run.leftMs)) run = idleRun(phase, run.cycle, run.task);
  const log = Array.isArray(raw.log)
    ? raw.log.flatMap((x): Session[] => {
        if (!isObj(x) || !PHASES.includes(x.kind as Phase)) return [];
        const start = num(x.start, NaN);
        const end = num(x.end, NaN);
        if (!(start > 0) || !(end >= start)) return [];
        const task = cleanTask(x.task);
        return [{ kind: x.kind as Phase, start, end, ms: Math.min(end - start, Math.max(0, num(x.ms, end - start))), full: x.full === true, ...(task ? { task } : {}) }];
      })
    : [];
  const c = raw.custom;
  const custom =
    isObj(c) && typeof c.b64 === 'string' && c.b64.length > 0 && c.b64.length <= Math.ceil((MAX_SOUND_BYTES * 4) / 3) + 4 && /^[A-Za-z0-9+/]+=*$/.test(c.b64)
      ? { name: typeof c.name === 'string' ? c.name.slice(0, 80) : 'Sound', type: typeof c.type === 'string' ? c.type.slice(0, 60) : '', b64: c.b64 }
      : null;
  if (!custom) {
    for (const slot of ['start', 'break', 'end'] as const) if (settings.sounds[slot] === 'custom') settings.sounds[slot] = def.sounds[slot];
  }
  return { v: 1, settings, run, log, custom };
}

export const phaseMs = (s: Settings, phase: Phase) => s[phase] * 60_000;

/** The time left of the current phase at |now|. */
export function remaining(d: PomoData, now: number): number {
  const r = d.run;
  if (r.state === 'running') return Math.max(0, r.endMs - now);
  if (r.state === 'paused') return r.leftMs;
  return phaseMs(d.settings, r.phase);
}

/** 0..1 of the current phase done. */
export function progress(d: PomoData, now: number): number {
  const total = phaseMs(d.settings, d.run.phase);
  return total > 0 ? Math.min(1, Math.max(0, 1 - remaining(d, now) / total)) : 0;
}

/** "4:05", "25:00", "1:30:00" (seconds rounded up: the last second shows "0:01", the end "0:00"). */
export function fmt(ms: number): string {
  const total = Math.max(0, Math.ceil(ms / 1000));
  const h = Math.floor(total / 3600);
  const m = Math.floor((total % 3600) / 60);
  const s = total % 60;
  const ss = String(s).padStart(2, '0');
  return h ? `${h}:${String(m).padStart(2, '0')}:${ss}` : `${m}:${ss}`;
}

/** "1h 40m", "25m", "0m". */
export function fmtSpan(ms: number): string {
  const min = Math.round(ms / 60_000);
  const h = Math.floor(min / 60);
  return h ? `${h}h${min % 60 ? ` ${min % 60}m` : ''}` : `${min}m`;
}

/** The tab title: "12:34 · Focus" while it runs, "12:34 · Paused" while paused, the document's title otherwise. */
export function titleFor(d: PomoData, now: number, docTitle: string): string {
  if (d.run.state === 'running') return `${fmt(remaining(d, now))} · ${PHASE_LABEL[d.run.phase]}`;
  if (d.run.state === 'paused') return `${fmt(remaining(d, now))} · Paused`;
  return docTitle;
}

const withRun = (d: PomoData, run: Partial<Run>): PomoData => ({ ...d, run: { ...d.run, ...run } });

/** Start (or resume) the current phase. */
export function start(d: PomoData, now: number): PomoData {
  const r = d.run;
  if (r.state === 'running') return d;
  const left = r.state === 'paused' ? r.leftMs : phaseMs(d.settings, r.phase);
  return withRun(d, { state: 'running', startMs: r.startMs || now, endMs: now + left, leftMs: 0 });
}

export function pause(d: PomoData, now: number): PomoData {
  if (d.run.state !== 'running') return d;
  const left = remaining(d, now);
  if (left <= 0) return d;
  return withRun(d, { state: 'paused', leftMs: left, endMs: 0 });
}

export const toggle = (d: PomoData, now: number) => (d.run.state === 'running' ? pause(d, now) : start(d, now));

/** How long the current phase has run (its length minus the time left). */
const ranMs = (d: PomoData, now: number) => (d.run.state === 'idle' ? 0 : phaseMs(d.settings, d.run.phase) - remaining(d, now));

function logged(d: PomoData, now: number, full: boolean): Session[] {
  const r = d.run;
  const ms = full ? phaseMs(d.settings, r.phase) : ranMs(d, now);
  if (r.state === 'idle' || (!full && ms < MIN_SESSION_MS)) return d.log;
  const end = full && r.state === 'running' ? Math.min(now, r.endMs) : now;
  const start = Math.min(r.startMs || end - ms, end);
  return trimLog([...d.log, { kind: r.phase, start, end, ms: Math.min(ms, end - start), full, ...(r.task ? { task: r.task } : {}) }], now);
}

/** The phase after |phase| with |cycle| focus sessions done. */
export function nextPhase(phase: Phase, cycle: number, every: number): Phase {
  if (phase !== 'focus') return 'focus';
  return cycle > 0 && cycle % every === 0 ? 'long' : 'short';
}

/**
 * Moves on to the next phase: |full| when the time ran out (logged as a full session, the next phase may start on
 * its own), otherwise a skip (logged when it ran at least a minute). A focus session counts towards the long break
 * when it ran at least a minute; a long break starts the count again.
 */
export function advance(d: PomoData, now: number, full: boolean): PomoData {
  const r = d.run;
  const log = logged(d, now, full);
  // A focus session skipped in its first minute does not count.
  const counted = r.phase === 'focus' && (full || ranMs(d, now) >= MIN_SESSION_MS);
  const cycle = counted ? r.cycle + 1 : r.phase === 'long' ? 0 : r.cycle;
  const phase = r.phase === 'focus' && !counted ? 'short' : nextPhase(r.phase, cycle, d.settings.every);
  const auto = full && (phase === 'focus' ? d.settings.autoFocus : d.settings.autoBreak);
  // An automatic start begins when the last phase ended (a late alarm still keeps the rhythm).
  const at = full && r.state === 'running' ? Math.min(now, r.endMs) : now;
  const next = { ...d, log, run: idleRun(phase, cycle, r.task) };
  return auto ? start(next, at) : next;
}

/** The current phase back to its full length, stopped (kept in the timeline when it ran a minute). */
export function reset(d: PomoData, now: number): PomoData {
  return { ...d, log: logged(d, now, false), run: idleRun(d.run.phase, d.run.cycle, d.run.task) };
}

/** Choose a phase by hand (stops the current one like reset). */
export function choose(d: PomoData, phase: Phase, now: number): PomoData {
  const r = reset(d, now);
  return { ...r, run: { ...r.run, phase } };
}

/**
 * What the browser may do to a timer from outside its page (docs/bridge/workspace.md "Pomodoro from the browser", e.g.
 * a sidebar Quick Wheel): read the document, apply this, save it back. The open page follows (workspace.changed),
 * re-arms its alarm and rings at the end. 'start' and 'pause' do nothing when already so; 'skip' only while a phase
 * runs or is paused; unknown actions change nothing.
 */
export type RemoteAction = 'toggle' | 'start' | 'pause' | 'skip' | 'reset';
export function applyAction(d: PomoData, action: RemoteAction | string, now: number): PomoData {
  switch (action) {
    case 'toggle':
      return toggle(d, now);
    case 'start':
      return start(d, now);
    case 'pause':
      return pause(d, now);
    case 'skip':
      return d.run.state === 'idle' ? d : advance(d, now, false);
    case 'reset':
      return d.run.state === 'idle' ? d : reset(d, now);
    default:
      return d;
  }
}

/** The running phase has ended at |now| (|grace|: the browser's alarm, whose clock may differ by a few ms). */
export const isDue = (d: PomoData, now: number, grace = 0) => d.run.state === 'running' && now >= d.run.endMs - grace;

/** Sessions of the last LOG_DAYS days, at most LOG_MAX, oldest first. */
export function trimLog(log: Session[], now: number): Session[] {
  const from = startOfDay(now) - (LOG_DAYS - 1) * DAY;
  return log.filter((s) => s.end >= from).slice(-LOG_MAX);
}

export function startOfDay(ms: number): number {
  const d = new Date(ms);
  d.setHours(0, 0, 0, 0);
  return d.getTime();
}

export interface DayTotals {
  focusMs: number;
  breakMs: number;
  /** Full focus sessions. */
  sessions: number;
}

export function todaySessions(log: Session[], now: number): Session[] {
  const from = startOfDay(now);
  return log.filter((s) => s.end > from && s.start < from + DAY);
}

export function totals(sessions: Session[]): DayTotals {
  const t: DayTotals = { focusMs: 0, breakMs: 0, sessions: 0 };
  for (const s of sessions) {
    if (s.kind === 'focus') {
      t.focusMs += s.ms;
      if (s.full) t.sessions++;
    } else t.breakMs += s.ms;
  }
  return t;
}

export interface Strip {
  from: number;
  to: number;
  /** Whole hours shown as ticks: [ms, 0..1 position]. */
  hours: [number, number][];
  blocks: { kind: Phase; left: number; width: number; s: Session | null }[];
  /** 0..1 position of now, or -1 when off the strip. */
  now: number;
}

/**
 * Today's strip: from the hour before the first session (8:00 at the latest) to the hour after now or the last
 * session (18:00 at the earliest), at least 6 hours; |live| (the running phase so far) is drawn as a block too.
 */
export function dayStrip(sessions: Session[], now: number, live: Session | null): Strip {
  const HOUR = 3_600_000;
  const day = startOfDay(now);
  const all = live ? [...sessions, live] : sessions;
  const first = all.reduce((m, s) => Math.min(m, Math.max(s.start, day)), day + 8 * HOUR);
  const last = all.reduce((m, s) => Math.max(m, s.end), Math.max(now + 1, day + 18 * HOUR));
  let from = Math.floor(first / HOUR) * HOUR;
  let to = Math.min(day + 24 * HOUR, Math.ceil(last / HOUR) * HOUR);
  if (to - from < 6 * HOUR) from = Math.max(day, to - 6 * HOUR);
  if (to - from < 6 * HOUR) to = from + 6 * HOUR;
  const span = to - from;
  const pos = (ms: number) => Math.min(1, Math.max(0, (ms - from) / span));
  const hours: [number, number][] = [];
  for (let h = from; h <= to; h += HOUR) hours.push([h, pos(h)]);
  const blocks = all.map((s) => ({ kind: s.kind, left: pos(s.start), width: Math.max(0.002, pos(s.end) - pos(s.start)), s: s === live ? null : s }));
  return { from, to, hours, blocks, now: now >= from && now <= to ? pos(now) : -1 };
}

/** The session the timeline draws for the phase running now (from its first start), or null. */
export function liveSession(d: PomoData, now: number): Session | null {
  const r = d.run;
  if (r.state === 'idle' || !r.startMs) return null;
  return { kind: r.phase, start: r.startMs, end: now, ms: ranMs(d, now), full: false };
}

/** The sound when |ended| runs out: the end of focus rings "break", the end of a break rings "end". */
export const ringSlot = (ended: Phase): SoundSlot => (ended === 'focus' ? 'break' : 'end');
