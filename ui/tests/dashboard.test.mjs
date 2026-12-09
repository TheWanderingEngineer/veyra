// Covers: WRK-005 (the Dashboard page): grid layout math (move, swap, resize, float-up, narrow reflow, keys), the
// document schema (validation of stored data, settings per kind, starter layouts), reading values (JSON paths,
// numbers as pages write them, change rules, a picked element's selector), feeds (RSS 2.0, RSS 1.0, Atom with
// YouTube's media group, JSON Feed, feed discovery, the forgiving XML reader) and the fixed services' answers
// (Open-Meteo, Frankfurter, Coinbase).
//
// Run with `npm test` (the TypeScript sources are transpiled in memory; tests/vault-load.mjs).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { load } from './vault-load.mjs';

const grid = await load('../src/pages/dashboard/grid.ts');
const arrange = await load('../src/pages/dashboard/arrange.ts');
const model = await load('../src/pages/dashboard/model.ts');
const schema = await load('../src/pages/dashboard/schema.ts');
const starters = await load('../src/pages/dashboard/starters.ts');
const extract = await load('../src/pages/dashboard/extract.ts');
const feed = await load('../src/pages/dashboard/feed.ts');
const services = await load('../src/pages/dashboard/services.ts');

const B = (id, x, y, w, h) => ({ id, x, y, w, h });
const at = (boxes, id) => {
  const b = boxes.find((x) => x.id === id);
  return `${b.x},${b.y} ${b.w}x${b.h}`;
};

// ---------------------------------------------------------------- grid

test('grid: collisions, the first free spot, the bottom row', () => {
  assert.equal(grid.collides(B('a', 0, 0, 2, 2), B('b', 1, 1, 2, 2)), true);
  assert.equal(grid.collides(B('a', 0, 0, 2, 2), B('b', 2, 0, 2, 2)), false);
  assert.equal(grid.collides(B('a', 0, 0, 2, 2), B('a', 0, 0, 2, 2)), false, 'a box does not collide with itself');
  const boxes = [B('a', 0, 0, 6, 2), B('b', 6, 0, 3, 2)];
  assert.deepEqual(grid.findSpot(boxes, 3, 2), { x: 9, y: 0 });
  assert.deepEqual(grid.findSpot(boxes, 4, 2), { x: 0, y: 2 });
  assert.equal(grid.bottom(boxes), 2);
  assert.equal(grid.bottom([]), 0);
});

test('grid: pixels, columns per width, snapping', () => {
  const m = grid.metrics(1200, 12);
  assert.equal(m.gap, 14);
  assert.equal(Math.round(m.colW * 12 + 11 * 14), 1200);
  const p = grid.toPixels(B('a', 1, 2, 3, 2), m);
  assert.equal(p.top, 2 * (72 + 14));
  assert.equal(p.height, 72 * 2 + 14);
  assert.equal(Math.round(p.left), Math.round(m.colW + 14));
  assert.equal(grid.columnsFor(1000), 12);
  assert.equal(grid.columnsFor(600), 6);
  assert.equal(grid.columnsFor(300), 2);
  assert.equal(arrange.snapX(m.colW * 0.6 + 14, m), 1);
  assert.equal(arrange.snapY(-40, m) + 0, 0);
  assert.equal(arrange.snapY(-50, m), -1);
  assert.equal(arrange.spanW(p.width, m), 3);
  assert.equal(arrange.spanH(10, m), 1, 'never smaller than one cell');
});

test('grid: a narrow page reflows in reading order without touching the stored layout', () => {
  const boxes = [B('b', 6, 0, 6, 2), B('a', 0, 0, 6, 3), B('c', 0, 3, 12, 2)];
  const six = grid.reflow(boxes, 6);
  assert.deepEqual(six.map((b) => b.id), ['b', 'a', 'c'], 'same order as given');
  assert.equal(at(six, 'a'), '0,0 3x3');
  assert.equal(at(six, 'b'), '3,0 3x2');
  assert.equal(at(six, 'c'), '0,3 6x2');
  const two = grid.reflow(boxes, 2);
  assert.equal(at(two, 'a'), '0,0 1x3', 'at least half the page wide');
  assert.ok(arrange.isValid(two, 2));
  assert.equal(boxes[0].x, 6, 'input unchanged');
});

test('arrange: clamping keeps boxes inside the grid and within limits', () => {
  assert.deepEqual(arrange.clampBox(B('a', 11, -3, 4, 0)), B('a', 8, 0, 4, 1));
  assert.deepEqual(arrange.clampBox(B('a', 0, 0, 9, 9), 12, { maxW: 6, maxH: 4 }), B('a', 0, 0, 6, 4));
  assert.deepEqual(arrange.clampBox(B('a', 0.4, 2.6, NaN, 2), 12, { minW: 3 }), B('a', 0, 3, 3, 2));
});

test('arrange: compact floats boxes up, a pinned box stays put', () => {
  const out = arrange.compact([B('a', 0, 3, 4, 2), B('b', 4, 5, 4, 2)]);
  assert.equal(at(out, 'a'), '0,0 4x2');
  assert.equal(at(out, 'b'), '4,0 4x2');
  const pinned = arrange.compact([B('a', 0, 0, 4, 2), B('b', 0, 4, 4, 2)], 'b');
  assert.equal(at(pinned, 'b'), '0,4 4x2');
  assert.equal(at(pinned, 'a'), '0,0 4x2');
  const under = arrange.compact([B('a', 0, 1, 4, 2), B('p', 0, 0, 4, 2)], 'p');
  assert.equal(at(under, 'a'), '0,2 4x2', 'a box under the pinned one goes below it');
});

test('arrange: moving onto a box of the same size swaps them', () => {
  const boxes = [B('a', 0, 0, 4, 2), B('b', 4, 0, 4, 2), B('c', 8, 0, 4, 2)];
  const out = arrange.moveBox(boxes, 'a', 4, 0);
  assert.equal(at(out, 'a'), '4,0 4x2');
  assert.equal(at(out, 'b'), '0,0 4x2');
  assert.equal(at(out, 'c'), '8,0 4x2');
  assert.ok(arrange.isValid(out));
});

test('arrange: dragging down lets the covered box move above; otherwise it is pushed down', () => {
  const boxes = [B('a', 0, 0, 6, 2), B('b', 0, 2, 12, 2)];
  const down = arrange.moveBox(boxes, 'a', 0, 2);
  assert.ok(arrange.isValid(down));
  assert.equal(at(down, 'b'), '0,0 12x2', 'the wide box takes the top');
  assert.equal(at(down, 'a'), '0,2 6x2');
  const wide = [B('a', 0, 0, 12, 2), B('b', 0, 2, 4, 2), B('c', 4, 2, 4, 2)];
  const out = arrange.moveBox(wide, 'b', 2, 0);
  assert.ok(arrange.isValid(out));
  assert.equal(at(out, 'b'), '2,0 4x2');
  assert.equal(at(out, 'a'), '0,2 12x2', 'pushed below');
});

test('arrange: resizing pushes neighbours down and respects the limits and the edge', () => {
  const boxes = [B('a', 0, 0, 4, 2), B('b', 0, 2, 4, 2)];
  const out = arrange.resizeBox(boxes, 'a', 4, 4);
  assert.equal(at(out, 'a'), '0,0 4x4');
  assert.equal(at(out, 'b'), '0,4 4x2');
  assert.equal(at(arrange.resizeBox([B('a', 9, 0, 3, 2)], 'a', 8, 2), 'a'), '9,0 3x2', 'cannot grow past the edge');
  assert.equal(at(arrange.resizeBox([B('a', 0, 0, 3, 2)], 'a', 1, 9, { minW: 2, maxH: 5 }), 'a'), '0,0 2x5');
});

test('arrange: drags, arrow keys (also right to left) and the announcement', () => {
  const m = grid.metrics(1200, 12);
  const boxes = [B('a', 0, 0, 4, 2), B('b', 4, 0, 4, 2)];
  const d = { id: 'a', mode: 'move', origin: boxes, box: boxes[0] };
  const moved = arrange.dragLayout(d, (m.colW + m.gap) * 8, 0, m, 12, {});
  assert.equal(at(moved, 'a'), '8,0 4x2');
  const resized = arrange.dragLayout({ ...d, mode: 'resize' }, m.colW + m.gap, m.rowH + m.gap, m, 12, {});
  assert.equal(at(resized, 'a'), '0,0 5x3');
  const right = arrange.keyLayout(boxes, 'b', 'ArrowRight', false, false, {}, 12);
  assert.equal(at(right, 'b'), '5,0 4x2');
  const rtl = arrange.keyLayout(boxes, 'b', 'ArrowLeft', false, true, {}, 12);
  assert.equal(at(rtl, 'b'), '5,0 4x2', 'right to left: the left arrow goes toward the end');
  const wider = arrange.keyLayout(boxes, 'b', 'ArrowRight', true, false, {}, 12);
  assert.equal(at(wider, 'b'), '4,0 5x2');
  assert.equal(arrange.keyLayout(boxes, 'b', 'Enter', false, false, {}, 12), null);
  assert.deepEqual(arrange.settle(right, boxes, 'b', 'move')?.text, 'Column 6, row 1');
  assert.equal(arrange.settle(boxes, boxes, 'b', 'move'), null, 'nothing changed');
  const down = arrange.settle(arrange.keyLayout(boxes, 'b', 'ArrowDown', false, false, {}, 12), boxes, 'b', 'move');
  assert.equal(at(down?.layout ?? [], 'b'), '4,1 4x2', 'Down moves into free space (it does not float back up)');
  assert.equal(at(down?.layout ?? [], 'a'), '0,0 4x2');
  assert.ok(arrange.sameLayout(boxes, [B('b', 4, 0, 4, 2), B('a', 0, 0, 4, 2)]));
});

// ---------------------------------------------------------------- schema

test('schema: stored data is validated; unknown kinds are kept as they are', () => {
  const d = schema.normalizeData({
    v: 9,
    junk: true,
    widgets: [
      { id: 'a1', type: 'clock', x: 40, y: -2, w: 99, h: 1, title: 'Here\nand there', cfg: { tz: 'Europe/Paris', zones: [{ tz: 'bad zone!' }, { tz: 'Asia/Tokyo', label: 'Tokyo' }] } },
      { id: 'a1', type: 'notes', x: 5, y: 0, w: 4, h: 4, cfg: { html: 'x\u0000y' } },
      { id: 'zz', type: 'hologram', x: 0, y: 0, w: 2, h: 2, cfg: { future: 1 } },
      { type: 'BAD TYPE' },
      'nope',
    ],
  });
  assert.equal(d.v, 1);
  assert.equal(d.widgets.length, 3);
  const [clock, notes, future] = d.widgets;
  assert.equal(clock.w, 8, 'within the kind’s maximum');
  assert.equal(clock.h, 2, 'within the kind’s minimum');
  assert.equal(clock.x, 4);
  assert.equal(clock.y, 0);
  assert.equal(clock.title, 'Here and there');
  assert.deepEqual(clock.cfg.zones, [{ label: 'Tokyo', tz: 'Asia/Tokyo' }]);
  assert.equal(clock.cfg.tz, 'Europe/Paris');
  assert.notEqual(notes.id, 'a1', 'duplicate id replaced');
  assert.equal(notes.cfg.html, 'xy', 'control characters dropped');
  assert.ok(notes.y >= 2, 'an overlapping widget moves below');
  assert.deepEqual(future.cfg, { future: 1 });
  assert.equal(schema.normalizeData(null).widgets.length, 0);
});

test('schema: at most 60 widgets; caches over 64 KB are dropped', () => {
  const many = Array.from({ length: 80 }, (_, i) => ({ id: `w${i}`, type: 'notes', x: 0, y: i * 4, w: 4, h: 4 }));
  assert.equal(schema.normalizeData({ widgets: many }).widgets.length, model.MAX_WIDGETS);
  const big = schema.normalizeWidget({ id: 'a', type: 'feed', cache: { items: 'x'.repeat(70 * 1024) } });
  assert.deepEqual(big.cache, {});
  const small = schema.normalizeWidget({ id: 'a', type: 'feed', cache: { title: 'ok' } });
  assert.deepEqual(small.cache, { title: 'ok' });
});

test('schema: addresses are http(s) only', () => {
  assert.equal(schema.webUrl('example.com/a b'), '');
  assert.equal(schema.webUrl('example.com/news'), 'https://example.com/news');
  assert.equal(schema.webUrl('http://example.com'), 'http://example.com/');
  for (const bad of ['file:///C:/x', 'veyra://settings/', 'javascript:alert(1)', 'data:text/html,x', 'https://user:pw@example.com/', 'ftp://example.com/']) {
    assert.equal(schema.webUrl(bad), '', bad);
  }
  const w = schema.normalizeCfg('watch', { url: 'file:///etc/passwd', selector: 'h1', notify: 'sometimes', refreshMin: 0 });
  assert.equal(w.url, '');
  assert.equal(w.notify, 'off');
  assert.equal(w.refreshMin, 1, 'at least a minute');
  const links = schema.normalizeCfg('links', { items: [{ url: 'javascript:x' }, { url: 'example.org', icon: 'data:image/svg+xml;base64,AAAA' }] });
  assert.equal(links.items.length, 1);
  assert.equal(links.items[0].icon, '', 'no SVG pictures');
});

test('schema: settings per kind have every field and safe values', () => {
  assert.deepEqual(schema.defaultCfg('crypto'), { coins: ['BTC', 'ETH'], fiat: 'USD', refreshMin: 5 });
  assert.deepEqual(schema.defaultCfg('currency').targets, ['EUR', 'GBP', 'JPY']);
  const cur = schema.normalizeCfg('currency', { base: 'EUR', targets: ['EUR', 'usd', 'GBP', 'GBP', 'JPY'], amount: -5 });
  assert.deepEqual(cur.targets, ['GBP', 'JPY'], 'valid codes only, not the base, no repeats');
  assert.equal(cur.amount, 0.0001);
  const wx = schema.normalizeCfg('weather', { place: { name: 'X', lat: 120, lon: 0 } });
  assert.equal(wx.place, null);
  assert.equal(schema.normalizeCfg('countdown', { target: 'tomorrow' }).target, '');
  assert.equal(schema.normalizeCfg('countdown', { target: '2027-01-01T09:30' }).target, '2027-01-01T09:30');
  assert.equal(schema.normalizeCfg('todo', { items: Array.from({ length: 400 }, () => ({ text: 'x' })) }).items.length, 300);
  for (const t of model.TYPES) assert.equal(typeof schema.normalizeCfg(t, undefined), 'object', t);
});

test('starters: three layouts, valid, naming the services they connect to', () => {
  const list = starters.starters();
  assert.deepEqual(list.map((s) => s.id), ['morning', 'work', 'markets']);
  for (const s of list) {
    const ws = starters.starterWidgets(s);
    assert.equal(ws.length, s.widgets.length, s.id);
    assert.ok(arrange.isValid(ws), `${s.id} has no overlaps`);
    assert.equal(new Set(ws.map((w) => w.id)).size, ws.length);
  }
  assert.deepEqual(starters.starterHosts(list[2]).sort(), ['api.coinbase.com', 'api.frankfurter.dev', 'feeds.bbci.co.uk', 'news.ycombinator.com']);
  assert.deepEqual(starters.starterHosts(list[1]), [], 'Work talks to no web service');
});

// ---------------------------------------------------------------- extract

test('extract: JSON paths', () => {
  const data = { data: { items: [{ price: 3 }, { price: 4, 'a b': true }] }, list: [1, 2, 3] };
  assert.deepEqual(extract.parsePath("$.data.items[1]['a b']"), ['data', 'items', 1, 'a b']);
  assert.equal(extract.parsePath('a..b'), null);
  assert.equal(extract.parsePath('a[b]'), null);
  assert.equal(extract.getPath(data, 'data.items[0].price'), 3);
  assert.equal(extract.getPath(data, 'data.items[-1].price'), 4);
  assert.equal(extract.getPath(data, "data.items[1]['a b']"), true);
  assert.equal(extract.getPath(data, 'list.length'), 3);
  assert.equal(extract.getPath(data, 'data.nothing.here'), undefined);
  assert.equal(extract.getPath(data, 'constructor'), undefined, 'own properties only');
  assert.equal(extract.valueText({ a: 1 }), '{"a":1}');
  assert.equal(extract.valueText('  two\n words '), 'two words');
});

test('extract: numbers as pages write them', () => {
  const cases = {
    '$1,299.00': 1299,
    '1.299,00 €': 1299,
    '12 345,67': 12345.67,
    '€ 18.99': 18.99,
    '−3.5 %': -3.5,
    '1,5': 1.5,
    '1,500': 1500,
    '1.234.567': 1234567,
    "1'234.50": 1234.5,
    'Price: 42': 42,
    'none': null,
  };
  for (const [text, want] of Object.entries(cases)) assert.equal(extract.parseNumber(text), want, text);
});

test('extract: notice rules', () => {
  assert.equal(extract.shouldNotify('change', '', null, 'a'), false, 'never for the first value');
  assert.equal(extract.shouldNotify('change', '', 'a', 'a'), false);
  assert.equal(extract.shouldNotify('change', '', 'a', 'b'), true);
  assert.equal(extract.shouldNotify('below', '100', '$120', '$99'), true);
  assert.equal(extract.shouldNotify('below', '100', '$99', '$98'), false, 'not again while it stays below');
  assert.equal(extract.shouldNotify('above', '50', '40', '51'), true);
  assert.equal(extract.shouldNotify('contains', 'In stock', 'Sold out', 'In Stock now'), true);
  assert.equal(extract.shouldNotify('contains', 'In stock', 'In stock', 'In stock!'), false);
  assert.equal(extract.shouldNotify('off', '', 'a', 'b'), false);
  assert.equal(extract.direction('10', '12'), 'up');
  assert.equal(extract.direction('10', '9.5'), 'down');
  assert.equal(extract.direction('a', 'b'), '');
});

test('extract: a picked element gets a sturdy selector', () => {
  const el = (tagName, { id = '', cls = [] } = {}, children = []) => {
    const e = { tagName: tagName.toUpperCase(), id, classList: cls, parentElement: null, children };
    for (const c of children) c.parentElement = e;
    return e;
  };
  const price = el('span', { cls: ['price', 'is-active'] });
  const other = el('span', { cls: ['price'] });
  const card = el('div', { cls: ['product', 'css-1x2y3z'] }, [other, price]);
  const main = el('main', { id: 'content' }, [card]);
  el('body', {}, [main]);
  assert.equal(extract.selectorFor(price), '#content > div.product > span.price:nth-of-type(2)');
  const generated = el('b', { id: 'r1234567' });
  const wrap = el('section', {}, [generated]);
  el('body', {}, [wrap]);
  assert.equal(extract.selectorFor(generated), 'body > section > b', 'generated ids are not used');
  // With a counter: shortened from the top while it still finds exactly one element.
  const count = (s) => (s === 'span.price:nth-of-type(2)' || s.endsWith('> span.price:nth-of-type(2)') ? 1 : 2);
  assert.equal(extract.selectorFor(price, count), 'span.price:nth-of-type(2)');
  assert.equal(extract.cssIdent('1a b'), '\\31 a\\ b');
  assert.equal(extract.isStableName('headline'), true);
  assert.equal(extract.isStableName('sc-bdVaJa'), false);
  assert.equal(extract.isStableName('selected'), false);
});

// ---------------------------------------------------------------- feeds

test('feed: RSS 2.0 with CDATA, entities, pictures and relative links', () => {
  const xml = `<?xml version="1.0"?><rss version="2.0" xmlns:media="http://search.yahoo.com/mrss/"><channel>
    <title>Example &amp; Co</title><link>https://example.com/</link>
    <item><title><![CDATA[First <b>post</b>]]></title><link>/p/1</link><pubDate>Tue, 08 Dec 2026 10:00:00 GMT</pubDate>
      <description>&lt;p&gt;Hello &amp;amp; welcome&lt;/p&gt;</description><media:thumbnail url="https://img.example.com/1.jpg"/></item>
    <item><title>Second</title><guid>https://example.com/p/2</guid><description><![CDATA[<img src="/i/2.png"> text]]></description></item>
    <item><title>Broken & unescaped</title><link>https://example.com/p/3</link>
  </channel></rss>`;
  const f = feed.parseFeed(xml, 'https://example.com/feed');
  assert.equal(f.title, 'Example & Co');
  assert.equal(f.items.length, 3);
  assert.equal(f.items[0].title, 'First post');
  assert.equal(f.items[0].link, 'https://example.com/p/1');
  assert.equal(f.items[0].date, Date.UTC(2026, 11, 8, 10));
  assert.equal(f.items[0].summary, 'Hello & welcome');
  assert.equal(f.items[0].image, 'https://img.example.com/1.jpg');
  assert.equal(f.items[1].link, 'https://example.com/p/2', 'the guid as link');
  assert.equal(f.items[1].image, 'https://example.com/i/2.png');
  assert.equal(f.items[2].title, 'Broken & unescaped', 'forgiving');
});

test('feed: Atom (YouTube) and RSS 1.0', () => {
  const atom = `<feed xmlns="http://www.w3.org/2005/Atom" xmlns:media="http://search.yahoo.com/mrss/"><title>A channel</title>
    <link rel="alternate" href="https://www.youtube.com/channel/x"/>
    <entry><title>Video one</title><link rel="alternate" href="https://www.youtube.com/watch?v=1"/><published>2026-12-01T12:00:00+00:00</published>
      <media:group><media:thumbnail url="https://i.ytimg.com/vi/1/hq.jpg"/><media:description>About it</media:description></media:group></entry></feed>`;
  const a = feed.parseFeed(atom, 'https://www.youtube.com/feeds/videos.xml?channel_id=x');
  assert.equal(a.title, 'A channel');
  assert.equal(a.items[0].link, 'https://www.youtube.com/watch?v=1');
  assert.equal(a.items[0].image, 'https://i.ytimg.com/vi/1/hq.jpg');
  assert.equal(a.items[0].summary, 'About it');
  const rdf = `<rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#" xmlns="http://purl.org/rss/1.0/"><channel><title>Old</title></channel>
    <item><title>One</title><link>https://old.example/1</link><dc:date>2026-01-02</dc:date></item></rdf:RDF>`;
  const r = feed.parseFeed(rdf);
  assert.equal(r.title, 'Old');
  assert.equal(r.items[0].link, 'https://old.example/1');
});

test('feed: JSON Feed; not feeds', () => {
  const j = feed.parseFeed(JSON.stringify({ version: 'https://jsonfeed.org/version/1.1', title: 'J', items: [{ url: '/a', title: 'A', date_published: '2026-12-08T00:00:00Z', image: '/a.png' }] }), 'https://j.example/feed.json');
  assert.equal(j.items[0].link, 'https://j.example/a');
  assert.equal(j.items[0].image, 'https://j.example/a.png');
  assert.equal(feed.parseFeed('{"a":1}'), null);
  assert.equal(feed.parseFeed('<html><body>hi</body></html>'), null);
  assert.equal(feed.parseFeed('plain text'), null);
});

test('feed: discovery in a page, presets, entities', () => {
  const html = `<html><head><link rel="stylesheet" href="/s.css">
    <link rel="alternate" type="application/rss+xml" title="Posts" href="/feed.xml">
    <link rel='alternate' type='application/atom+xml' href='https://example.com/atom?a=1&amp;b=2'>
    <link rel="alternate" type="application/json" title="API" href="/api.json">
    <link rel="alternate" type="application/rss+xml" href="/feed.xml"></head></html>`;
  assert.deepEqual(feed.discoverFeeds(html, 'https://example.com/blog/'), [
    { url: 'https://example.com/feed.xml', title: 'Posts' },
    { url: 'https://example.com/atom?a=1&b=2', title: '' },
  ]);
  assert.equal(feed.FEED_PRESETS.subreddit('r/rust'), 'https://www.reddit.com/r/rust/top/.rss?t=day');
  assert.equal(feed.FEED_PRESETS.github('https://github.com/owner/repo/'), 'https://github.com/owner/repo/releases.atom');
  assert.equal(feed.decodeEntities('&lt;a&gt; &#233;&#x20AC; &bogus;'), '<a> é€ &bogus;');
});

// ---------------------------------------------------------------- services

test('services: Open-Meteo forecast and places', () => {
  const url = services.forecastUrl(52.52, 13.405, false);
  assert.match(url, /^https:\/\/api\.open-meteo\.com\/v1\/forecast\?latitude=52\.5200&longitude=13\.4050&/);
  assert.match(services.forecastUrl(1, 2, true), /temperature_unit=fahrenheit/);
  const hours = Array.from({ length: 30 }, (_, i) => `2026-12-08T${String(i % 24).padStart(2, '0')}:00`);
  const f = services.parseForecast({
    current: { time: '2026-12-08T14:15', temperature_2m: 3.4, apparent_temperature: 0.2, weather_code: 61, is_day: 1, wind_speed_10m: 12, relative_humidity_2m: 80 },
    current_units: { temperature_2m: '°C', wind_speed_10m: 'km/h' },
    hourly: { time: hours.slice(0, 24), temperature_2m: hours.slice(0, 24).map((_, i) => i), weather_code: hours.slice(0, 24).map(() => 3), precipitation_probability: [], is_day: [] },
    daily: { time: ['2026-12-07', '2026-12-08', '2026-12-09'], temperature_2m_max: [1, 5, 6], temperature_2m_min: [-1, 0, 1], weather_code: [0, 61, 3], precipitation_probability_max: [0, 80, 10] },
  });
  assert.equal(f.temp, 3.4);
  assert.equal(f.hours[0].time, '2026-12-08T15:00', 'the hours after now');
  assert.equal(f.hours.length, 9);
  assert.deepEqual(f.days.map((d) => d.date), ['2026-12-08', '2026-12-09'], 'from today');
  assert.equal(services.weatherCode(61).sky, 'rain');
  assert.equal(services.weatherCode(95).sky, 'storm');
  assert.equal(services.parseForecast({}), null);
  assert.equal(services.geocodeUrl(' Berlin ', 'de'), 'https://geocoding-api.open-meteo.com/v1/search?name=Berlin&count=6&language=de&format=json');
  assert.deepEqual(services.parseGeocode({ results: [{ name: 'Berlin', admin1: 'Land Berlin', country: 'Germany', latitude: 52.5, longitude: 13.4 }, { name: 'Nowhere' }] }), [
    { name: 'Berlin', region: 'Land Berlin, Germany', lat: 52.5, lon: 13.4 },
  ]);
});

test('services: Frankfurter rates and Coinbase spot prices', () => {
  assert.equal(services.ratesUrl('USD', ['EUR', 'GBP']), 'https://api.frankfurter.dev/v1/latest?base=USD&symbols=EUR,GBP');
  assert.deepEqual(services.parseRates({ amount: 1, base: 'USD', date: '2026-12-08', rates: { EUR: 0.92, bad: 1, GBP: 'x' } }), { date: '2026-12-08', base: 'USD', rates: { EUR: 0.92 } });
  assert.equal(services.parseRates([]), null);
  assert.equal(services.spotUrl('BTC', 'USD'), 'https://api.coinbase.com/v2/prices/BTC-USD/spot');
  assert.equal(services.parseSpot({ data: { amount: '43012.55', base: 'BTC', currency: 'USD' } }), 43012.55);
  assert.ok(Number.isNaN(services.parseSpot({ errors: [] })));
});
