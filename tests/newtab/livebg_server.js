// Stand-in for the update feed's backgrounds/ folder in tests/newtab/livebg_e2e.ps1 (NTP-003 live backgrounds).
// Serves <root>/backgrounds/<file> on 127.0.0.1 only: GET/HEAD, single byte ranges (206/416), no listings, no path
// escapes. Sends at most <rate> bytes per second, so the browser's progress events can be watched. The first
// request for any file named in <cut> (comma list) is cut off after 40 % of its bytes (the connection is
// destroyed), to check that the browser retries and resumes with a Range request. Every request is appended as
// one JSON line to <log> (method, path, range, status, cookie/authorization headers seen). The chosen port is
// written to <portfile>. Stops on SIGTERM/SIGINT.
//
// usage: node livebg_server.js <root> <log> <portfile> <rate bytes/s> [cut]
'use strict';
const fs = require('fs');
const http = require('http');
const path = require('path');

const [rootArg, logArg, portArg, rateArg, cutArg = ''] = process.argv.slice(2);
if (!rootArg || !logArg || !portArg || !rateArg) {
  console.error('usage: node livebg_server.js <root> <log> <portfile> <rate bytes/s> [cut]');
  process.exit(2);
}
const root = path.resolve(rootArg);
const logFile = path.resolve(logArg);
const rate = Math.max(1024, Number(rateArg) || 1024 * 1024);
const cut = new Set(cutArg.split(',').filter(Boolean));
const seen = new Set();

const log = (entry) => fs.appendFileSync(logFile, JSON.stringify({ time: Date.now(), ...entry }) + '\n');

const server = http.createServer((req, res) => {
  let file = null;
  let rel = '';
  try {
    rel = decodeURIComponent(new URL(req.url, 'http://127.0.0.1').pathname).replace(/^\/+/, '');
    const full = path.resolve(root, rel);
    if (full.startsWith(root + path.sep) && fs.existsSync(full) && fs.statSync(full).isFile()) file = full;
  } catch {
    file = null;
  }
  const entry = {
    method: req.method,
    path: '/' + rel,
    range: req.headers.range || null,
    cookie: 'cookie' in req.headers,
    authorization: 'authorization' in req.headers,
  };
  if (req.method !== 'GET' && req.method !== 'HEAD') {
    log({ ...entry, status: 405 });
    res.writeHead(405).end();
    return;
  }
  if (!file) {
    log({ ...entry, status: 404 });
    res.writeHead(404).end();
    return;
  }
  const size = fs.statSync(file).size;
  let start = 0;
  let end = size - 1;
  let status = 200;
  const m = /^bytes=(\d+)-(\d*)$/.exec(req.headers.range || '');
  if (req.headers.range) {
    if (!m || Number(m[1]) >= size) {
      log({ ...entry, status: 416 });
      res.writeHead(416, { 'Content-Range': `bytes */${size}` }).end();
      return;
    }
    start = Number(m[1]);
    end = m[2] ? Math.min(Number(m[2]), size - 1) : size - 1;
    status = 206;
  }
  const name = path.basename(file);
  const cutAt = cut.has(name) && !seen.has(name) ? Math.floor(size * 0.4) : -1;
  seen.add(name);
  log({ ...entry, status, bytes: end - start + 1, cut: cutAt >= 0 });
  const headers = { 'Content-Type': 'application/octet-stream', 'Content-Length': end - start + 1, 'Accept-Ranges': 'bytes' };
  if (status === 206) headers['Content-Range'] = `bytes ${start}-${end}/${size}`;
  res.writeHead(status, headers);
  if (req.method === 'HEAD') {
    res.end();
    return;
  }
  // Paced: a chunk every 50 ms.
  const fd = fs.openSync(file, 'r');
  const chunk = Math.max(1, Math.floor(rate / 20));
  let pos = start;
  let open = true;
  const stop = () => {
    clearInterval(timer);
    if (open) fs.closeSync(fd);
    open = false;
  };
  const timer = setInterval(() => {
    if (cutAt >= 0 && pos >= cutAt) {
      stop();
      req.socket.destroy();
      return;
    }
    const n = Math.min(chunk, end + 1 - pos);
    if (n <= 0) {
      stop();
      res.end();
      return;
    }
    const buf = Buffer.alloc(n);
    fs.readSync(fd, buf, 0, n, pos);
    pos += n;
    res.write(buf);
  }, 50);
  res.on('close', stop);
});

server.listen(0, '127.0.0.1', () => fs.writeFileSync(path.resolve(portArg), String(server.address().port)));
for (const sig of ['SIGTERM', 'SIGINT']) process.on(sig, () => process.exit(0));
