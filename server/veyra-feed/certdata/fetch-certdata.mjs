// Refreshes the certificate safety data in Veyra's update feed (PRIV-004, security audit S8;
// docs/adr/0017-certificate-data-via-own-feed.md in the Veyra repo). Runs on the mini PC as a one-shot container
// (the certdata service of the veyra-feed docker-compose.yml, every 6 h), never in the browser.
//
//   node fetch-certdata.mjs --out <feed>/certdata [--prodversion 158.0.8127.18] [--upstream <url template>]
//
// For Chromium's CRLSet and PKI Metadata components it downloads the current CRX file from Google's update
// server, checks it exactly as Veyra will (CRX3 signature of the component's pinned key, the signed component ID,
// manifest.json version), and publishes it into --out as <id>_<version>.crx3 plus index.json (written last, by
// rename). A file that fails a check, or is older than the published one, is not published: the previous index
// entry stays. Old files are pruned (the published one and the one before it stay, for clients mid-download).
// Exit 0 when every component is current, 1 when one could not be refreshed (systemd shows the unit failed).
//
// Google sees the mini PC's address and the Chromium version below, not the browsers'. Trust does not depend on
// this machine: Veyra checks Google's signature itself and refuses anything else.
import { createHash, createPublicKey, verify } from 'node:crypto';
import { existsSync, mkdirSync, readdirSync, readFileSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';
import { inflateRawSync } from 'node:zlib';

export const COMPONENTS = [
  { id: 'hfnkpimlhhgieaddgfemjhofmfblmnib', name: 'CRLSet',
    keyHash: '75daf8cb77684033654c97e5c51bcd817b1eeb112ce1a4338cf5725eedb84397', requiredFile: 'crl-set', maxSize: 4 << 20 },
  { id: 'efniojlnjndmcbiieegkicadnoecjjef', name: 'PKI Metadata',
    keyHash: '45d8e9bd9d3c2188446a8203de4299456625feb3d1f81165b46fd31b2189be9c', requiredFile: '', maxSize: 8 << 20 },
];
export const DEFAULT_UPSTREAM =
  'https://clients2.google.com/service/update2/crx?response=redirect&acceptformat=crx3&prodversion={prodversion}' +
  '&x=id%3D{id}%26uc';

// ------------------------------------------------------------------ CRX3 (mirrors app/features/certdata/core/crx3.cc)

function varint(b, o) {
  let v = 0n;
  for (let shift = 0n; shift < 64n; shift += 7n) {
    if (o >= b.length) throw new Error('truncated varint');
    const x = b[o++];
    v |= BigInt(x & 0x7f) << shift;
    if (!(x & 0x80)) return [Number(v), o];
  }
  throw new Error('bad varint');
}
function fields(b) {
  const out = [];
  let o = 0;
  while (o < b.length) {
    let key;
    [key, o] = varint(b, o);
    const number = Math.floor(key / 8);
    const wire = key % 8;
    if (number === 0) throw new Error('field 0');
    if (wire === 0) [, o] = varint(b, o);
    else if (wire === 1) o += 8;
    else if (wire === 5) o += 4;
    else if (wire === 2) {
      let len;
      [len, o] = varint(b, o);
      if (o + len > b.length) throw new Error('truncated field');
      out.push({ number, bytes: b.subarray(o, o + len) });
      o += len;
      continue;
    } else throw new Error(`wire type ${wire}`);
    if (o > b.length) throw new Error('truncated field');
  }
  return out;
}

const sha256 = (b) => createHash('sha256').update(b).digest();
export const crxIdFromKeyHash = (hex) =>
  [...Buffer.from(hex, 'hex').subarray(0, 16)].map((x) => String.fromCharCode(97 + (x >> 4), 97 + (x & 15))).join('');

/** Throws unless |crx| is a CRX3 signed by the key with SHA-256 |keyHashHex| for that component. Returns the ZIP. */
export function verifyCrx3(crx, keyHashHex) {
  if (crx.length < 12 || crx.subarray(0, 4).toString('latin1') !== 'Cr24') throw new Error('not a CRX file');
  if (crx.readUInt32LE(4) !== 3) throw new Error('not a CRX3 file');
  const headerSize = crx.readUInt32LE(8);
  if (headerSize > 1 << 20 || headerSize > crx.length - 12) throw new Error('bad header size');
  const header = crx.subarray(12, 12 + headerSize);
  const archive = crx.subarray(12 + headerSize);
  for (const marker of ['504b0506', '504b0606', '504b0607']) {
    if (header.includes(Buffer.from(marker, 'hex'))) throw new Error('ZIP marker in the header');
  }
  const top = fields(header);
  const signed = top.filter((f) => f.number === 10000);
  if (signed.length !== 1) throw new Error('no single signed header');
  const crxId = fields(signed[0].bytes).find((f) => f.number === 1);
  const keyHash = Buffer.from(keyHashHex, 'hex');
  if (!crxId || !crxId.bytes.equals(keyHash.subarray(0, 16))) throw new Error('signed for another component');
  const proofs = top.filter((f) => f.number === 2).map((f) => {
    const p = fields(f.bytes);
    return { key: p.find((x) => x.number === 1)?.bytes, sig: p.find((x) => x.number === 2)?.bytes };
  }).filter((p) => p.key && p.sig && sha256(p.key).equals(keyHash));
  if (proofs.length !== 1) throw new Error('no single proof of the component key');
  const size = Buffer.alloc(4);
  size.writeUInt32LE(signed[0].bytes.length);
  const message = Buffer.concat([Buffer.from('CRX3 SignedData\0', 'latin1'), size, signed[0].bytes, archive]);
  const key = createPublicKey({ key: proofs[0].key, format: 'der', type: 'spki' });
  if (key.asymmetricKeyType !== 'rsa' || !verify('sha256', message, key, proofs[0].sig)) throw new Error('bad signature');
  return archive;
}

/** The files of a ZIP (stored or deflated) by name. */
export function readZip(zip) {
  const eocd = zip.lastIndexOf(Buffer.from('504b0506', 'hex'));
  if (eocd < 0 || eocd + 22 > zip.length) throw new Error('not a ZIP archive');
  const count = zip.readUInt16LE(eocd + 10);
  let o = zip.readUInt32LE(eocd + 16);
  const files = new Map();
  for (let i = 0; i < count; i++) {
    if (zip.readUInt32LE(o) !== 0x02014b50) throw new Error('bad central directory');
    const method = zip.readUInt16LE(o + 10);
    const csize = zip.readUInt32LE(o + 20);
    const usize = zip.readUInt32LE(o + 24);
    const nlen = zip.readUInt16LE(o + 28);
    const elen = zip.readUInt16LE(o + 30);
    const clen = zip.readUInt16LE(o + 32);
    const local = zip.readUInt32LE(o + 42);
    const name = zip.subarray(o + 46, o + 46 + nlen).toString('latin1');
    o += 46 + nlen + elen + clen;
    if (name.endsWith('/')) continue;
    if (zip.readUInt32LE(local) !== 0x04034b50) throw new Error('bad local header');
    const start = local + 30 + zip.readUInt16LE(local + 26) + zip.readUInt16LE(local + 28);
    const raw = zip.subarray(start, start + csize);
    const data = method === 0 ? raw : method === 8 ? inflateRawSync(raw) : null;
    if (!data || data.length !== usize) throw new Error(`cannot read ${name}`);
    files.set(name, data);
  }
  return files;
}

const isVersion = (v) => typeof v === 'string' && /^(0|[1-9]\d{0,8})(\.(0|[1-9]\d{0,8})){0,3}$/.test(v);
export function compareVersions(a, b) {
  const pa = a.split('.').map(Number);
  const pb = b.split('.').map(Number);
  for (let i = 0; i < 4; i++) {
    const d = (pa[i] || 0) - (pb[i] || 0);
    if (d) return d < 0 ? -1 : 1;
  }
  return 0;
}

/** Checks a downloaded file for |component|; returns its version. */
export function checkComponentFile(crx, component) {
  if (crx.length > component.maxSize) throw new Error('file too large');
  const files = readZip(verifyCrx3(crx, component.keyHash));
  const manifest = files.get('manifest.json');
  if (!manifest) throw new Error('no manifest.json');
  const version = JSON.parse(manifest.toString('utf8')).version;
  if (!isVersion(version)) throw new Error('bad version in manifest.json');
  if (component.requiredFile && !files.has(component.requiredFile)) throw new Error(`no ${component.requiredFile}`);
  return version;
}

// ------------------------------------------------------------------ feed folder

function readIndex(out) {
  try {
    const index = JSON.parse(readFileSync(join(out, 'index.json'), 'utf8'));
    return index.format === 1 && Array.isArray(index.components) ? index.components : [];
  } catch {
    return [];
  }
}

function writeAtomic(path, data) {
  const tmp = `${path}.tmp-${process.pid}`;
  writeFileSync(tmp, data, { mode: 0o644 });
  renameSync(tmp, path);
}

async function download(url, maxSize) {
  const res = await fetch(url, { redirect: 'follow', signal: AbortSignal.timeout(120000) });
  if (res.status !== 200) throw new Error(`HTTP ${res.status} from ${new URL(res.url).host}`);
  const body = Buffer.from(await res.arrayBuffer());
  if (body.length > maxSize) throw new Error('file too large');
  return body;
}

/**
 * One refresh. Returns { ok, log: [lines], index }.
 * options: out (folder), prodversion, upstream (template with {id} and {prodversion}), now (Date), get (for tests).
 */
export async function refresh(options) {
  const { out, prodversion = '158.0.8127.18', upstream = DEFAULT_UPSTREAM, now = new Date() } = options;
  const get = options.get || download;
  mkdirSync(out, { recursive: true, mode: 0o755 });
  const previous = readIndex(out);
  const entries = [];
  const log = [];
  let ok = true;
  for (const c of COMPONENTS) {
    const old = previous.find((e) => e.id === c.id && existsSync(join(out, e.file)));
    try {
      const url = upstream.replaceAll('{id}', c.id).replaceAll('{prodversion}', encodeURIComponent(prodversion));
      const crx = await get(url, c.maxSize);
      const version = checkComponentFile(crx, c);
      if (old && compareVersions(version, old.version) < 0) {
        throw new Error(`Google offered ${version}, older than the published ${old.version}`);
      }
      const file = `${c.id}_${version}.crx3`;
      if (!old || old.version !== version) writeAtomic(join(out, file), crx);
      entries.push({ id: c.id, name: c.name, version, file, size: crx.length,
        sha256: createHash('sha256').update(crx).digest('hex') });
      log.push(`${c.name}: ${version}${old && old.version === version ? ' (unchanged)' : old ? ` (was ${old.version})` : ' (new)'}`);
    } catch (e) {
      ok = false;
      log.push(`${c.name}: NOT refreshed: ${e.message}${old ? ` (keeping ${old.version})` : ''}`);
      if (old) entries.push(old);
    }
  }
  const index = { format: 1, generated: now.toISOString(), prodversion, components: entries };
  writeAtomic(join(out, 'index.json'), `${JSON.stringify(index, null, 1)}\n`);
  // Prune: per component keep the published file and the one before it.
  const keep = new Set([...entries.map((e) => e.file), ...previous.map((e) => e.file)]);
  for (const name of readdirSync(out)) {
    if (/^[a-p]{32}_[0-9.]+\.crx3$/.test(name) && !keep.has(name)) rmSync(join(out, name), { force: true });
  }
  return { ok, log, index };
}

// ------------------------------------------------------------------ command line

const isMain = process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href;
if (isMain) {
  const args = process.argv.slice(2);
  const opt = (name) => {
    const i = args.indexOf(`--${name}`);
    return i >= 0 ? args[i + 1] : undefined;
  };
  const out = opt('out');
  if (!out) {
    console.error('usage: node fetch-certdata.mjs --out <feed>/certdata [--prodversion x.y.z.w] [--upstream <template>]');
    process.exit(2);
  }
  const result = await refresh({ out, prodversion: opt('prodversion') || process.env.VEYRA_CERTDATA_PRODVERSION,
    upstream: opt('upstream') });
  for (const line of result.log) console.log(`certdata: ${line}`);
  process.exit(result.ok ? 0 : 1);
}
