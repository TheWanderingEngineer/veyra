// Loopback stand-in for the certificate data folder of Veyra's update feed (PRIV-004, ADR-0017), used by
// tests/update/certdata_e2e.ps1 and certdata_e2e_mac.sh.
//   node certdata_feed.mjs <port> <mode> <requestLog> [fixturesDir]
// Serves http://127.0.0.1:<port>/certdata/index.json and the files it names, made from Google's genuine
// component files in tests/fixtures/certdata (CRLSet 10990, PKI Metadata 1863), as the mini PC job
// (server/veyra-feed/certdata/) publishes them. <mode>:
//   good      both files as they are;
//   tampered  the CRLSet with one changed byte (index size/hash match the changed file, so only the
//             signature check can refuse it) and, under the PKI Metadata ID, the CRLSet file (signed by
//             another component's key).
// Every request is appended to <requestLog> as "GET <path> <status>".
import { createServer } from 'node:http';
import { createHash } from 'node:crypto';
import { appendFileSync, readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const [port, mode = 'good', requestLog, fixtures = join(here, '..', 'fixtures', 'certdata')] = process.argv.slice(2);
const CRL = 'hfnkpimlhhgieaddgfemjhofmfblmnib';
const PKI = 'efniojlnjndmcbiieegkicadnoecjjef';
const crl = readFileSync(join(fixtures, `${CRL}_10990.crx3`));
const pki = readFileSync(join(fixtures, `${PKI}_1863.crx3`));

const files = new Map();
const entries = [];
const add = (id, version, name, bytes) => {
  files.set(name, bytes);
  entries.push({ id, version, file: name, size: bytes.length, sha256: createHash('sha256').update(bytes).digest('hex') });
};
if (mode === 'good') {
  add(CRL, '10990', `${CRL}_10990.crx3`, crl);
  add(PKI, '1863', `${PKI}_1863.crx3`, pki);
} else if (mode === 'tampered') {
  const bad = Buffer.from(crl);
  bad[bad.length - 100] ^= 0x01;
  add(CRL, '10990', `${CRL}_10990.crx3`, bad);
  add(PKI, '1863', `${PKI}_1863.crx3`, crl);
} else {
  throw new Error(`unknown mode ${mode}`);
}
const index = JSON.stringify({ format: 1, generated: new Date().toISOString(), components: entries }, null, 1);

createServer((req, res) => {
  const path = new URL(req.url, 'http://x').pathname;
  let status = 404;
  let body = 'not found';
  if (path === '/certdata/index.json') {
    status = 200;
    body = index;
  } else if (path.startsWith('/certdata/') && files.has(path.slice(10))) {
    status = 200;
    body = files.get(path.slice(10));
  }
  if (requestLog) appendFileSync(requestLog, `${req.method} ${path} ${status}\n`);
  res.writeHead(status, { 'Cache-Control': 'no-cache' });
  res.end(body);
}).listen(Number(port), '127.0.0.1', () => console.log(`certdata feed (${mode}) on 127.0.0.1:${port}`));
