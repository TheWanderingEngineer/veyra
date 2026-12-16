// Covers: PWD-002..PWD-006 UI data layer (docs/bridge/passwords.md): validation of every passwords.* reply and event
// the settings page and the sidebar read (src/pages/settings/passwordsModel.ts, re-exported by passwordsApi.ts;
// src/components/passwords/model.ts), the list helpers (grouping by site, search and health filters, health
// counts), typed-site normalization, the import summary, and the settings registry entry.
//
// Run with `npm test` (the TypeScript sources are transpiled in memory with the typescript package).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const load = async (path) => {
  const source = readFileSync(new URL(path, import.meta.url), 'utf8');
  const js = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022, verbatimModuleSyntax: true },
  }).outputText;
  return import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);
};

const m = await load('../src/pages/settings/passwordsModel.ts');
const side = await load('../src/components/passwords/model.ts');

const ID = (n) => n.toString(16).padStart(32, '0');
const entry = (o = {}) => ({
  id: ID(1),
  origin: 'https://example.com',
  host: 'example.com',
  username: 'alice',
  createdMs: 1_700_000_000_000,
  modifiedMs: 1_700_000_100_000,
  usedMs: 0,
  timesUsed: 0,
  hasNotes: false,
  weak: false,
  reused: false,
  ...o,
});

test('status: valid reply, defaults and rejects', () => {
  const s = m.parseStatus({
    state: 'ok', count: 3, neverCount: 1, offerToSave: false, generatorLength: 24, generatorSymbols: false,
    reauth: 'windows', reauthUntilMs: 5, reauthGraceMinutes: 15,
  });
  assert.deepEqual(s, {
    state: 'ok', count: 3, neverCount: 1, offerToSave: false, generatorLength: 24, generatorSymbols: false,
    reauth: 'windows', reauthUntilMs: 5, reauthGraceMinutes: 15,
  });
  const d = m.parseStatus({ state: 'locked', count: -1, generatorLength: 200, reauth: 'linux' });
  assert.equal(d.state, 'locked');
  assert.equal(d.count, 0);
  assert.equal(d.generatorLength, 20, 'out of range length: the default');
  assert.equal(d.offerToSave, true);
  assert.equal(d.generatorSymbols, true);
  assert.equal(d.reauth, 'none');
  assert.equal(d.reauthGraceMinutes, 5, 'OSM-004: the default "Ask again after"');
  for (const bad of [0, 2, 10, 60, '5', null]) assert.equal(m.parseStatus({ state: 'ok', reauthGraceMinutes: bad }).reauthGraceMinutes, 5);
  assert.deepEqual(m.GRACE_OPTIONS.map(([v]) => v), [1, 5, 15]);
  for (const bad of [null, [], 'ok', {}, { state: 'open' }]) assert.throws(() => m.parseStatus(bad));
});

test('entries: validated one by one, duplicates and malformed ones dropped', () => {
  const list = m.parseList({
    entries: [
      entry(),
      entry(), // duplicate id
      entry({ id: 'XYZ' }), // not an EntryId
      entry({ id: ID(2), origin: 'javascript:alert(1)' }),
      entry({ id: ID(3), origin: 'https://example.com/path' }), // an origin has no path
      entry({ id: ID(4), host: '' }),
      entry({ id: ID(5), origin: 'http://localhost:8080', host: 'localhost:8080', username: 7, weak: 'yes', reused: true, timesUsed: 2.5 }),
      null,
      'x',
    ],
  });
  assert.deepEqual(list.map((e) => e.id), [ID(1), ID(5)]);
  const local = list[1];
  assert.equal(local.username, '', 'a non-string username is empty');
  assert.equal(local.weak, false, 'only true counts');
  assert.equal(local.reused, true);
  assert.equal(local.timesUsed, 0);
  assert.throws(() => m.parseList({}));
  assert.throws(() => m.parseList({ entries: 'no' }));
  assert.equal(m.parseEntryReply(entry()).id, ID(1));
  assert.throws(() => m.parseEntryReply({ ok: true }));
  assert.equal(m.isEntryId(ID(9)), true);
  assert.equal(m.isEntryId(ID(9).toUpperCase().replace(/0/g, 'A')), false);
});

test('reveal: the id must match; history cleaned', () => {
  const r = m.parseRevealed(
    { id: ID(1), password: 'pw', notes: 'n', history: [{ password: 'old', replacedMs: 10 }, { password: '' }, { password: 3 }, 'x'] },
    ID(1),
  );
  assert.deepEqual(r, { id: ID(1), password: 'pw', notes: 'n', history: [{ password: 'old', replacedMs: 10 }] });
  assert.throws(() => m.parseRevealed({ id: ID(2), password: 'pw' }, ID(1)), 'a reply for another entry');
  assert.throws(() => m.parseRevealed({ id: ID(1) }, ID(1)));
  assert.throws(() => m.parseRevealed({ id: ID(1), password: 'x'.repeat(1025) }, ID(1)));
  assert.deepEqual(m.parseRevealed({ id: ID(1), password: '' }, ID(1)).history, []);
});

test('import, export, cancelled dialogs, generate, copy, never list, clearAll', () => {
  assert.equal(m.parseImport({ cancelled: true }), null);
  assert.deepEqual(m.parseImport({ added: 2, updated: 1, skipped: 0, failed: 1, format: 'bitwarden' }), {
    added: 2, updated: 1, skipped: 0, failed: 1, format: 'bitwarden',
  });
  assert.equal(m.parseImport({ added: 0, format: 'lastpass' }).format, 'generic');
  assert.throws(() => m.parseImport({ ok: true }));
  assert.equal(m.parseExport({ cancelled: true }), null);
  assert.equal(m.parseExport({ ok: true, count: 12 }), 12);
  assert.throws(() => m.parseExport({ count: 12 }));
  assert.equal(m.parseGenerated({ password: 'Abcdefgh1!' }), 'Abcdefgh1!');
  for (const bad of [{ password: 'short' }, { password: 'has space in it' }, { password: 'ünïcödé-pass' }, {}]) {
    assert.throws(() => m.parseGenerated(bad));
  }
  assert.equal(m.parseCopy({ ok: true, clearMs: 30000 }), 30000);
  assert.equal(m.parseCopy({ ok: true }), 30000, 'default');
  assert.throws(() => m.parseCopy({ clearMs: 1 }));
  assert.deepEqual(m.parseNever({ origins: ['https://a.example', '', 5, 'x'.repeat(3000)] }), ['https://a.example']);
  assert.throws(() => m.parseNever({}));
  assert.equal(m.parseCleared({ deleted: 4 }), 4);
  assert.throws(() => m.parseCleared({ ok: true }));
});

test('groupBySite: alphabetical without www., usernames in order, one group per host', () => {
  const groups = m.groupBySite([
    entry({ id: ID(1), host: 'www.zeta.example', origin: 'https://www.zeta.example', username: 'b' }),
    entry({ id: ID(2), host: 'alpha.example', origin: 'https://alpha.example', username: 'z' }),
    entry({ id: ID(3), host: 'alpha.example', origin: 'https://alpha.example', username: 'a' }),
    entry({ id: ID(4), host: 'beta.example', origin: 'http://beta.example', username: '' }),
    entry({ id: ID(5), host: 'Alpha.example', origin: 'https://alpha.example', username: 'm' }),
  ]);
  assert.deepEqual(groups.map((g) => g.host), ['alpha.example', 'beta.example', 'www.zeta.example']);
  assert.deepEqual(groups[0].entries.map((e) => e.username), ['a', 'm', 'z']);
  assert.deepEqual(m.groupBySite([]), []);
});

test('filterEntries: every word in host, origin or username; health filters', () => {
  const list = [
    entry({ id: ID(1), host: 'github.com', origin: 'https://github.com', username: 'octo', weak: true }),
    entry({ id: ID(2), host: 'github.com', origin: 'https://github.com', username: 'work@corp.example', reused: true }),
    entry({ id: ID(3), host: 'mail.corp.example', origin: 'https://mail.corp.example', username: 'me', weak: true, reused: true }),
  ];
  const ids = (l) => l.map((e) => e.id);
  assert.deepEqual(ids(m.filterEntries(list, '')), [ID(1), ID(2), ID(3)]);
  assert.deepEqual(ids(m.filterEntries(list, 'GITHUB')), [ID(1), ID(2)]);
  assert.deepEqual(ids(m.filterEntries(list, 'github corp')), [ID(2)]);
  assert.deepEqual(ids(m.filterEntries(list, 'corp')), [ID(2), ID(3)]);
  assert.deepEqual(ids(m.filterEntries(list, '', 'weak')), [ID(1), ID(3)]);
  assert.deepEqual(ids(m.filterEntries(list, '', 'reused')), [ID(2), ID(3)]);
  assert.deepEqual(ids(m.filterEntries(list, 'github', 'reused')), [ID(2)]);
  assert.deepEqual(ids(m.filterEntries(list, 'nothing')), []);
});

test('healthOf: weak, reused and at-risk counts', () => {
  assert.deepEqual(m.healthOf([]), { weak: 0, reused: 0, atRisk: 0 });
  assert.deepEqual(
    m.healthOf([entry({ weak: true }), entry({ reused: true }), entry({ weak: true, reused: true }), entry()]),
    { weak: 2, reused: 2, atRisk: 3 },
  );
});

test('normalizeUrl: https:// for a bare site, other input as typed', () => {
  assert.equal(m.normalizeUrl(' example.com '), 'https://example.com');
  assert.equal(m.normalizeUrl('example.com/login'), 'https://example.com/login');
  assert.equal(m.normalizeUrl('localhost:8080'), 'https://localhost:8080');
  assert.equal(m.normalizeUrl('http://intranet.local'), 'http://intranet.local');
  assert.equal(m.normalizeUrl('HTTPS://A.example'), 'HTTPS://A.example');
  assert.equal(m.normalizeUrl('ftp://files.example'), 'ftp://files.example', 'the browser rejects it (400)');
  assert.equal(m.normalizeUrl('   '), '');
});

test('importSummary and codeOf', () => {
  assert.equal(
    m.importSummary({ added: 12, updated: 3, skipped: 1, failed: 0, format: 'chrome' }),
    'Imported from a Chrome file: 12 added, 3 updated, 1 skipped (already saved).',
  );
  assert.equal(m.importSummary({ added: 0, updated: 0, skipped: 0, failed: 2, format: 'generic' }), 'Imported from a CSV file: 2 could not be read.');
  assert.equal(m.importSummary({ added: 0, updated: 0, skipped: 0, failed: 0, format: 'safari' }), 'Nothing to import in a Safari file.');
  assert.equal(m.codeOf(Object.assign(new Error('x'), { code: 401 })), 401);
  assert.equal(m.codeOf({ code: 409 }), 409);
  assert.equal(m.codeOf(new Error('x')), 0);
  assert.equal(m.codeOf(null), 0);
});

test('sidebar: forTab reply and passwords.field event', () => {
  const t = side.parseTab({
    tabId: 4,
    applicable: true,
    origin: 'https://www.example.com',
    field: 'new',
    private: true,
    accounts: [
      { id: ID(2), username: 'other', host: 'login.example.com', exact: false },
      { id: ID(1), username: 'alice', host: 'www.example.com', exact: true },
      { id: 'bad', username: 'x', host: 'x' },
      null,
    ],
  });
  assert.equal(t.host, 'www.example.com');
  assert.equal(t.field, 'new');
  assert.equal(t.private, true);
  assert.deepEqual(t.accounts.map((a) => a.username), ['alice', 'other'], 'exact-origin logins first');
  const off = side.parseTab({ tabId: 1, applicable: true, origin: 'veyra://settings', accounts: 'x' });
  assert.equal(off.applicable, false, 'not an http(s) origin');
  assert.deepEqual(off.accounts, []);
  assert.equal(off.field, 'none');
  assert.equal(side.parseTab({ applicable: true }), null);
  assert.equal(side.parseTab(null), null);
  assert.equal(t.step, '');
  assert.equal(t.preselect, '');
  assert.deepEqual(side.parseFieldEvent({ tabId: 3, field: 'login', accounts: 2 }), {
    tabId: 3,
    field: 'login',
    accounts: 2,
    filled: false,
    preselect: '',
  });
  assert.deepEqual(side.parseFieldEvent({ tabId: 3, field: 'bogus', accounts: -1, filled: 'yes', preselect: 'x' }), {
    tabId: 3,
    field: 'none',
    accounts: 0,
    filled: false,
    preselect: '',
  });
  assert.equal(side.parseFieldEvent({ field: 'login' }), null);
  assert.equal(side.parseFieldEvent({ tabId: 3, field: 'login', accounts: 1, filled: true, preselect: ID(1) }).filled, true);
});

test('sidebar: identifier-first sign-ins (step, the account picked on the first step listed first)', () => {
  const t = side.parseTab({
    tabId: 5,
    applicable: true,
    origin: 'https://accounts.example.com',
    field: 'login',
    step: 'identifier',
    preselect: ID(3),
    accounts: [
      { id: ID(1), username: 'alice', host: 'accounts.example.com', exact: true },
      { id: ID(2), username: 'other', host: 'www.example.com', exact: false },
      { id: ID(3), username: 'you@example.com', host: 'accounts.example.com', exact: true },
    ],
  });
  assert.equal(t.step, 'identifier');
  assert.equal(t.preselect, ID(3));
  assert.deepEqual(t.accounts.map((a) => a.username), ['you@example.com', 'alice', 'other']);
  // A preselect that is not one of the accounts (or malformed) is dropped; unknown steps too.
  const u = side.parseTab({ tabId: 5, applicable: true, origin: 'https://a.example', step: 'other', preselect: ID(9), accounts: [] });
  assert.equal(u.preselect, '');
  assert.equal(u.step, '');
});

test('settings registry: the Passwords section after Privacy, with its deep links', async () => {
  const src = readFileSync(new URL('../src/pages/settings/sections.ts', import.meta.url), 'utf8');
  const js = ts.transpileModule(src, { compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022, verbatimModuleSyntax: true } }).outputText;
  const { SECTIONS, resolveHash } = await import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);
  const ids = SECTIONS.map((s) => s.id);
  assert.equal(ids.indexOf('passwords'), ids.indexOf('privacy') + 1);
  for (const id of ['passwords-list', 'passwords-offer', 'passwords-generator', 'passwords-never', 'passwords-health', 'passwords-import', 'passwords-export']) {
    assert.deepEqual(resolveHash(`#${id}`).section.id, 'passwords', id);
  }
});
