// Covers: STH-* UI (VAULT_SPEC §9, §12.3–12.5, docs/bridge/vault.md): sizes and the "Deletes in" countdown text,
// lifetimes, stash.* reply validation, the default action of an item, its meta line, hiding expired items on the
// server clock, the footer button (badge text, accessible name, eager markup and layout classes, private windows,
// the event hook that runs before ui.ready), drops (what a DataTransfer carried, thumbnail sizes, two uploads at a
// time), the settings section's lifetime and cache choices, and the sidebar budget.
//
// Run with `npm test` (TypeScript transpiled in memory, tests/vault-load.mjs).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import { load } from './vault-load.mjs';

const f = await load('../src/components/stash/format.ts');
const m = await load('../src/components/stash/model.ts');
const MIN = 60_000;
const HOUR = 60 * MIN;
const DAY = 24 * HOUR;
const ID = (n) => `st${String(n).padStart(20, '0')}`;
const dev = { id: 'd', name: 'Mac', thisDevice: false };
const raw = (n, more = {}) => ({ id: ID(n), kind: 'text', title: '', text: 'hello\nworld', size: 11, createdMs: 0, expiresMs: DAY, device: dev, thumb: null, fileUrl: null, viewable: false, state: 'ready', ...more });

test('bytes: binary units with familiar labels', () => {
  assert.equal(f.bytes(0), '0 B');
  assert.equal(f.bytes(812), '812 B');
  assert.equal(f.bytes(2.4 * 1024 * 1024), '2.4 MB');
  assert.equal(f.bytes(24 * 1024 ** 3), '24 GB');
  assert.equal(f.bytes(9.97 * 1024), '10 KB');
  assert.equal(f.bytes(-5), '0 B');
});

test('"Deletes in" countdown (VAULT_SPEC §12.3)', () => {
  assert.deepEqual(f.deletesIn(30_000, 0), { text: 'Deleting…', soon: true, gone: false });
  assert.equal(f.deletesIn(0, 1).gone, true);
  assert.deepEqual(f.deletesIn(52 * MIN + 30_000, 0), { text: 'Deletes in 52m', soon: true, gone: false });
  assert.deepEqual(f.deletesIn(5 * HOUR + 59 * MIN, 0), { text: 'Deletes in 5h', soon: false, gone: false });
  assert.equal(f.deletesIn(3 * DAY + HOUR, 0).text, 'Deletes in 3d');
  assert.equal(f.deletesIn(HOUR, 0).text, 'Deletes in 1h');
  assert.equal(f.purgeIn(12 * DAY + 5, 0), 'Deletes in 12 days');
  assert.equal(f.purgeIn(DAY + 5, 0), 'Deletes tomorrow');
  assert.equal(f.purgeIn(5, 0), 'Deletes today');
});

test('lifetimes in words', () => {
  assert.equal(f.ttlLabel(3600), '1 hour');
  assert.equal(f.ttlLabel(86400), '24 hours');
  assert.equal(f.ttlLabel(604800), '7 days');
  assert.equal(f.ttlLabel(5400), '90 minutes');
  assert.equal(f.ttlLabel(600), '10 minutes');
  assert.equal(f.ttlShort(86400), '24 h');
  assert.equal(f.ttlShort(604800), '7 d');
  assert.equal(f.ttlShort(5400), '90 min');
  assert.equal(f.ago(10 * MIN, 10 * MIN + 30_000), 'just now');
  assert.equal(f.ago(0, 3 * HOUR), '3 h ago');
  assert.equal(f.ago(0, DAY + 1), 'yesterday');
});

test('parseStashItem drops malformed items and fills the title', () => {
  assert.equal(m.parseStashItem(raw(1)).title, 'hello');
  assert.equal(m.parseStashItem(raw(1, { id: 'x' })), null);
  assert.equal(m.parseStashItem(raw(1, { kind: 'video' })), null);
  assert.equal(m.parseStashItem(raw(2, { kind: 'link', url: 'javascript:alert(1)' })), null);
  const link = m.parseStashItem(raw(3, { kind: 'link', url: 'https://www.example.com/x', text: undefined }));
  assert.equal(link.title, 'https://www.example.com/x');
  assert.equal(link.text, undefined);
  const img = m.parseStashItem(raw(4, { kind: 'image', name: 'a.jpg', thumb: 'http://evil/x.png', fileUrl: 'veyra://vault-file/s/x/a.jpg', state: 'bogus', progress: 7 }));
  assert.equal(img.thumb, null);
  assert.equal(img.fileUrl, 'veyra://vault-file/s/x/a.jpg');
  assert.equal(img.state, 'ready');
  assert.equal(img.progress, 1);
  assert.equal(img.title, 'a.jpg');
});

test('stash.list / stash.status / stash.changed replies', () => {
  const l = m.parseStashList({ items: [raw(1), 'junk', raw(2, { id: 'bad' })], ttlSeconds: 'x', nowMs: 5 });
  assert.equal(l.items.length, 1);
  assert.equal(l.ttlSeconds, 86400);
  assert.equal(l.nowMs, 5);
  assert.throws(() => m.parseStashList({}));
  assert.deepEqual(m.parseStashStatus({ state: 'offline', count: 3, ttlSeconds: 3600, nextExpiryMs: 9, nowMs: 1 }), { state: 'offline', count: 3, ttlSeconds: 3600, nextExpiryMs: 9, nowMs: 1 });
  assert.equal(m.parseStashStatus({ state: '??' }).state, 'error');
  assert.deepEqual(m.parseStashChanged({ count: 4.7, nextExpiryMs: 2 }), { count: 5, nextExpiryMs: 2, ttlSeconds: 86400 });
  assert.equal(m.parseStashChanged(null), null);
});

test('default action, copy, meta line, live items and countdowns', () => {
  const p = (more) => m.parseStashItem(raw(1, more));
  assert.equal(m.defaultAction(p({ kind: 'link', url: 'https://a.test/' })), 'open');
  assert.equal(m.defaultAction(p({})), 'copy');
  assert.equal(m.defaultAction(p({ kind: 'image', viewable: true })), 'open');
  assert.equal(m.defaultAction(p({ kind: 'file', viewable: false })), 'download');
  assert.equal(m.defaultAction(p({ kind: 'file', state: 'uploading' })), 'none');
  assert.ok(!m.canCopy(p({ kind: 'file' })));
  assert.ok(m.canCopy(p({ kind: 'image' })));
  const now = Date.UTC(2026, 10, 27, 14, 30);
  const img = p({ kind: 'image', size: 2.4 * 1024 * 1024, createdMs: now - HOUR });
  assert.match(m.metaLine(img, now), /^2\.4 MB · Mac · \d{1,2}:\d{2}/);
  assert.match(m.metaLine(p({ kind: 'link', url: 'https://www.github.com/x', device: { ...dev, thisDevice: true } }), now), /^github\.com · This device · /);
  const items = [p({ expiresMs: 100 }), m.parseStashItem(raw(2, { expiresMs: 50 })), m.parseStashItem(raw(3, { state: 'uploading', expiresMs: 0 }))];
  assert.deepEqual(m.liveItems(items, 60).map((x) => x.id), [ID(1), ID(3)]);
  assert.equal(m.countdown(items[2], 60), null);
  assert.equal(m.countdown(items[0], 60).text, 'Deleting…');
  assert.equal(m.clearQuestion(4), 'Delete all 4 items?');
  assert.equal(m.clearQuestion(1), 'Delete the item?');
  assert.ok(m.looksLikeUrl(' https://a.test/x '));
  assert.ok(!m.looksLikeUrl('see https://a.test'));
});

test('the server clock advances with the monotonic clock, never the wall clock', () => {
  let mono = 1000;
  const c = m.serverClock(() => mono);
  c.set(5_000_000);
  mono += 30_000;
  assert.equal(c.now(), 5_030_000);
});

// ------------------------------------------------------------------ the footer button (VAULT_SPEC §12.4)

test('footer button: badge text and accessible name', async () => {
  const c = await load('../src/components/stash/control.ts', {
    '../../lib/store.svelte': 'export const onFeatureEvent = () => () => {};',
  });
  assert.equal(c.badgeText(0), '');
  assert.equal(c.badgeText(3), '3');
  assert.equal(c.badgeText(100), '99+');
  assert.equal(c.stashLabel(0), 'Stash');
  assert.equal(c.stashLabel(1), 'Stash, 1 item');
  assert.equal(c.stashLabel(3), 'Stash, 3 items');
});

test('footer layout: [lockup] [profile] [offline] … [stash] [ambient] [settings], Fold mark when narrow or offline', () => {
  const src = readFileSync(new URL('../src/components/Footer.svelte', import.meta.url), 'utf8');
  const order = ['class="lockup"', '<ProfileButton />', '<OfflineBadge />', '<button data-stash', '<AmbientButton />', 'aria-label="Settings"'].map((s) => src.indexOf(s));
  assert.ok(order.every((i) => i > 0), 'all parts present');
  assert.deepEqual([...order].sort((a, b) => a - b), order, 'in this order');
  // The full lockup and the footer's buttons need 259 px: under 263 px the Fold mark alone.
  assert.match(src, /@media \(max-width: 262px\) \{\s*\.footer > :global\(svg\) \{\s*width: 22px;/);
  // While the Offline pill shows (its lazy chunk): the Fold mark, which gives way when even the icon pill has no room.
  const pill = readFileSync(new URL('../src/components/OfflineIndicator.svelte', import.meta.url), 'utf8');
  assert.match(pill, /:global\(\.footer:has\(\.offline\) > svg\) \{\s*width: 22px;/);
  assert.match(pill, /:global\(\.footer:has\(\.offline\[data-fit='bare'\]\) > svg\) \{\s*display: none;/);
  assert.match(src, /preserveAspectRatio="xMinYMid slice"/);
  assert.match(src, /:global\(\[data-private\] \.footer \[data-stash\]\) \{\s*display: none;/);
  // The badge's first count arrives right after ui.ready: the listener is registered at module evaluation.
  assert.match(src, /<script module lang="ts">[\s\S]*onFeatureEvent\('stash\.changed'[\s\S]*import\('\.\/stash\/control'\)[\s\S]*<\/script>/);
  // Eager markup only: no blocks or state for the button.
  assert.doesNotMatch(src, /\{#if/);
  assert.match(src, /<button data-stash class="icon-button" type="button" aria-label="Stash"><Icon name="stash" \/><\/button>/);
  const rail = readFileSync(new URL('../src/styles/rail.css', import.meta.url), 'utf8');
  assert.match(rail, /:root\[data-rail\] \.footer \.actions \{\s*flex-direction: column;/, 'the rail stacks the Stash button with the footer actions');
});

test('the popover is a lazy chunk: only the markup and one listener are in the sidebar bundle', () => {
  const footer = readFileSync(new URL('../src/components/Footer.svelte', import.meta.url), 'utf8');
  assert.doesNotMatch(footer, /from '\.\/stash\//);
  const control = readFileSync(new URL('../src/components/stash/control.ts', import.meta.url), 'utf8');
  assert.match(control, /import\('\.\/open'\)/);
  assert.doesNotMatch(control, /from '\.\/(StashPopover|StashPanel|model|format)/);
  const pop = readFileSync(new URL('../src/components/stash/StashPopover.svelte', import.meta.url), 'utf8');
  assert.match(pop, /dismissible\(/, 'registers with lib/dismiss.ts (sidebar.popup: full width over the page from the rail)');
  const icons = readFileSync(new URL('../src/lib/icons.ts', import.meta.url), 'utf8');
  assert.doesNotMatch(icons, /VAULT_ICONS/, 'the vault icons live in their own module');
  const config = readFileSync(new URL('../vite.config.ts', import.meta.url), 'utf8');
  assert.match(config, /page === 'index'\s*\?\s*\{ js: 96 \* 1024, css: 22 \* 1024 \}/, 'sidebar budget unchanged');
});

// ------------------------------------------------------------------ drops and thumbnails

test('drops: what a DataTransfer carried, internal moves, thumbnail sizes, two at a time', async () => {
  const u = await load('../src/components/stash/upload.ts');
  const dt = (data, files = []) => ({ files, items: [], types: Object.keys(data).concat(files.length ? ['Files'] : []), getData: (k) => data[k] ?? '' });
  const g = u.grab(dt({ 'text/uri-list': '# comment\nhttps://a.test/x\r\nhttps://b.test', 'text/plain': 'https://a.test/x' }));
  assert.equal(g.url, 'https://a.test/x');
  assert.equal(g.text, '');
  assert.equal(u.grab(dt({ 'text/plain': ' some text ' })).text, 'some text');
  assert.deepEqual(u.grab(dt({ [u.VAULT_MIME]: `${'a'.repeat(22)},bad` })).internal, ['a'.repeat(22)]);
  assert.equal(u.grab(null).files.length, 0);
  assert.ok(u.isExternalDrag(dt({ 'text/plain': 'x' })));
  assert.ok(!u.isExternalDrag(dt({ [u.VAULT_MIME]: 'x' })));
  assert.deepEqual(u.fit(4000, 3000), [320, 240]);
  assert.deepEqual(u.fit(100, 50), [100, 50]);
  assert.deepEqual(u.fit(0, 10), [0, 0]);
  let running = 0;
  let peak = 0;
  const job = (v) => async () => {
    peak = Math.max(peak, ++running);
    await new Promise((r) => setTimeout(r, 5));
    running--;
    if (v === 3) throw new Error('x');
    return v;
  };
  const r = await u.limited([1, 2, 3, 4, 5].map(job), 2);
  assert.equal(peak, 2);
  assert.deepEqual(r.map((x) => x.status), ['fulfilled', 'fulfilled', 'rejected', 'fulfilled', 'fulfilled']);
});

// ------------------------------------------------------------------ settings (VAULT_SPEC §12.5)

test('settings: lifetime presets, the custom range and cache choices', async () => {
  const v = await load('../src/pages/settings/vaultApi.ts', { './api': 'export const api = { call: async () => ({}) }; export const isMock = false;' });
  assert.deepEqual(v.TTL_PRESETS.map(([s]) => s), [3600, 86400, 604800]);
  assert.equal(v.customSeconds(10, 60), 600);
  assert.equal(v.customSeconds(9, 60), null);
  assert.equal(v.customSeconds(30, 86400), 2592000);
  assert.equal(v.customSeconds(31, 86400), null);
  assert.equal(v.customSeconds(1.5, 3600), 5400);
  assert.deepEqual(v.splitTtl(86400), { amount: 1, unit: 86400 });
  assert.deepEqual(v.splitTtl(5400), { amount: 90, unit: 60 });
  assert.deepEqual(v.CACHE_CHOICES.map(([b]) => b), [268435456, 536870912, 2147483648, 8589934592]);
  const sections = await load('../src/pages/settings/sections.ts');
  const ids = sections.matchIds(sections.searchWords('stash lifetime'));
  assert.ok(ids.has('vault') && ids.has('stash-lifetime'));
  assert.equal(sections.resolveHash('#vault').section.title, 'Vault & Stash');
});
