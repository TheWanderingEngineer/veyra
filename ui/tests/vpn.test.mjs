// Covers: VPN-001 (zip import in the page, reply validation), VPN-009/VPN-010 (flags, country names, state text),
// VPN-004 (the error page's "vpn" kind), SEC-022 (the "dns" page's secure DNS hints).
//
// Run with `npm test`.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import { deflateRawSync } from 'node:zlib';
import ts from 'typescript';

const load = async (path) => {
  const source = readFileSync(new URL(path, import.meta.url), 'utf8');
  const js = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 },
  }).outputText;
  return import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);
};

const model = await load('../src/lib/vpn/model.ts');
const flags = await load('../src/lib/vpn/flags.ts');
const countries = await load('../src/lib/vpn/countries.ts');
const errors = await load('../src/pages/error/model.ts');

// A zip with the given entries ([name, text, deflate?]).
function zip(entries) {
  const locals = [];
  const centrals = [];
  let offset = 0;
  for (const [name, text, deflate] of entries) {
    const plain = Buffer.from(text);
    const body = deflate ? deflateRawSync(plain) : plain;
    const n = Buffer.from(name);
    const local = Buffer.alloc(30);
    local.writeUInt32LE(0x04034b50, 0);
    local.writeUInt16LE(deflate ? 8 : 0, 8);
    local.writeUInt32LE(body.length, 18);
    local.writeUInt32LE(plain.length, 22);
    local.writeUInt16LE(n.length, 26);
    const central = Buffer.alloc(46);
    central.writeUInt32LE(0x02014b50, 0);
    central.writeUInt16LE(deflate ? 8 : 0, 10);
    central.writeUInt32LE(body.length, 20);
    central.writeUInt32LE(plain.length, 24);
    central.writeUInt16LE(n.length, 28);
    central.writeUInt32LE(offset, 42);
    locals.push(local, n, body);
    centrals.push(central, n);
    offset += 30 + n.length + body.length;
  }
  const cd = Buffer.concat(centrals);
  const end = Buffer.alloc(22);
  end.writeUInt32LE(0x06054b50, 0);
  end.writeUInt16LE(entries.length, 8);
  end.writeUInt16LE(entries.length, 10);
  end.writeUInt32LE(cd.length, 12);
  end.writeUInt32LE(offset, 16);
  return new Uint8Array(Buffer.concat([...locals, cd, end]));
}

test('opens .conf files of a zip (stored and deflated), skips the rest', async () => {
  const z = zip([
    ['mullvad/se-sto-wg-001.conf', '[Interface]\nA = 1\n', false],
    ['mullvad/de-fra-wg-002.conf', '[Interface]\nB = 2\n'.repeat(50), true],
    ['readme.txt', 'hello', false],
    ['__MACOSX/._x.conf', 'junk', false],
  ]);
  const out = await model.unzipConfs(z);
  assert.deepEqual(
    out.map((e) => e.name),
    ['se-sto-wg-001.conf', 'de-fra-wg-002.conf'],
  );
  assert.equal(out[1].text, '[Interface]\nB = 2\n'.repeat(50));
  await assert.rejects(model.unzipConfs(new Uint8Array(40)), /zip/);
});

test('validates bridge replies', () => {
  const s = model.parseStatus({
    enabled: true,
    scope: 'bogus',
    available: true,
    count: 2,
    normal: { on: true, state: 'connected', location: '0123456789abcdef', country: 'se', rtt: 21, rx: -5, error: 7 },
    private: { on: false, state: 'weird' },
    here: 'private',
  });
  assert.equal(s.scope, 'normal');
  assert.equal(s.normal.country, '');
  assert.equal(s.normal.rx, 0);
  assert.equal(s.normal.error, '');
  assert.equal(s.private.state, 'off');
  assert.equal(model.mine(s), s.private);
  assert.throws(() => model.parseStatus(null));
  const l = model.parseList({ locations: [{ id: 'bad' }, { id: '0123456789abcdef', name: 'X', country: 'SE', addresses: ['10.0.0.2/32', 5] }] });
  assert.equal(l.locations.length, 1);
  assert.deepEqual(l.locations[0].addresses, ['10.0.0.2/32']);
});

test('state and place texts', () => {
  const t = { state: 'reconnecting' };
  assert.equal(model.stateText(t), 'Reconnecting…');
  assert.equal(model.placeText('SE', 'Stockholm', 'x', countries.countryName), 'Stockholm, Sweden');
  assert.equal(model.placeText('', '', 'My server', countries.countryName), 'My server');
  assert.equal(model.bytesText(512), '512 B');
  assert.equal(model.bytesText(1536), '1.5 KB');
  assert.equal(model.bytesText(5 * 1024 * 1024 * 1024), '5.0 GB');
  assert.equal(model.durationText(3_725_000), '1 h 2 min');
});

test('country names and codes', () => {
  assert.equal(countries.COUNTRY_CODES.length, 250);
  assert.ok(countries.COUNTRY_CODES.every((c) => /^[A-Z]{2}$/.test(c)));
  assert.equal(new Set(countries.COUNTRY_CODES).size, countries.COUNTRY_CODES.length);
  assert.equal(countries.countryName('NL'), 'Netherlands');
  assert.equal(countries.countryName('XK'), 'Kosovo');
  assert.equal(countries.countryName('nl'), '');
});

test('every flag draws (no NaN, inside its box) and only for real country codes', () => {
  for (const code of flags.FLAG_CODES) {
    assert.ok(countries.COUNTRY_CODES.includes(code), code);
    const shapes = flags.flagShapes(code);
    assert.ok(shapes && shapes.length > 0, code);
    for (const s of shapes) {
      assert.ok(!/NaN|undefined|Infinity/.test(s.d), `${code}: ${s.d.slice(0, 80)}`);
      assert.ok(s.fill || s.stroke, code);
      for (const c of [s.fill, s.stroke].filter(Boolean)) assert.match(c, /^(#[0-9a-f]{3}|#[0-9a-f]{6}|none)$/i, code);
    }
  }
  assert.ok(flags.FLAG_CODES.length >= 90);
  assert.equal(flags.flagShapes('ZZ'), null);
});

test('the error page knows the VPN kind', () => {
  const info = errors.parseErrorInfo('?kind=vpn&code=-130&name=ERR_PROXY_CONNECTION_FAILED&url=https%3A%2F%2Fexample.com%2F');
  assert.equal(info.kind, 'vpn');
  const copy = errors.copyFor(info);
  assert.match(copy.heading, /VPN/);
  assert.equal(copy.title, 'example.com');
  const failed = errors.vpnFailedCopy(copy, 'The keys are missing.');
  assert.match(failed.heading, /can't connect/);
  assert.match(failed.hint, /^The keys are missing\. /);
});

// SEC-022: the "dns" page's secure DNS explanations (privacy.dnsCheck).
test('error page: secure DNS hints', () => {
  const info = errors.parseErrorInfo('?kind=dns&code=-105&name=ERR_NAME_NOT_RESOLVED&url=https%3A%2F%2Fexample.com%2F');
  const base = errors.copyFor(info);
  assert.deepEqual(errors.parseDnsCheck({ mode: 'secure', provider: 'Quad9', hint: 'unreachable' }),
    { hint: 'unreachable', provider: 'Quad9' });
  // Not secure mode, junk or missing replies: nothing to add.
  assert.equal(errors.parseDnsCheck({ mode: 'automatic', provider: 'Quad9', hint: 'unreachable' }).hint, 'none');
  assert.equal(errors.parseDnsCheck(null).hint, 'none');
  assert.equal(errors.parseDnsCheck({ mode: 'secure', hint: '<b>' }).hint, 'none');
  assert.equal(errors.parseDnsCheck({ mode: 'secure', hint: 'none', provider: 'x\u0000' }).provider, 'your DNS provider');
  const down = errors.secureDnsCopy(base, { hint: 'unreachable', provider: 'Quad9' });
  assert.equal(down.heading, 'Secure DNS (Quad9) could not be reached');
  assert.match(down.hint, /sign-in page/);
  assert.match(down.hint, /never switches to unprotected DNS/);
  assert.deepEqual(errors.explanationParts(down, info).host, 'example.com');
  const lan = errors.secureDnsCopy(base, { hint: 'privateName', provider: 'Quad9' });
  assert.equal(lan.heading, base.heading);
  assert.match(lan.hint, /IP address/);
  assert.equal(errors.secureDnsCopy(base, { hint: 'none', provider: 'Quad9' }), null);
});
