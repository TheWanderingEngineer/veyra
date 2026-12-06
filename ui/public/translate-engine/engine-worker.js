// Veyra's local translation engine, worker side (TRN-002): Mozilla's Bergamot translator (bergamot-translator.js
// + the WebAssembly binary, MPL-2.0) with the Firefox Translations models. Files come from models/<name> of this
// origin: the browser serves only files whose SHA-256 it verified (translation_models.h). Messages, in order:
//   {type:'init', engine}              compile the engine (once)
//   {type:'load', pair:{id,from,to,files:[{name,kind}]}}    load a language pair's model
//   {type:'translate', id, route:[pairId...], texts:[...], html} -> {type:'result', id, texts, ms}
//   {type:'unload', pair}
// Work is serialized (a promise chain) so a load always finishes before the translation that needs it.
// Texts are translated sentence by sentence by Bergamot; HTML mode keeps inline markup and moves it with the
// words it wraps (word alignment), which is how a selected word's translation is found inside its sentence.
'use strict';
importScripts('bergamot-translator.js');

let bergamot = null;
let service = null;
const models = new Map();
let chain = Promise.resolve();

const FILE_ALIGNMENT = { model: 256, lex: 64, vocab: 64, srcvocab: 64, trgvocab: 64 };

function config(gemm) {
  const options = {
    'beam-size': '1',
    normalize: '1.0',
    'word-penalty': '0',
    'max-length-break': '128',
    'mini-batch-words': '1024',
    workspace: '128',
    'max-length-factor': '2.0',
    'skip-cost': 'true',
    'cpu-threads': '0',
    quiet: 'true',
    'quiet-translation': 'true',
    'gemm-precision': gemm,
    alignment: 'soft',
  };
  const indent = '            ';
  let out = '\n';
  for (const [k, v] of Object.entries(options)) out += `${indent}${k}: ${v}\n`;
  return out + indent;
}

async function fetchBytes(name) {
  const r = await fetch(`models/${encodeURIComponent(name)}`);
  if (!r.ok) throw new Error(`model file ${name} is not available (${r.status})`);
  return r.arrayBuffer();
}

async function init(engine) {
  if (bergamot) return;
  const wasmBinary = await fetchBytes(engine);
  bergamot = await new Promise((resolve, reject) => {
    const m = loadBergamot({
      INITIAL_MEMORY: 41943040,
      print: () => {},
      printErr: () => {},
      onAbort: () => reject(new Error('the translation engine could not start')),
      onRuntimeInitialized: () => Promise.resolve().then(() => resolve(m)),
      wasmBinary,
    });
  });
  service = new bergamot.BlockingService({ cacheSize: 0 });
}

function aligned(bytes, kind) {
  const mem = new bergamot.AlignedMemory(bytes.byteLength, FILE_ALIGNMENT[kind] || 64);
  mem.getByteArrayView().set(new Uint8Array(bytes));
  return mem;
}

async function load(pair) {
  if (models.has(pair.id)) return;
  const byKind = {};
  for (const f of pair.files) byKind[f.kind] = f.name;
  const [model, lex, vocab, src, trg] = await Promise.all([
    fetchBytes(byKind.model),
    byKind.lex ? fetchBytes(byKind.lex) : null,
    byKind.vocab ? fetchBytes(byKind.vocab) : null,
    byKind.srcvocab ? fetchBytes(byKind.srcvocab) : null,
    byKind.trgvocab ? fetchBytes(byKind.trgvocab) : null,
  ]);
  const vocabs = new bergamot.AlignedMemoryList();
  if (vocab) vocabs.push_back(aligned(vocab, 'vocab'));
  else {
    vocabs.push_back(aligned(src, 'srcvocab'));
    vocabs.push_back(aligned(trg, 'trgvocab'));
  }
  const gemm = byKind.model.endsWith('.intgemm8.bin') ? 'int8shift' : 'int8shiftAlphaAll';
  const m = new bergamot.TranslationModel(
    pair.from,
    pair.to,
    config(gemm),
    aligned(model, 'model'),
    lex ? aligned(lex, 'lex') : null,
    vocabs,
    null,
  );
  models.set(pair.id, m);
  postMessage({ type: 'loaded', pair: pair.id });
}

function translate(route, texts, html) {
  const out = new Array(texts.length).fill('');
  const idx = [];
  const messages = new bergamot.VectorString();
  const options = new bergamot.VectorResponseOptions();
  texts.forEach((t, i) => {
    // Empty or blank paragraphs break Bergamot: they come back unchanged.
    if (typeof t !== 'string' || !t.trim()) {
      out[i] = typeof t === 'string' ? t : '';
      return;
    }
    idx.push(i);
    messages.push_back(t);
    options.push_back({ qualityScores: false, alignment: true, html: !!html });
  });
  try {
    if (!idx.length) return out;
    const ms = route.map((id) => {
      const m = models.get(id);
      if (!m) throw new Error(`language pair ${id} is not loaded`);
      return m;
    });
    const responses =
      ms.length === 2 ? service.translateViaPivoting(ms[0], ms[1], messages, options) : service.translate(ms[0], messages, options);
    for (let k = 0; k < responses.size(); k++) out[idx[k]] = responses.get(k).getTranslatedText();
    responses.delete();
  } finally {
    messages.delete();
    options.delete();
  }
  return out;
}

onmessage = (e) => {
  const m = e.data || {};
  chain = chain.then(async () => {
    try {
      if (m.type === 'init') await init(m.engine);
      else if (m.type === 'load') await load(m.pair);
      else if (m.type === 'unload') {
        const model = models.get(m.pair);
        if (model) {
          models.delete(m.pair);
          model.delete();
          postMessage({ type: 'unloaded', pair: m.pair });
        }
      } else if (m.type === 'translate') {
        if (!bergamot) throw new Error('the translation engine is not available');
        const t0 = performance.now();
        const texts = translate(m.route, m.texts, m.html);
        postMessage({ type: 'result', id: m.id, texts, ms: Math.round(performance.now() - t0) });
      }
    } catch (err) {
      const message = String((err && err.message) || err);
      // A failed init or load poisons every later job of this worker: the page replaces it.
      const fatal = m.type === 'init' || m.type === 'load' || /abort|memory/i.test(message);
      if (m.type === 'translate' || fatal) postMessage({ type: 'error', id: m.id, error: message, fatal });
      if (m.type === 'init') bergamot = null;
    }
  });
};
