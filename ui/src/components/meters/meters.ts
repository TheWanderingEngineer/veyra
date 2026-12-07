// Live usage meters (MEM-008; docs/bridge/meters.md): Veyra's own CPU, memory and network, sampled once a second
// while a page shows them (Settings > Memory, the optional new tab widget). Pure helpers, unit tested in
// ui/tests/meters.test.mjs; the sampler asks meters.sample only while the document is visible.

export interface Reading {
  hasRates: boolean;
  cpu: number; // % of the whole machine (all cores)
  mem: number; // bytes
  down: number; // bytes per second
  up: number;
  processes: number;
  totalMem: number; // bytes of the machine (0 unknown)
  cores: number;
}

/** Values kept for the sparklines (one per second). */
export const HISTORY = 60;

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const num = (v: unknown, max: number): number => (typeof v === 'number' && Number.isFinite(v) ? Math.min(max, Math.max(0, v)) : 0);

/** meters.sample's reply; null when malformed. */
export function parseReading(v: unknown): Reading | null {
  if (!isObj(v) || typeof v.mem !== 'number') return null;
  return {
    hasRates: v.hasRates === true,
    cpu: num(v.cpu, 100),
    mem: num(v.mem, 2 ** 53),
    down: num(v.down, 2 ** 53),
    up: num(v.up, 2 ** 53),
    processes: Math.round(num(v.processes, 100_000)),
    totalMem: num(v.totalMem, 2 ** 53),
    cores: Math.round(num(v.cores, 4096)),
  };
}

const UNITS = ['B', 'KB', 'MB', 'GB', 'TB'];

/** 1536 -> "1.5 KB", 734003200 -> "700 MB": three significant digits at most, binary multiples. */
export function formatBytes(n: number): string {
  let v = Math.max(0, n);
  let u = 0;
  while (v >= 1000 && u < UNITS.length - 1) {
    v /= 1024;
    u++;
  }
  const text = u === 0 || v >= 100 ? String(Math.round(v)) : v >= 10 ? v.toFixed(1).replace(/\.0$/, '') : v.toFixed(2).replace(/\.?0+$/, '');
  return `${text} ${UNITS[u]}`;
}

/** A rate: below 1 KB/s reads "0 KB/s" (a few bytes of noise mean nothing). */
export function formatRate(bps: number): string {
  return bps < 1024 ? '0 KB/s' : `${formatBytes(bps)}/s`;
}

/** "0.4%", "12%"; under 0.05 reads "0%". */
export function formatPercent(p: number): string {
  if (p < 0.05) return '0%';
  return p < 10 ? `${p.toFixed(1)}%` : `${Math.round(p)}%`;
}

/** "of 32 GB": the machine's memory, rounded to whole GB above 4 GB. */
export function ofTotal(total: number): string {
  if (!total) return '';
  const gb = total / 1024 ** 3;
  return `of ${gb >= 4 ? Math.round(gb) : Math.round(gb * 10) / 10} GB`;
}

/** |list| with |v| appended, at most HISTORY long. */
export function pushValue(list: readonly number[], v: number): number[] {
  const out = list.length >= HISTORY ? list.slice(list.length - HISTORY + 1) : list.slice();
  out.push(v);
  return out;
}

/**
 * The SVG points of a sparkline |w| x |h| (newest value at the right edge, slots for HISTORY values) scaled to
 * |max| (or the largest value; a flat zero line stays at the bottom). "" with fewer than two values.
 */
export function sparkPoints(values: readonly number[], w: number, h: number, max?: number): string {
  if (values.length < 2) return '';
  const top = Math.max(max ?? 0, ...values, 1e-9);
  const step = w / (HISTORY - 1);
  const x0 = w - (values.length - 1) * step;
  return values
    .map((v, i) => `${(x0 + i * step).toFixed(1)},${(h - 1 - (Math.min(v, top) / top) * (h - 2)).toFixed(1)}`)
    .join(' ');
}

/**
 * Calls |sample| once a second while the document is visible (and once at once), handing every valid reading to
 * |onReading|. Hidden: no calls at all. Returns the stop function.
 */
export function startSampler(sample: () => Promise<unknown>, onReading: (r: Reading) => void, intervalMs = 1000): () => void {
  let timer: ReturnType<typeof setTimeout> | null = null;
  let stopped = false;
  let inFlight = false;
  const tick = async () => {
    timer = null;
    if (stopped || inFlight || document.visibilityState !== 'visible') return;
    inFlight = true;
    try {
      const r = parseReading(await sample());
      if (r && !stopped) onReading(r);
    } catch {
      /* The next tick tries again. */
    } finally {
      inFlight = false;
    }
    if (!stopped && document.visibilityState === 'visible') timer = setTimeout(tick, intervalMs);
  };
  const onVisibility = () => {
    if (document.visibilityState === 'visible' && !timer && !inFlight && !stopped) void tick();
  };
  document.addEventListener('visibilitychange', onVisibility);
  void tick();
  return () => {
    stopped = true;
    if (timer) clearTimeout(timer);
    document.removeEventListener('visibilitychange', onVisibility);
  };
}
