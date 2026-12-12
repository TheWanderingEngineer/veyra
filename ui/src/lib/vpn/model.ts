// The VPN's data as the sidebar and veyra://settings/#vpn see it (VPN-001..VPN-012, docs/bridge/vpn.md). Every reply
// and event is untrusted input and is validated here. Shared by the lazy sidebar control (components/vpn) and the
// Settings section; nothing here is in a page's startup bundle.

export type Scope = 'normal' | 'private' | 'all';
export type TunnelState = 'off' | 'connecting' | 'connected' | 'reconnecting' | 'failed';

export interface Target {
  on: boolean;
  state: TunnelState;
  location: string;
  name: string;
  country: string;
  city: string;
  /** Round trip of the last handshake, ms (0 = unknown). */
  rtt: number;
  rx: number;
  tx: number;
  /** Connected since (ms since the epoch), 0 if not connected. */
  since: number;
  error: string;
}

export interface Status {
  enabled: boolean;
  scope: Scope;
  /** The VPN engine is part of this copy of Veyra. */
  available: boolean;
  /** This is the Default profile (the one that decides for private windows). */
  defaultProfile: boolean;
  count: number;
  normal: Target;
  private: Target;
  /** Which target the caller's window belongs to. */
  here: 'normal' | 'private';
}

export interface Location {
  id: string;
  name: string;
  country: string;
  city: string;
  favorite: boolean;
  created: number;
  lastUsed: number;
  rtt: number;
  host: string;
  port: number;
  addresses: string[];
  dns: string[];
  ipv6: boolean;
  presharedKey: boolean;
}

export interface LocationList {
  locations: Location[];
  location: string;
  privateLocation: string;
  scope: Scope;
  enabled: boolean;
  bypass: string[];
  builtinBypass: string[];
  defaultProfile: boolean;
}

export interface ImportResult {
  file: string;
  ok: boolean;
  error: string;
  location: Location | null;
  ignored: string[];
}

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max = 200): string => (typeof v === 'string' ? v.slice(0, max) : '');
const num = (v: unknown): number => (typeof v === 'number' && Number.isFinite(v) && v >= 0 ? v : 0);
const strs = (v: unknown, max = 64): string[] =>
  Array.isArray(v) ? v.filter((x): x is string => typeof x === 'string').slice(0, max).map((x) => x.slice(0, 300)) : [];
const STATES: readonly TunnelState[] = ['off', 'connecting', 'connected', 'reconnecting', 'failed'];
const scopeOf = (v: unknown): Scope => (v === 'private' || v === 'all' ? v : 'normal');
const code = (v: unknown): string => (typeof v === 'string' && /^[A-Z]{2}$/.test(v) ? v : '');
const id = (v: unknown): string => (typeof v === 'string' && /^[0-9a-f]{16}$/.test(v) ? v : '');

function parseTarget(v: unknown): Target {
  const o = isObj(v) ? v : {};
  const state = (STATES as readonly unknown[]).includes(o.state) ? (o.state as TunnelState) : 'off';
  return {
    on: o.on === true,
    state,
    location: id(o.location),
    name: str(o.name, 80),
    country: code(o.country),
    city: str(o.city, 60),
    rtt: num(o.rtt),
    rx: num(o.rx),
    tx: num(o.tx),
    since: num(o.since),
    error: str(o.error, 300),
  };
}

export function parseStatus(v: unknown): Status {
  if (!isObj(v)) throw new Error('bad vpn.status reply');
  return {
    enabled: v.enabled === true,
    scope: scopeOf(v.scope),
    available: v.available !== false,
    defaultProfile: v.defaultProfile === true,
    count: num(v.count),
    normal: parseTarget(v.normal),
    private: parseTarget(v.private),
    here: v.here === 'private' ? 'private' : 'normal',
  };
}

export function parseLocation(v: unknown): Location | null {
  if (!isObj(v) || !id(v.id)) return null;
  return {
    id: id(v.id),
    name: str(v.name, 80) || 'WireGuard',
    country: code(v.country),
    city: str(v.city, 60),
    favorite: v.favorite === true,
    created: num(v.created),
    lastUsed: num(v.lastUsed),
    rtt: num(v.rtt),
    host: str(v.host, 260),
    port: num(v.port),
    addresses: strs(v.addresses, 16),
    dns: strs(v.dns, 16),
    ipv6: v.ipv6 === true,
    presharedKey: v.presharedKey === true,
  };
}

export function parseList(v: unknown): LocationList {
  if (!isObj(v)) throw new Error('bad vpn.list reply');
  const locations = Array.isArray(v.locations)
    ? v.locations.slice(0, 200).map(parseLocation).filter((l): l is Location => !!l)
    : [];
  return {
    locations,
    location: id(v.location),
    privateLocation: id(v.privateLocation),
    scope: scopeOf(v.scope),
    enabled: v.enabled === true,
    bypass: strs(v.bypass, 50),
    builtinBypass: strs(v.builtinBypass, 40),
    defaultProfile: v.defaultProfile === true,
  };
}

export function parseImport(v: unknown): { added: number; results: ImportResult[] } {
  if (!isObj(v)) throw new Error('bad vpn.import reply');
  const results = Array.isArray(v.results)
    ? v.results.slice(0, 50).map((r): ImportResult => {
        const o = isObj(r) ? r : {};
        return {
          file: str(o.file, 200),
          ok: o.ok === true,
          error: str(o.error, 300),
          location: parseLocation(o.location),
          ignored: strs(o.ignored, 16),
        };
      })
    : [];
  return { added: num(v.added), results };
}

/** The target that decides for the caller's window. */
export const mine = (s: Status): Target => (s.here === 'private' ? s.private : s.normal);

/** "Connected", "Connecting…" ... for a target. */
export function stateText(t: Target): string {
  switch (t.state) {
    case 'connected':
      return 'Connected';
    case 'connecting':
      return 'Connecting…';
    case 'reconnecting':
      return 'Reconnecting…';
    case 'failed':
      return "Can't connect";
    default:
      return 'Off';
  }
}

/** "Stockholm, Sweden" / "Sweden" / the location's name. */
export function placeText(country: string, city: string, name: string, countryName: (c: string) => string): string {
  const land = country ? countryName(country) : '';
  if (land && city) return `${city}, ${land}`;
  return land || city || name;
}

export function bytesText(n: number): string {
  if (n < 1024) return `${Math.round(n)} B`;
  const units = ['KB', 'MB', 'GB', 'TB'];
  let v = n / 1024;
  let i = 0;
  while (v >= 1000 && i < units.length - 1) {
    v /= 1024;
    i++;
  }
  return `${v >= 100 ? Math.round(v) : v.toFixed(1)} ${units[i]}`;
}

export function durationText(ms: number): string {
  const s = Math.max(0, Math.floor(ms / 1000));
  const h = Math.floor(s / 3600);
  const m = Math.floor((s % 3600) / 60);
  if (h) return `${h} h ${m} min`;
  if (m) return `${m} min`;
  return `${s} s`;
}

/** Files of a drop or a file picker → {name, text} for vpn.import. .zip archives are opened here (stored and
 *  deflated entries; .conf files only). Throws for nothing usable. */
export async function readConfigFiles(files: Iterable<File>): Promise<{ name: string; text: string }[]> {
  const out: { name: string; text: string }[] = [];
  for (const f of files) {
    if (out.length >= 50) break;
    if (/\.zip$/i.test(f.name) || f.type === 'application/zip') {
      if (f.size > 8 * 1024 * 1024) continue;
      for (const e of await unzipConfs(new Uint8Array(await f.arrayBuffer()))) {
        if (out.length < 50) out.push(e);
      }
    } else if (f.size <= 64 * 1024) {
      out.push({ name: f.name, text: await f.text() });
    }
  }
  return out;
}

async function inflate(data: Uint8Array): Promise<Uint8Array> {
  const stream = new Blob([data as BlobPart]).stream().pipeThrough(new DecompressionStream('deflate-raw'));
  return new Uint8Array(await new Response(stream).arrayBuffer());
}

/** The .conf entries of a zip archive (central directory; at most 50, each at most 64 KB). */
export async function unzipConfs(zip: Uint8Array): Promise<{ name: string; text: string }[]> {
  const view = new DataView(zip.buffer, zip.byteOffset, zip.byteLength);
  let eocd = -1;
  for (let i = zip.length - 22; i >= Math.max(0, zip.length - 22 - 65535); i--) {
    if (view.getUint32(i, true) === 0x06054b50) {
      eocd = i;
      break;
    }
  }
  if (eocd < 0) throw new Error('Not a zip archive.');
  const count = view.getUint16(eocd + 10, true);
  let p = view.getUint32(eocd + 16, true);
  const out: { name: string; text: string }[] = [];
  const utf8 = new TextDecoder();
  for (let n = 0; n < count && p + 46 <= zip.length && out.length < 50; n++) {
    if (view.getUint32(p, true) !== 0x02014b50) break;
    const method = view.getUint16(p + 10, true);
    const size = view.getUint32(p + 20, true);
    const plain = view.getUint32(p + 24, true);
    const nameLen = view.getUint16(p + 28, true);
    const extraLen = view.getUint16(p + 30, true);
    const commentLen = view.getUint16(p + 32, true);
    const local = view.getUint32(p + 42, true);
    const name = utf8.decode(zip.subarray(p + 46, p + 46 + nameLen));
    p += 46 + nameLen + extraLen + commentLen;
    const base = name.split('/').pop() ?? '';
    if (!/\.conf$/i.test(base) || base.startsWith('.') || plain > 64 * 1024 || local + 30 > zip.length) continue;
    if (view.getUint32(local, true) !== 0x04034b50) continue;
    const start = local + 30 + view.getUint16(local + 26, true) + view.getUint16(local + 28, true);
    const body = zip.subarray(start, start + size);
    let bytes: Uint8Array;
    if (method === 0) bytes = body;
    else if (method === 8) bytes = await inflate(body);
    else continue;
    if (bytes.length > 64 * 1024) continue;
    out.push({ name: base, text: utf8.decode(bytes) });
  }
  return out;
}
