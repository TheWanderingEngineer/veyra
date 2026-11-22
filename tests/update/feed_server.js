// Minimal static update feed for tests/update/update_e2e.ps1 (UPD-005 stand-in for the mini PC's
// static-file container). Serves <root> on 127.0.0.1 only, GET/HEAD only, no directory listings, no
// path escapes. Every request is appended as one JSON line to <log> (method, path, status, and whether
// Cookie / Authorization headers were sent: the client must never send them). The chosen port is written
// to <portfile>. Stops when <root>/../feed-stop exists or on SIGTERM/SIGINT.
//
// usage: node feed_server.js <root> <log> <portfile>
'use strict';
const fs = require('fs');
const http = require('http');
const path = require('path');

const [root, logFile, portFile] = process.argv.slice(2).map((p) => path.resolve(p));
if (!root || !logFile || !portFile) {
  console.error('usage: node feed_server.js <root> <log> <portfile>');
  process.exit(2);
}
const stopFile = path.join(path.dirname(root), 'feed-stop');

const server = http.createServer((req, res) => {
  let status = 404;
  let file = null;
  try {
    const url = new URL(req.url, 'http://127.0.0.1');
    const rel = decodeURIComponent(url.pathname).replace(/^\/+/, '');
    const full = path.resolve(root, rel);
    if (full.startsWith(root + path.sep) && fs.existsSync(full) && fs.statSync(full).isFile()) {
      file = full;
    }
  } catch {
    file = null;
  }
  if (req.method !== 'GET' && req.method !== 'HEAD') {
    status = 405;
  } else if (file) {
    status = 200;
  }
  fs.appendFileSync(logFile, JSON.stringify({
    time: Date.now(),
    method: req.method,
    path: req.url,
    status,
    cookie: req.headers.cookie !== undefined,
    authorization: req.headers.authorization !== undefined,
    userAgent: req.headers['user-agent'] || '',
  }) + '\n');
  if (status !== 200) {
    res.writeHead(status, { 'Content-Type': 'text/plain' });
    res.end(String(status));
    return;
  }
  const size = fs.statSync(file).size;
  res.writeHead(200, {
    'Content-Type': file.endsWith('.json') ? 'application/json' : 'application/octet-stream',
    'Content-Length': size,
    'Cache-Control': 'no-store',
  });
  if (req.method === 'HEAD') {
    res.end();
    return;
  }
  fs.createReadStream(file).pipe(res);
});

server.listen(0, '127.0.0.1', () => {
  fs.writeFileSync(portFile, String(server.address().port));
});
const stop = () => server.close(() => process.exit(0));
process.on('SIGTERM', stop);
process.on('SIGINT', stop);
setInterval(() => {
  if (fs.existsSync(stopFile)) stop();
}, 250);
