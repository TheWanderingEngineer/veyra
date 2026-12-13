// The layouts of NTP-008 (layouts/ chunk): the Focus layout's timer, the Agenda's week strip and date lines. Pure
// functions of their inputs (time comes in as an argument), so tests can load it on its own
// (tests/newtab-layouts.test.mjs). Only local data; nothing here fetches anything.
import { TIMER_EPOCH, type Config } from '../config';

export type Pomodoro = Config['pomodoro'];

/** Now as pomodoro.until counts it: whole seconds from TIMER_EPOCH. */
export const timerNow = (ms: number): number => Math.floor(ms / 1000) - TIMER_EPOCH;

export interface TimerView {
  /** idle: nothing started; running: |left| seconds to go; done: the phase ended (until set, in the past). */
  state: 'idle' | 'running' | 'done';
  phase: Pomodoro['phase'];
  left: number;
  /** Length of the running phase in seconds (for the progress ring). */
  total: number;
  /** 0..1 of the phase gone. */
  progress: number;
}

export function timerView(p: Pomodoro, nowMs: number): TimerView {
  const total = (p.phase === 'break' ? p.breakMinutes : p.minutes) * 60;
  if (!p.until) return { state: 'idle', phase: p.phase, left: total, total, progress: 0 };
  const left = p.until - timerNow(nowMs);
  if (left <= 0) return { state: 'done', phase: p.phase, left: 0, total, progress: 1 };
  // A phase longer than its length (the length was shortened while it ran) shows as just started.
  return { state: 'running', phase: p.phase, left, total, progress: Math.max(0, Math.min(1, 1 - left / total)) };
}

/** The patch that starts |phase| now. */
export function startTimer(p: Pomodoro, phase: Pomodoro['phase'], nowMs: number): Partial<Pomodoro> {
  return { phase, until: timerNow(nowMs) + (phase === 'break' ? p.breakMinutes : p.minutes) * 60 };
}

/** The patch that stops the timer (back to a focus session). */
export const stopTimer = (): Partial<Pomodoro> => ({ phase: 'focus', until: 0 });

/** "24:59", "1:05:00". */
export function formatLeft(seconds: number): string {
  const s = Math.max(0, Math.round(seconds));
  const h = Math.floor(s / 3600);
  const m = Math.floor((s % 3600) / 60);
  const two = (n: number) => String(n).padStart(2, '0');
  return h ? `${h}:${two(m)}:${two(s % 60)}` : `${m}:${two(s % 60)}`;
}

export interface WeekDay {
  /** yyyy-mm-dd, local. */
  key: string;
  /** Short weekday name ("Mon"). */
  name: string;
  day: number;
  today: boolean;
}

/** First day of the week for |locale| (1 Monday .. 7 Sunday), from Intl when it knows; Monday otherwise. */
export function firstDayOfWeek(locale?: string): number {
  try {
    const l = new Intl.Locale(locale ?? Intl.DateTimeFormat().resolvedOptions().locale) as Intl.Locale & {
      getWeekInfo?: () => { firstDay: number };
      weekInfo?: { firstDay: number };
    };
    const info = l.getWeekInfo?.() ?? l.weekInfo;
    return info && info.firstDay >= 1 && info.firstDay <= 7 ? info.firstDay : 1;
  } catch {
    return 1;
  }
}

/** The seven days of |today|'s week, starting on |firstDay| (1 Monday .. 7 Sunday). */
export function weekOf(today: Date, firstDay = 1, locale?: string): WeekDay[] {
  const names = new Intl.DateTimeFormat(locale, { weekday: 'short' });
  const js = today.getDay() === 0 ? 7 : today.getDay(); // 1..7, Monday first
  const back = (js - firstDay + 7) % 7;
  const out: WeekDay[] = [];
  for (let i = 0; i < 7; i++) {
    const d = new Date(today.getFullYear(), today.getMonth(), today.getDate() - back + i);
    out.push({
      key: `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')}`,
      name: names.format(d),
      day: d.getDate(),
      today: i === back,
    });
  }
  return out;
}

/** "Saturday", "December 13" and the ISO week number of |d| (the Agenda's header). */
export function dateLines(d: Date, locale?: string): { weekday: string; date: string; week: number } {
  // ISO 8601 week: the week with the year's first Thursday is week 1.
  const t = new Date(Date.UTC(d.getFullYear(), d.getMonth(), d.getDate()));
  const day = t.getUTCDay() || 7;
  t.setUTCDate(t.getUTCDate() + 4 - day);
  const week = Math.ceil(((t.getTime() - Date.UTC(t.getUTCFullYear(), 0, 1)) / 86_400_000 + 1) / 7);
  return {
    weekday: new Intl.DateTimeFormat(locale, { weekday: 'long' }).format(d),
    date: new Intl.DateTimeFormat(locale, { month: 'long', day: 'numeric' }).format(d),
    week,
  };
}
