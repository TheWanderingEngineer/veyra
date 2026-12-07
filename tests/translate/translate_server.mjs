// Loopback server of tests/translate/translate_e2e.ps1 (TRN-002, TRN-004, TRN-006):
//   node translate_server.mjs <fixtures dir> <log file> <port file>
//   GET  /fixtures/<file>                    the test pages (tests/translate/fixtures/)
//   POST /anthropic/v1/messages              a mock of Anthropic's Messages API (structured output)
//   POST /openai/v1/chat/completions         a mock of an OpenAI-compatible server (JSON mode)
// The mocks answer like the real APIs: a selection gets {translation, meaning, alternatives} (Anthropic's also dictionary, pos), a page batch
// {segments} (each segment prefixed "[AI] " with its <span id> tags kept). Every API request is logged as one JSON
// line (path, the auth header kind and whether it held the test key, anthropic-version, model, the parsed user
// message) so the driver can check what Veyra sent. The key itself is never logged.
import { createServer } from 'node:http';
import { appendFileSync, readFileSync, writeFileSync, existsSync } from 'node:fs';
import { join, normalize } from 'node:path';

const [dir, logFile, portFile] = process.argv.slice(2);
const TEST_KEY = 'sk-test-veyra-translate-0000';

function answer(user, dictionary) {
  let data = {};
  try {
    data = JSON.parse(user);
  } catch {}
  if (Array.isArray(data.segments)) return { segments: data.segments.map((s) => `[AI] ${s}`) };
  const words = String(data.selected_words || data.text || '');
  const out = { translation: `[AI] ${data.sentence || words}`, meaning: `[AI] ${words}`, alternatives: ['[AI] alt one', '[AI] alt two'] };
  // TRN-006 (0.2.9): Anthropic's mock also gives the dictionary headword and its part of speech (the OpenAI one
  // answers like an older local model, without them).
  if (dictionary && data.selected_words) Object.assign(out, { dictionary: 'aidict', pos: 'Noun' });
  return out;
}

createServer((req, res) => {
  const url = new URL(req.url, 'http://x');
  if (req.method === 'GET' && url.pathname.startsWith('/fixtures/')) {
    const path = normalize(join(dir, url.pathname.slice('/fixtures/'.length)));
    if (!path.startsWith(normalize(dir)) || !existsSync(path)) return res.writeHead(404).end();
    res.writeHead(200, { 'content-type': 'text/html; charset=utf-8' });
    return res.end(readFileSync(path));
  }
  if (req.method !== 'POST') return res.writeHead(404).end();
  let body = '';
  req.on('data', (c) => (body += c));
  req.on('end', () => {
    let json = {};
    try {
      json = JSON.parse(body);
    } catch {}
    const anthropic = url.pathname === '/anthropic/v1/messages';
    const openai = url.pathname === '/openai/v1/chat/completions';
    const msgs = Array.isArray(json.messages) ? json.messages : [];
    const user = msgs.filter((m) => m.role === 'user').map((m) => (typeof m.content === 'string' ? m.content : '')).join('');
    const key = anthropic ? req.headers['x-api-key'] : (req.headers.authorization || '').replace(/^Bearer /, '');
    const entry = {
      path: url.pathname,
      auth: anthropic ? (req.headers['x-api-key'] ? 'x-api-key' : '') : req.headers.authorization ? 'bearer' : '',
      keyOk: key === TEST_KEY,
      version: req.headers['anthropic-version'] || '',
      cookie: !!req.headers.cookie,
      model: json.model || '',
      system: typeof json.system === 'string' ? json.system.slice(0, 200) : msgs.find((m) => m.role === 'system')?.content?.slice(0, 200) || '',
      format: anthropic ? json.output_config?.format?.type || '' : json.response_format?.type || '',
      user: user.slice(0, 2000),
    };
    appendFileSync(logFile, JSON.stringify(entry) + '\n');
    if (anthropic && (!entry.keyOk || !entry.version)) {
      res.writeHead(401, { 'content-type': 'application/json' });
      return res.end(JSON.stringify({ type: 'error', error: { type: 'authentication_error', message: 'invalid x-api-key' } }));
    }
    const out = JSON.stringify(answer(user, anthropic));
    if (anthropic || openai) res.writeHead(200, { 'content-type': 'application/json' });
    if (anthropic) {
      return res.end(JSON.stringify({ id: 'msg_test', type: 'message', role: 'assistant', model: json.model, stop_reason: 'end_turn',
        content: [{ type: 'text', text: out }], usage: { input_tokens: 10, output_tokens: 10 } }));
    }
    if (openai) {
      return res.end(JSON.stringify({ id: 'cmpl', object: 'chat.completion', model: json.model,
        choices: [{ index: 0, finish_reason: 'stop', message: { role: 'assistant', content: out } }] }));
    }
    res.writeHead(404).end();
  });
}).listen(0, '127.0.0.1', function () {
  writeFileSync(portFile, String(this.address().port));
});
