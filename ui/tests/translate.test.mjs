// Covers: TRN-004, TRN-006 (the page script's pure helpers: escaping for the engine, parsing its answer, the sentence
// around a selection), the embedded copy of the page script (app/features/translate/renderer/content_js.inc must
// match content.js; the whole script must parse), TRN-001 (the sidebar's parser of translate.state).
//
// Run with `npm test`.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import vm from 'node:vm';
import ts from 'typescript';

const root = new URL('../../', import.meta.url);
const pure = readFileSync(new URL('app/features/translate/renderer/content_pure.js', root), 'utf8');
const ctx = vm.createContext({});
vm.runInContext(`${pure}\nthis.api = { trnEscape, trnDecode, trnParse, trnSentence, trnHasLetters };`, ctx);
const { trnEscape, trnDecode, trnParse, trnSentence, trnHasLetters } = ctx.api;
const plain = (v) => JSON.parse(JSON.stringify(v));

const load = async (path) => {
  const source = readFileSync(new URL(path, import.meta.url), 'utf8');
  const js = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 },
  }).outputText;
  return import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);
};

test('escapes and decodes text for the engine', () => {
  assert.equal(trnEscape('a < b & c > d'), 'a &lt; b &amp; c &gt; d');
  assert.equal(trnDecode('a &lt; b &amp; c &gt; d &quot;x&quot; &#x627; &#1576; &nbsp;'), 'a < b & c > d "x" ا ب  ');
  assert.equal(trnDecode('&unknown; &#xD800;'), '&unknown; �');
  for (const s of ['<script>alert(1)</script>', 'مرحبا & أهلا', 'x &amp; y']) assert.equal(trnDecode(trnEscape(s)), s);
});

test('parses the engine answer into text, inline elements and atoms only', () => {
  assert.deepEqual(plain(trnParse('Hello <span id="0">big <span id="1">world</span></span><img id="2"> &amp; more')), [
    { text: 'Hello ' },
    { id: 0, children: [{ text: 'big ' }, { id: 1, children: [{ text: 'world' }] }] },
    { id: 2, atom: true },
    { text: ' & more' },
  ]);
  // Other markup is dropped, never turned into elements; text stays text.
  assert.deepEqual(plain(trnParse('<b>bold</b> <script>x</script><a href="javascript:1">y</a>')), [
    { text: 'bold' },
    { text: ' ' },
    { text: 'x' },
    { text: 'y' },
  ]);
  // A stray closing tag does not pop the root.
  assert.deepEqual(plain(trnParse('</span>a')), [{ text: 'a' }]);
});

test('finds the sentence around a selection (Arabic and English)', () => {
  const en = 'First sentence here. The bank raised its rates today. Last one.';
  const i = en.indexOf('bank');
  assert.deepEqual(plain(trnSentence(en, i, i + 4)), { before: 'The ', selected: 'bank', after: ' raised its rates today.' });
  const ar = 'ذهبت إلى السوق. اشتريت الخبز الطازج اليوم؟ ثم عدت.';
  const j = ar.indexOf('الخبز');
  assert.deepEqual(plain(trnSentence(ar, j, j + 'الخبز'.length)), { before: 'اشتريت ', selected: 'الخبز', after: ' الطازج اليوم؟' });
  // Long paragraphs: at most ~300 characters on each side.
  const long = 'word '.repeat(200);
  const s = trnSentence(long, 500, 504);
  assert.ok(s.before.length <= 300 && s.after.length <= 301);
  assert.ok(trnHasLetters('كلمة') && trnHasLetters('word') && !trnHasLetters('123 !?') && !trnHasLetters('🙂'));
});

test('the embedded page script is up to date and parses', async () => {
  const { buildScript, buildInc } = await import(new URL('tools/translate/embed_content.mjs', root));
  const script = buildScript();
  const inc = readFileSync(new URL('app/features/translate/renderer/content_js.inc', root), 'utf8');
  assert.equal(inc, buildInc(script), 'run: node tools/translate/embed_content.mjs');
  assert.doesNotThrow(() => new vm.Script(script));
  // No eval-like constructs or HTML injection sinks in the page script.
  assert.doesNotMatch(script, /\beval\(|new Function|innerHTML|outerHTML|insertAdjacentHTML|document\.write/);
});

test('parses translate.state for the sidebar', async () => {
  const { parseState } = await load('../src/components/translate/model.ts');
  assert.equal(parseState(null), null);
  assert.equal(parseState({ status: 'offer' }), null);
  const s = parseState({
    tabId: 4, status: 'translating', lang: 'en', langName: 'English', target: 'ar', targetName: 'Arabic', active: true,
    from: 'en', to: 'ar', engine: 'local', engineName: 'On device', total: 10, done: 4, failed: 1, progress: 7,
  });
  assert.equal(s.tabId, 4);
  assert.equal(s.status, 'translating');
  assert.equal(s.engine, 'local');
  assert.equal(s.progress, 0);
  assert.equal(parseState({ tabId: 1, status: 'evil', lang: '<x>', engine: 'cloud' }).status, 'idle');
  assert.equal(parseState({ tabId: 1, lang: '<x>', engine: 'cloud' }).lang, '');
  assert.equal(parseState({ tabId: 1, engine: 'cloud' }).engine, '');
});
