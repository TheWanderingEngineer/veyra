// Local stand-in for search engines in the omnibox end-to-end test (tests/omnibox/omnibox_e2e.ps1). Never a real
// engine: the test points its engines here, so no query leaves the machine.
//
//   /search?q=, /two?q=, /page?...   an HTML page that sets a cookie (fxsession) on this host
//   /suggest?q=, /two-suggest?q=     OpenSearch suggestions: [q, [q + " one", q + " two"]] (two: " two-a", " two-b")
//
// Every request is appended to --log as one JSON line {path, q, cookie, time}, so the driver can check what was and
// was not requested, and that suggestion requests carry no cookies.
//
// Usage: node fixture_server.mjs --log <file> --port-file <file>   (listens on 127.0.0.1, ephemeral port)
import { appendFileSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';

const arg = (name) => {
  const i = process.argv.indexOf(name);
  return i > 0 ? process.argv[i + 1] : undefined;
};
const logFile = arg('--log');
const portFile = arg('--port-file');
if (!logFile || !portFile) {
  console.error('usage: node fixture_server.mjs --log <file> --port-file <file>');
  process.exit(2);
}

const server = createServer((req, res) => {
  const url = new URL(req.url ?? '/', 'http://127.0.0.1');
  const q = url.searchParams.get('q') ?? '';
  appendFileSync(logFile, `${JSON.stringify({ path: url.pathname, q, cookie: req.headers.cookie ?? '', time: Date.now() })}\n`);
  if (url.pathname === '/suggest' || url.pathname === '/two-suggest') {
    const tag = url.pathname === '/two-suggest' ? ['two-a', 'two-b'] : ['one', 'two'];
    res.writeHead(200, { 'Content-Type': 'application/x-suggestions+json; charset=utf-8', 'Cache-Control': 'no-store' });
    res.end(JSON.stringify([q, tag.map((t) => `${q} ${t}`)]));
    return;
  }
  if (url.pathname === '/search' || url.pathname === '/two' || url.pathname === '/page') {
    const safe = q.replace(/[<>&"]/g, '');
    res.writeHead(200, {
      'Content-Type': 'text/html; charset=utf-8',
      // If suggestion requests sent cookies, the log would show this one.
      'Set-Cookie': 'fxsession=1; Path=/; SameSite=Lax',
    });
    res.end(`<!doctype html><title>Fixture ${url.pathname.slice(1)} ${safe}</title><h1>Fixture ${url.pathname} ${safe}</h1>`);
    return;
  }
  res.writeHead(404, { 'Content-Type': 'text/plain' });
  res.end('not found');
});

server.listen(0, '127.0.0.1', () => {
  writeFileSync(portFile, String(server.address().port));
  console.log(`fixture listening on ${server.address().port}`);
});
