// Clock faces (NTP-009): the time as the faces show it and the hands' angles. No imports and no side effects, so tests
// can load it on its own (tests/newtab-layouts.test.mjs).

export interface TimeParts {
  hh: string;
  mm: string;
  ss: string;
  /** "AM"/"PM" (as the locale writes it) in 12-hour time, else "". */
  period: string;
}

const formats = new Map<string, Intl.DateTimeFormat>();

/** Hours, minutes and seconds in the user's locale (its digits); |pad|: two-digit hours ("09"). */
export function timeParts(now: Date, h24: boolean, pad = false): TimeParts {
  const key = `${h24}${pad}`;
  let format = formats.get(key);
  if (!format) {
    format = new Intl.DateTimeFormat(undefined, {
      hour: pad ? '2-digit' : 'numeric',
      minute: '2-digit',
      second: '2-digit',
      hourCycle: h24 ? 'h23' : 'h12',
    });
    formats.set(key, format);
  }
  const parts = format.formatToParts(now);
  const get = (type: string) => parts.find((p) => p.type === type)?.value ?? '';
  return { hh: get('hour'), mm: get('minute'), ss: get('second'), period: h24 ? '' : get('dayPeriod') };
}

/**
 * Angles of the hands in degrees clockwise from 12. The minute hand moves once a minute (the faces redraw once a
 * minute: no frames in between), the hour hand with it; the second hand's angle is for still frames (a sweeping hand
 * is a CSS animation started at sweepOffset).
 */
export function handAngles(now: Date): { hour: number; minute: number; second: number } {
  const m = now.getMinutes();
  return { hour: (now.getHours() % 12) * 30 + m * 0.5, minute: m * 6, second: now.getSeconds() * 6 };
}

/** |target| (mod 360) reached from |prev| turning forward only (a hand never runs backwards past 12). */
export function forward(prev: number, target: number): number {
  return prev + ((((target - prev) % 360) + 360) % 360);
}

/** Seconds into the current minute: how far a 60 s sweep animation is at |now| (its negative animation delay). */
export const sweepOffset = (now: Date): number => now.getSeconds() + now.getMilliseconds() / 1000;

/** The classic watch pose (10:09:30) of the Customize thumbnails. */
export function previewTime(): Date {
  const d = new Date();
  d.setHours(10, 9, 30, 0);
  return d;
}
