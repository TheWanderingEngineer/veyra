// Covers: NTP-006 (the live background library): search over names, tags and collections (prefix, plural and typo
// tolerant), the collection and "Downloaded" filters with their counts, the sections of the grid, and the arrow key
// moves in the grid (src/pages/newtab/live/search.ts). NTP-010: the "Favorites" filter, its count and section.
//
// Run with `npm test` (the TypeScript source is transpiled in memory with the typescript package).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const load = async (path) => {
  const source = readFileSync(new URL(path, import.meta.url), 'utf8');
  const js = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 },
  }).outputText;
  return import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);
};

const { countClips, editDistance, filterClips, librarySections, moveInGrid, scoreClip, wordScore, words } = await load(
  '../src/pages/newtab/live/search.ts',
);

const collections = [
  { id: 'cozy-rooms', name: 'Cozy rooms', description: 'Bedrooms, living rooms, cafes and fireplaces' },
  { id: 'rainy-days', name: 'Rainy days', description: 'Rain on windows, streets and roofs' },
  { id: 'snow-winter', name: 'Snow and winter', description: 'Snowfall, cabins and frosty nights' },
  { id: 'pixel-art', name: 'Pixel art', description: 'Pixel scenes' },
  { id: 'characters', name: 'Characters', description: 'Scenes built around a character' },
];
const clip = (id, name, collection, tags, video = false) => ({ id, name, collection, tags, video: video ? `veyra://livebg/${id}.webm` : null });
const items = [
  clip('cat-fireplace', 'Cat by the fireplace', 'cozy-rooms', 'cat fireplace night warm anime'),
  clip('morning-book', 'Book by the morning window', 'cozy-rooms', 'book coffee morning window', true),
  clip('rainy-window-cat', 'Cat at a rainy window', 'rainy-days', 'rain cat window night anime blue'),
  clip('rain-on-glass', 'Rain on glass', 'rainy-days', 'rain glass drops blue'),
  clip('snowy-coffee-shop', 'Snowy coffee shop', 'snow-winter', 'snow coffee shop night street'),
  clip('pixel-snow-cabin', 'Pixel snowy cabin', 'pixel-art', 'pixel snow cabin night', true),
  clip('2b-snow', '2B in winter snow', 'characters', 'nier automata 2b android snow winter'),
  clip('lost', 'Clip from a newer build', 'future-mood', 'mystery'),
];
const ids = (list) => list.map((x) => x.id);

test('words: lowercase, accents and punctuation removed', () => {
  assert.deepEqual(words('Café au lait, 2B!'), ['cafe', 'au', 'lait', '2b']);
  assert.deepEqual(words('  '), []);
  assert.deepEqual(words('nier-automata'), ['nier', 'automata']);
});

test('edit distance counts swaps as one and stops early', () => {
  assert.equal(editDistance('coffee', 'coffee'), 0);
  assert.equal(editDistance('cofee', 'coffee'), 1);
  assert.equal(editDistance('fierplace', 'fireplace'), 1, 'two letters swapped');
  assert.equal(editDistance('snwo', 'snow'), 1);
  assert.equal(editDistance('abc', 'xyz', 1), 2, 'capped at max + 1');
  assert.equal(editDistance('a', 'abcdef', 2), 3, 'lengths too far apart');
});

test('one word: exact, prefix, plural and typos', () => {
  assert.equal(wordScore('rain', 'rain'), 10);
  assert.equal(wordScore('fire', 'fireplace'), 8);
  assert.equal(wordScore('c', 'cat'), 8, 'one letter is a prefix');
  assert.equal(wordScore('cats', 'cat'), 6);
  assert.equal(wordScore('rainy', 'rain'), 6);
  assert.equal(wordScore('cofee', 'coffee'), 4);
  assert.equal(wordScore('fireplcae', 'fireplace'), 4);
  assert.equal(wordScore('snwo', 'snow'), 4);
  assert.equal(wordScore('wnter', 'winter'), 4);
  assert.equal(wordScore('ct', 'cat'), 0, 'no typos below four letters');
  assert.equal(wordScore('cat', 'cab'), 0, 'three letters: exact or prefix only');
  assert.equal(wordScore('dog', 'cat'), 0);
  assert.equal(wordScore('', 'cat'), 0);
});

test('search: every word must match; names beat tags, tags beat collections', () => {
  assert.deepEqual(ids(filterClips(items, collections, 'cat', 'all')), ['cat-fireplace', 'rainy-window-cat']);
  assert.deepEqual(ids(filterClips(items, collections, 'cat rain', 'all')), ['rainy-window-cat']);
  assert.deepEqual(ids(filterClips(items, collections, 'rain cat', 'all')), ['rainy-window-cat'], 'any order');
  assert.deepEqual(ids(filterClips(items, collections, 'cat dog', 'all')), []);
  // "coffee" is in the name of the coffee shop, only a tag of the morning book.
  assert.deepEqual(ids(filterClips(items, collections, 'coffee', 'all')), ['snowy-coffee-shop', 'morning-book']);
  // A collection name finds its clips ("cozy" is in no name or tag).
  assert.deepEqual(ids(filterClips(items, collections, 'cozy', 'all')), ['cat-fireplace', 'morning-book']);
  // Franchise and character words from the tags.
  assert.deepEqual(ids(filterClips(items, collections, 'nier', 'all')), ['2b-snow']);
  assert.deepEqual(ids(filterClips(items, collections, '2b', 'all')), ['2b-snow']);
});

test('search is instant while typing: prefixes and typos', () => {
  assert.deepEqual(ids(filterClips(items, collections, 'fire', 'all')), ['cat-fireplace']);
  assert.deepEqual(ids(filterClips(items, collections, 'firepl', 'all')), ['cat-fireplace']);
  assert.deepEqual(ids(filterClips(items, collections, 'fireplcae', 'all')), ['cat-fireplace']);
  assert.ok(ids(filterClips(items, collections, 'coffe', 'all')).includes('snowy-coffee-shop'));
  assert.ok(ids(filterClips(items, collections, 'snwo', 'all')).includes('snowy-coffee-shop'));
  assert.ok(ids(filterClips(items, collections, 'cats', 'all')).includes('cat-fireplace'), 'plural');
  assert.ok(ids(filterClips(items, collections, 'Rainy WINDOW', 'all')).includes('rainy-window-cat'), 'any case');
  // The whole query inside a name ranks that clip first.
  assert.equal(filterClips(items, collections, 'rainy window', 'all')[0].id, 'rainy-window-cat');
  assert.ok(scoreClip(items[2], 'rainy window') > scoreClip(items[2], 'window rainy'));
});

test('a typo is only a guess: not when some clip has the word as typed', () => {
  const list = [...items, clip('pier', 'Pixel fishing pier', 'pixel-art', 'pixel pier sea')];
  // "nier" is one letter from "pier", but a clip is tagged "nier": only that one.
  assert.deepEqual(ids(filterClips(list, collections, 'nier', 'all')), ['2b-snow']);
  assert.equal(countClips(list, collections, 'nier').all, 1);
  // Nothing has "peir": the typo finds the pier.
  assert.deepEqual(ids(filterClips(list, collections, 'peir', 'all')), ['pier']);
  // The choice is made over the whole catalog, not per filter (counts and grid agree).
  assert.deepEqual(ids(filterClips(list, collections, 'nier', 'pixel-art')), []);
});

test('an empty query keeps the catalog order', () => {
  assert.deepEqual(ids(filterClips(items, collections, '', 'all')), ids(items));
  assert.deepEqual(ids(filterClips(items, collections, '  ', 'all')), ids(items));
});

test('filters: a collection, Downloaded, combined with the search', () => {
  assert.deepEqual(ids(filterClips(items, collections, '', 'rainy-days')), ['rainy-window-cat', 'rain-on-glass']);
  assert.deepEqual(ids(filterClips(items, collections, '', 'downloaded')), ['morning-book', 'pixel-snow-cabin']);
  assert.deepEqual(ids(filterClips(items, collections, 'snow', 'downloaded')), ['pixel-snow-cabin']);
  assert.deepEqual(ids(filterClips(items, collections, 'cat', 'rainy-days')), ['rainy-window-cat']);
  assert.deepEqual(ids(filterClips(items, collections, 'cat', 'pixel-art')), []);
  assert.deepEqual(ids(filterClips(items, collections, '', 'no-such-collection')), []);
});

test('favorites: a filter of their own, downloaded or not, with the search and a count', () => {
  const favorites = new Set(['cat-fireplace', 'pixel-snow-cabin', 'no-longer-in-catalog']);
  // Catalog order; a downloaded favorite and one not on this device both show; an id the catalog lacks does not.
  assert.deepEqual(ids(filterClips(items, collections, '', 'favorites', favorites)), ['cat-fireplace', 'pixel-snow-cabin']);
  assert.deepEqual(ids(filterClips(items, collections, 'snow', 'favorites', favorites)), ['pixel-snow-cabin']);
  assert.deepEqual(ids(filterClips(items, collections, '', 'favorites')), [], 'no favorites: an empty list');
  assert.equal(countClips(items, collections, '', favorites).favorites, 2);
  assert.equal(countClips(items, collections, 'cat', favorites).favorites, 1);
  assert.equal(countClips(items, collections, '').favorites, 0);
  const sections = librarySections(items, collections, '', 'favorites', favorites);
  assert.equal(sections.length, 1);
  assert.equal(sections[0].id, 'favorites');
  assert.equal(sections[0].name, 'Favorites');
  assert.deepEqual(ids(sections[0].items), ['cat-fireplace', 'pixel-snow-cabin']);
  // The other filters do not care about favorites.
  assert.deepEqual(ids(filterClips(items, collections, '', 'downloaded', favorites)), ['morning-book', 'pixel-snow-cabin']);
});

test('counts follow the search', () => {
  const all = countClips(items, collections, '');
  assert.equal(all.all, items.length);
  assert.equal(all.downloaded, 2);
  assert.equal(all['cozy-rooms'], 2);
  assert.equal(all['characters'], 1);
  const snow = countClips(items, collections, 'snow');
  assert.equal(snow.all, 3);
  assert.equal(snow.downloaded, 1);
  assert.equal(snow['snow-winter'], 1);
  assert.equal(snow['pixel-art'], 1);
  assert.equal(snow['rainy-days'], 0);
  assert.equal(snow['future-mood'], undefined, 'only known collections are counted');
});

test('sections: per collection in display order, else one ranked list', () => {
  const all = librarySections(items, collections, '', 'all');
  assert.deepEqual(
    all.map((s) => [s.id, s.items.length]),
    [
      ['cozy-rooms', 2],
      ['rainy-days', 2],
      ['snow-winter', 1],
      ['pixel-art', 1],
      ['characters', 1],
      ['more', 1],
    ],
  );
  assert.equal(all[0].name, 'Cozy rooms');
  assert.equal(all[0].description, 'Bedrooms, living rooms, cafes and fireplaces');
  assert.equal(all.at(-1).name, 'More', 'a clip of an unknown collection is still shown, last');
  // Empty collections are left out.
  assert.equal(librarySections(items.slice(0, 2), collections, '', 'all').length, 1);
  const search = librarySections(items, collections, 'night', 'all');
  assert.equal(search.length, 1);
  assert.equal(search[0].id, 'results');
  const one = librarySections(items, collections, '', 'pixel-art');
  assert.deepEqual([one[0].id, one[0].name, ids(one[0].items)], ['pixel-art', 'Pixel art', ['pixel-snow-cabin']]);
  assert.equal(librarySections(items, collections, '', 'downloaded')[0].id, 'downloaded');
});

test('scale: 70+ clips search in well under a frame', () => {
  const big = Array.from({ length: 90 }, (_, i) =>
    clip(`clip-${i}`, `Clip number ${i} by the window`, collections[i % 5].id, 'rain snow night coffee cat window book'),
  );
  filterClips(big, collections, 'warm up', 'all');
  // The best of three rounds (other test files run at the same time).
  let each = Infinity;
  for (let round = 0; round < 3; round++) {
    const start = performance.now();
    for (let i = 0; i < 20; i++) {
      filterClips(big, collections, 'rainy wndow'.slice(0, 3 + (i % 9)), 'all');
      countClips(big, collections, 'rainy wndow'.slice(0, 3 + (i % 9)));
    }
    each = Math.min(each, (performance.now() - start) / 20);
  }
  assert.ok(each < 8, `${each.toFixed(2)} ms per keystroke (filter and counts; a frame is 16 ms)`);
});

test('grid moves: arrows by layout, wrapping rows, sections, right to left', () => {
  // Two sections: 4 + 2 cards in a 4-column grid, then 3.
  const columns = [0, 1, 2, 3, 0, 1, 0, 1, 2];
  assert.equal(moveInGrid(columns, 0, 'ArrowRight'), 1);
  assert.equal(moveInGrid(columns, 3, 'ArrowRight'), 4, 'wraps to the next row');
  assert.equal(moveInGrid(columns, 0, 'ArrowLeft'), 0, 'stops at the start');
  assert.equal(moveInGrid(columns, 8, 'ArrowRight'), 8, 'stops at the end');
  assert.equal(moveInGrid(columns, 1, 'ArrowDown'), 5, 'same column below');
  assert.equal(moveInGrid(columns, 3, 'ArrowDown'), 5, 'nearest column in a shorter row');
  assert.equal(moveInGrid(columns, 5, 'ArrowDown'), 7, 'into the next section');
  assert.equal(moveInGrid(columns, 8, 'ArrowDown'), 8, 'last row stays');
  assert.equal(moveInGrid(columns, 7, 'ArrowUp'), 5);
  assert.equal(moveInGrid(columns, 2, 'ArrowUp'), 2, 'first row stays');
  assert.equal(moveInGrid(columns, 5, 'Home'), 0);
  assert.equal(moveInGrid(columns, 0, 'End'), 8);
  assert.equal(moveInGrid(columns, 1, 'ArrowRight', true), 0, 'right to left: right goes back');
  assert.equal(moveInGrid(columns, 1, 'ArrowLeft', true), 2);
  assert.equal(moveInGrid([], 0, 'ArrowRight'), -1);
  assert.equal(moveInGrid(columns, 4, 'Enter'), 4, 'other keys do not move');
});
