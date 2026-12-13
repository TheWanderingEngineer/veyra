// Tests of fetch-certdata.mjs (PRIV-004). Offline: Google's update server is replaced by the genuine component
// files in tests/fixtures/certdata of the Veyra repo.
//   node --test server/veyra-feed/certdata/
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { existsSync, mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { COMPONENTS, checkComponentFile, compareVersions, crxIdFromKeyHash, refresh, verifyCrx3 } from './fetch-certdata.mjs';

const fixtures = join(dirname(fileURLToPath(import.meta.url)), '..', '..', '..', 'tests', 'fixtures', 'certdata');
const CRL = COMPONENTS[0];
const PKI = COMPONENTS[1];
const crl = readFileSync(join(fixtures, `${CRL.id}_10990.crx3`));
const pki = readFileSync(join(fixtures, `${PKI.id}_1863.crx3`));

// A stand-in for Google: |files| maps component ID -> bytes (or an Error to throw).
const upstream = (files) => async (url) => {
  const id = /id%3D([a-p]{32})/.exec(url)[1];
  const f = files[id];
  if (f instanceof Error) throw f;
  return f;
};
const tempOut = () => mkdtempSync(join(tmpdir(), 'veyra-certdata-'));
const readIndex = (out) => JSON.parse(readFileSync(join(out, 'index.json'), 'utf8'));

test('component IDs come from the pinned key hashes', () => {
  assert.equal(crxIdFromKeyHash(CRL.keyHash), CRL.id);
  assert.equal(crxIdFromKeyHash(PKI.keyHash), PKI.id);
});

test('genuine files verify; changed bytes and other components do not', () => {
  assert.equal(checkComponentFile(crl, CRL), '10990');
  assert.equal(checkComponentFile(pki, PKI), '1863');
  // Archive bytes, the signed component ID, the component key's signature, the magic and header size. (The
  // publisher proofs Google adds are not part of what Veyra checks: changing them changes nothing installed.)
  const signedId = crl.indexOf(Buffer.from(CRL.keyHash, 'hex').subarray(0, 16));
  const keyAt = [...Array(crl.length).keys()].find((i) => crl[i] === 0x30 && crl[i + 1] === 0x82 &&
    createHash('sha256').update(crl.subarray(i, i + 294)).digest('hex') === CRL.keyHash);
  assert.ok(signedId > 0 && keyAt > 0);
  for (const at of [crl.length - 1, crl.length - 30000, crl.length - 37277, signedId + 3, keyAt + 294 + 20, 0, 4, 8]) {
    const bad = Buffer.from(crl);
    bad[at] ^= 1;
    assert.throws(() => verifyCrx3(bad, CRL.keyHash), `byte ${at}`);
  }
  assert.throws(() => verifyCrx3(crl, PKI.keyHash), /signed for another component/);
  assert.throws(() => verifyCrx3(Buffer.from('Cr24'), CRL.keyHash));
  assert.throws(() => checkComponentFile(pki, { ...PKI, maxSize: 1000 }), /too large/);
});

test('versions compare numerically', () => {
  assert.equal(compareVersions('10990', '9999'), 1);
  assert.equal(compareVersions('1', '1.0.0.0'), 0);
  assert.equal(compareVersions('1.0.0.0', '1.0.0.1'), -1);
});

test('publishes both files and an index Veyra accepts', async () => {
  const out = tempOut();
  try {
    const r = await refresh({ out, get: upstream({ [CRL.id]: crl, [PKI.id]: pki }), now: new Date('2026-12-13T22:00:00Z') });
    assert.equal(r.ok, true, r.log.join('\n'));
    const index = readIndex(out);
    assert.equal(index.format, 1);
    assert.equal(index.generated, '2026-12-13T22:00:00.000Z');
    assert.deepEqual(index.components.map((c) => [c.id, c.version, c.file, c.size]), [
      [CRL.id, '10990', `${CRL.id}_10990.crx3`, crl.length],
      [PKI.id, '1863', `${PKI.id}_1863.crx3`, pki.length],
    ]);
    assert.equal(index.components[0].sha256, createHash('sha256').update(crl).digest('hex'));
    assert.deepEqual(readFileSync(join(out, `${CRL.id}_10990.crx3`)), crl);
    // A second run with the same files changes nothing but the time.
    const again = await refresh({ out, get: upstream({ [CRL.id]: crl, [PKI.id]: pki }) });
    assert.equal(again.ok, true);
    assert.match(again.log[0], /unchanged/);
  } finally {
    rmSync(out, { recursive: true, force: true });
  }
});

test('a bad or failed download keeps the published entry and reports failure', async () => {
  const out = tempOut();
  try {
    await refresh({ out, get: upstream({ [CRL.id]: crl, [PKI.id]: pki }) });
    const bad = Buffer.from(crl);
    bad[bad.length - 5] ^= 1;
    const r = await refresh({ out, get: upstream({ [CRL.id]: bad, [PKI.id]: new Error('HTTP 503') }) });
    assert.equal(r.ok, false);
    assert.match(r.log[0], /CRLSet: NOT refreshed: bad signature \(keeping 10990\)/);
    assert.match(r.log[1], /PKI Metadata: NOT refreshed: HTTP 503 \(keeping 1863\)/);
    const index = readIndex(out);
    assert.deepEqual(index.components.map((c) => c.version), ['10990', '1863']);
    assert.deepEqual(readFileSync(join(out, `${CRL.id}_10990.crx3`)), crl);  // Not replaced by the bad bytes.
    // Another component's file is refused too.
    const swapped = await refresh({ out, get: upstream({ [CRL.id]: pki, [PKI.id]: crl }) });
    assert.equal(swapped.ok, false);
    assert.match(swapped.log[0], /signed for another component/);
  } finally {
    rmSync(out, { recursive: true, force: true });
  }
});

test('an older version than the published one is refused (no rollback)', async () => {
  const out = tempOut();
  try {
    await refresh({ out, get: upstream({ [CRL.id]: crl, [PKI.id]: pki }) });
    const index = readIndex(out);
    index.components[0].version = '20000';  // Pretend 20000 was published before.
    const newer = `${CRL.id}_20000.crx3`;
    index.components[0].file = newer;
    writeFileSync(join(out, newer), crl);
    writeFileSync(join(out, 'index.json'), JSON.stringify(index));
    const r = await refresh({ out, get: upstream({ [CRL.id]: crl, [PKI.id]: pki }) });
    assert.equal(r.ok, false);
    assert.match(r.log[0], /older than the published 20000/);
    assert.equal(readIndex(out).components[0].version, '20000');
  } finally {
    rmSync(out, { recursive: true, force: true });
  }
});

test('old files are pruned, the one before the current stays', async () => {
  const out = tempOut();
  try {
    writeFileSync(join(out, `${CRL.id}_10000.crx3`), 'old');
    writeFileSync(join(out, `${CRL.id}_10500.crx3`), 'older but listed');
    writeFileSync(join(out, 'index.json'), JSON.stringify({ format: 1, components: [
      { id: CRL.id, version: '10500', file: `${CRL.id}_10500.crx3`, size: 16, sha256: '00' }] }));
    writeFileSync(join(out, 'README.txt'), 'not ours');
    const r = await refresh({ out, get: upstream({ [CRL.id]: crl, [PKI.id]: pki }) });
    assert.equal(r.ok, true, r.log.join('\n'));
    const names = readdirSync(out).sort();
    assert.ok(!names.includes(`${CRL.id}_10000.crx3`), names.join(','));
    assert.ok(names.includes(`${CRL.id}_10500.crx3`));
    assert.ok(names.includes(`${CRL.id}_10990.crx3`));
    assert.ok(names.includes('README.txt'));
    assert.ok(!names.some((n) => n.includes('.tmp-')));
    assert.ok(existsSync(join(out, 'index.json')));
  } finally {
    rmSync(out, { recursive: true, force: true });
  }
});
