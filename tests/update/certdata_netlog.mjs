// NetLog check of tests/update/certdata_e2e.ps1 and certdata_e2e_mac.sh (PRIV-004, ADR-0017).
//   node certdata_netlog.mjs <netlog.json> <label> [minComponentChecks]
// Reads a Chromium NetLog (finished or cut off) and checks:
//   - every URL, DNS lookup and socket in it is loopback (127.0.0.1, ::1, localhost): no Google host
//     (update.googleapis.com, *.gvt1.com, dl.google.com, clients2.google.com, ...) and nobody else. Allowed, as in
//     tests/privacy/netlog_idle.ps1: an IP address only ever UDP-"connected" without a byte sent (Chromium's IPv6
//     reachability probe to 2001:4860:4860::8888 picks a route; no packet leaves), and on Windows the name
//     lookup of "wpad" (proxy auto-detection of the OS setting, local network only);
//   - every request of Chromium's component updater (its URLs carry "cup2key=") went to http://127.0.0.1:9/
//     and ended with ERR_UNSAFE_PORT (-312): refused before a socket, no update for any component;
//   - with minComponentChecks > 0: at least that many such requests (proves the updater ran and was
//     neutralized, rather than never running).
// Prints PASS/FAIL/INFO lines; exit 1 on any failure.
import { readFileSync } from 'node:fs';

const [file, label = 'run', minChecks = '0'] = process.argv.slice(2);
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${label}: ${what}${!ok && detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
};

function load(path) {
  let text = readFileSync(path, 'utf8');
  try {
    return JSON.parse(text);
  } catch {
    // Not finished (the browser was stopped hard): keep complete events, close the array.
    text = text.slice(0, text.lastIndexOf('},') + 1);
    return JSON.parse(`${text}]}`);
  }
}

const log = load(file);
const typeName = Object.fromEntries(Object.entries(log.constants.logEventTypes).map(([k, v]) => [v, k]));
const loopbackHost = (h) => {
  const host = h.replace(/^\[|\]$/g, '').toLowerCase();
  return host === 'localhost' || host === '::1' || /^127\./.test(host) || host === '';
};
const hostOf = (value) => {
  // "http://host:port/...", "https://host", "host:443", "[::1]:80", "1.2.3.4:5" or a bare host.
  try {
    if (/^[a-z][a-z0-9+.-]*:\/\//i.test(value)) return new URL(value).hostname;
  } catch {
    /* Fall through. */
  }
  const v = value.replace(/^(?:pm\/|dns\/)/, '');
  const m = v.match(/^\[([^\]]+)\]/) || v.match(/^([^:/]+)/);
  return m ? m[1] : v;
};
const internal = /^(veyra|chrome|chrome-extension|about|data|blob|devtools|file|javascript|filesystem|chrome-untrusted):/i;

const outside = new Map();
const outsideTypes = new Map(); // host -> Set of event types it was seen in
const udpSources = new Map(); // host -> Set of source ids of UDP connects to it
const sentSources = new Set(); // sources that sent bytes
const note = (h, type) => {
  outside.set(h, (outside.get(h) || 0) + 1);
  if (!outsideTypes.has(h)) outsideTypes.set(h, new Set());
  outsideTypes.get(h).add(type);
};
// Chromium's component updater: its update checks carry "cup2key=" (CUP) and go to /service/update2 on Google's
// servers, or to the url-source Veyra sets. Keyed by URL (a request shows up under several NetLog sources).
const isUpdater = (u) => u.includes('cup2key=') && (u.startsWith('http://127.0.0.1:9/') || u.includes('/service/update2'));
const updaterUrls = new Map(); // url -> errors
const sourceUrl = new Map(); // source id -> updater url
for (const e of log.events) {
  const p = e.params || {};
  const type = typeName[e.type] || '';
  for (const key of ['url', 'original_url', 'host', 'group_name', 'address']) {
    // A socket's own (local) address is not a destination.
    if (key === 'address' && !type.includes('CONNECT')) continue;
    const v = p[key];
    if (typeof v !== 'string' || !v || internal.test(v)) continue;
    const h = hostOf(v);
    if (loopbackHost(h)) continue;
    note(h, type);
    if (key === 'address' && (type === 'UDP_CONNECT' || type === 'SOCKET_CONNECT')) {
      if (!udpSources.has(h)) udpSources.set(h, new Set());
      udpSources.get(h).add(e.source.id);
    }
  }
  if (/BYTES_SENT/.test(type)) sentSources.add(e.source.id);
  if (Array.isArray(p.address_list)) {
    for (const a of p.address_list) if (typeof a === 'string' && !loopbackHost(hostOf(a))) note(hostOf(a), type);
  }
  if (typeof p.url === 'string' && isUpdater(p.url)) {
    if (!updaterUrls.has(p.url)) updaterUrls.set(p.url, []);
    sourceUrl.set(e.source.id, p.url);
  }
}
for (const e of log.events) {
  const u = sourceUrl.get(e.source.id);
  if (u && e.params && typeof e.params.net_error === 'number') updaterUrls.get(u).push(e.params.net_error);
}

// Secure DNS is on by default with Quad9 (SEC-022, 0.3.7): Chromium's DoH probe and lookups go to the provider. That
// is the DNS setting, not certificate data; tests/privacy/allowed_hosts.txt lists it for the idle check too.
const secureDns = new Set(['dns.quad9.net', '9.9.9.9', '149.112.112.112', '2620:fe::fe', '2620:fe::9']);
for (const [h, types] of outsideTypes) {
  if (secureDns.has(h)) {
    console.log(`INFO  ${label}: ${h}: secure DNS provider (Quad9, the default DNS-over-HTTPS server)`);
    outside.delete(h);
    continue;
  }
  if (h === 'wpad' && [...types].every((t) => t.startsWith('HOST_RESOLVER'))) {
    console.log(`INFO  ${label}: wpad: proxy auto-detection lookup on the local network (Windows "Automatically detect settings"; no Veyra or Google host)`);
    outside.delete(h);
    continue;
  }
  const probe = [...types].every((t) => t === 'UDP_CONNECT' || t === 'SOCKET_CONNECT') &&
    [...(udpSources.get(h) || [])].every((src) => !sentSources.has(src));
  if (probe) {
    console.log(`INFO  ${label}: ${h}: UDP connect without data (IPv6 reachability probe, no packet sent)`);
    outside.delete(h);
  }
}
check(outside.size === 0, 'no request, lookup or connection to any non-loopback host',
  [...outside.keys()].slice(0, 12).join(', '));
const updater = [...updaterUrls].map(([url, errors]) => ({ url, errors }));
console.log(`INFO  ${label}: ${updater.length} component-updater request(s)`);
check(updater.every((s) => s.url.startsWith('http://127.0.0.1:9/')),
  'component-updater requests only go to http://127.0.0.1:9/', updater.map((s) => s.url.slice(0, 60)).join(', '));
check(updater.every((s) => s.errors.includes(-312)),
  'each ends with ERR_UNSAFE_PORT (no socket, no update for any component)',
  updater.map((s) => s.errors.join('/')).join(', '));
if (Number(minChecks) > 0) {
  check(updater.length >= Number(minChecks), `Chromium's component updater ran (>= ${minChecks} check)`);
}
process.exit(failed ? 1 : 0);
