// Helpers of the YouTube sources UI (YoutubeSources.svelte in the mini-player, AmbientYoutube.svelte in the settings,
// YoutubeOptions.svelte and YoutubeSeek.svelte in both): times as people type them, the line under a source's name,
// the position between two state events, where a seek lands. Contract: docs/bridge/ambient.md ("YouTube sources"). Type imports only: unit tested with node
// (ui/tests/ambient-youtube.test.mjs).
import type { YtOptions, YtSource, YtStatus } from './model';

/** 75 -> "1:15", 3723 -> "1:02:03" (whole seconds). */
export function formatTime(seconds: number): string {
  const s = Math.max(0, Math.floor(seconds));
  const h = Math.floor(s / 3600);
  const m = Math.floor((s % 3600) / 60);
  const two = (n: number) => String(n).padStart(2, '0');
  return h ? `${h}:${two(m)}:${two(s % 60)}` : `${m}:${two(s % 60)}`;
}

/**
 * A time as typed: "90", "1:30", "1:02:03", "1m30s", "1h2m3s" (seconds may have a fraction: "1:30.5"). Null if it
 * is not a time; an empty field is 0.
 */
export function parseTime(text: string): number | null {
  const t = text.trim().toLowerCase();
  if (!t) return 0;
  let total: number;
  if (/^\d+(\.\d+)?$/.test(t)) {
    total = Number(t);
  } else if (/^\d+(:\d{1,2}){1,2}(\.\d+)?$/.test(t)) {
    const parts = t.split(':').map(Number);
    if (parts.slice(1).some((p) => p >= 60)) return null;
    total = parts.reduce((sum, p) => sum * 60 + p, 0);
  } else {
    const m = /^(?:(\d+)h)?(?:(\d+)m)?(?:(\d+(?:\.\d+)?)s?)?$/.exec(t);
    if (!m || (!m[1] && !m[2] && !m[3])) return null;
    total = Number(m[1] ?? 0) * 3600 + Number(m[2] ?? 0) * 60 + Number(m[3] ?? 0);
  }
  return Number.isFinite(total) && total <= 48 * 3600 ? Math.round(total * 10) / 10 : null;
}

/** Where a source is at |now| (wall-clock ms): it moves on from the last reported position while it plays. */
export function positionAt(y: YtStatus | undefined, now: number): number {
  if (!y) return 0;
  const moved = y.status === 'playing' && y.at > 0 ? (Math.max(0, now - y.at) / 1000) * y.speed : 0;
  const p = y.position + moved;
  return y.duration > 0 ? Math.min(p, y.duration) : p;
}

/** How far before the end a seek may go (the browser side: YtChannel::kSeekEndMarginS). */
export const SEEK_END_MARGIN = 0.5;

/**
 * Where a seek to |t| seconds lands, as the browser side clamps it (YtChannel::ClampSeek): inside A-B while the loop
 * is a section (seeking never turns the loop off), else inside the video, and half a second before its end.
 */
export function clampSeek(t: number, o: YtOptions, duration: number): number {
  const section = o.loop === 'section';
  const lo = section ? o.a : 0;
  let hi = section && o.b > 0 ? o.b : duration;
  if (hi > 0) hi = Math.max(lo, hi - SEEK_END_MARGIN);
  const v = Number.isFinite(t) ? t : lo;
  return hi > 0 ? Math.min(Math.max(v, lo), hi) : Math.max(lo, v);
}

/** The seek bar's keys: arrows 5 s, Page Up / Page Down 30 s, Home / End the ends (unclamped). Null: not ours. */
export function seekKey(key: string, at: number): number | null {
  switch (key) {
    case 'ArrowRight':
    case 'ArrowUp':
      return at + 5;
    case 'ArrowLeft':
    case 'ArrowDown':
      return at - 5;
    case 'PageUp':
      return at + 30;
    case 'PageDown':
      return at - 30;
    case 'Home':
      return -1;
    case 'End':
      return 1e9;
    default:
      return null;
  }
}

/** The looped section as shares of the video (0..1) for the seek bar, or null when it does not loop a section. */
export function sectionBand(o: YtOptions, duration: number): { a: number; b: number } | null {
  if (o.loop !== 'section' || duration <= 0) return null;
  const share = (t: number) => Math.min(1, Math.max(0, t / duration));
  return { a: share(o.a), b: share(o.b > 0 ? o.b : duration) };
}

/** "Loops 0:30-2:00", "Loops", "Plays once", with the speed when it is not 1. */
export function loopText(o: YtOptions, duration: number): string {
  let text = 'Plays once';
  if (o.loop === 'all') text = 'Loops';
  if (o.loop === 'section') text = `Loops ${formatTime(o.a)}-${o.b > 0 ? formatTime(o.b) : duration > 0 ? formatTime(duration) : 'end'}`;
  return o.speed === 1 ? text : `${text} · ${o.speed}×`;
}

/**
 * The line under a source's name: what its player does when it is part of the mix (|y|), else how long it is and
 * how it loops.
 */
export function sourceLine(src: YtSource, y: YtStatus | undefined, playing: boolean, now: number): string {
  if (y) {
    if (y.status === 'error') return y.message || 'YouTube could not play this video.';
    const duration = y.duration || src.duration;
    const clock = duration > 0 ? `${formatTime(positionAt(y, now))} / ${formatTime(duration)}` : formatTime(positionAt(y, now));
    if (y.status === 'loading') return 'Starting…';
    if (y.status === 'buffering') return `Buffering… ${clock}`;
    if (y.status === 'ended') return 'Ended';
    if (y.status === 'playing' && playing) return clock;
    // Paused, or waiting to be started: where it will continue.
    return y.position > 0 ? `Paused at ${formatTime(y.position)}` : loopText(src.options, duration);
  }
  const length = src.duration > 0 ? formatTime(src.duration) : 'Live';
  return `${length} · ${loopText(src.options, src.duration)}`;
}

/** Speeds offered (YouTube's own steps). */
export const SPEEDS: readonly number[] = [0.5, 0.75, 1, 1.25, 1.5, 2];
/** Fade lengths offered (ms). */
export const FADES: readonly number[] = [0, 500, 1000, 1500, 3000, 5000];

/** A pasted link looks like a YouTube video link (the browser side decides; this only enables the button). */
export function looksLikeYoutubeLink(text: string): boolean {
  return /^(https?:\/\/)?((www|m|music)\.)?(youtube\.com|youtube-nocookie\.com|youtu\.be)\/\S+$/i.test(text.trim());
}

/** The message of a failed bridge call without its "<command> failed (<code>): " prefix. */
export function errorText(e: unknown): string {
  const text = e instanceof Error ? e.message : String(e);
  return text.replace(/^[\w.]+ failed \(-?\d+\): /, '');
}
