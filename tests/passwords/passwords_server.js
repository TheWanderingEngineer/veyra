// Local fixture server for tests/passwords/passwords_e2e.ps1 (--veyra-passwords-test). Listens on 127.0.0.1 (and
// [::1] when available) on one port, so http://127.0.0.1:<port> and http://localhost:<port> are two different sites.
// Generated pages only; no files served from disk. Every request is appended as one JSON line to <log> (method,
// host, path; never the posted body). The port is written to <portfile>. Stops when <portfile>.stop exists.
//
//   /pwd/login.html?phase=save|update|fill   login form (positions fixed for the test's clicks: username at
//                                            (20,60), password (20,110), "Sign in" (20,200) 160x40)
//   /pwd/welcome.html (GET or POST)          the page after signing in (no login form)
//   /pwd/frame.html                          a page on this site with a login form in a cross-site iframe
//   /pwd/inner.html                          that iframe's login form (served for the localhost site)
//
// usage: node passwords_server.js <log> <portfile>
'use strict';
const fs = require('fs');
const http = require('http');
const path = require('path');

const [logFile, portFile] = process.argv.slice(2).map((p) => path.resolve(p));
if (!logFile || !portFile) {
  console.error('usage: node passwords_server.js <log> <portfile>');
  process.exit(2);
}

const STYLE = `<style>
  body { margin: 0; font: 14px sans-serif; }
  #u { position: absolute; left: 20px; top: 60px; width: 200px; height: 30px; }
  #p { position: absolute; left: 20px; top: 110px; width: 200px; height: 30px; }
  #go { position: absolute; left: 20px; top: 200px; width: 160px; height: 40px; }
</style>`;

const LOGIN = `<!doctype html><html><head><meta charset="utf-8"><title>login</title>${STYLE}</head><body>
<form id="f" method="post" action="/pwd/welcome.html">
  <input id="u" name="username" autocomplete="username" placeholder="Email or username">
  <input id="p" name="password" type="password" autocomplete="current-password" placeholder="Password">
  <button id="go" type="submit">Sign in</button>
</form>
<script>
  const phase = new URLSearchParams(location.search).get('phase');
  const u = document.getElementById('u'), p = document.getElementById('p');
  if (phase === 'save' || phase === 'update') {
    u.value = 'alice';
    p.value = phase === 'save' ? 'S3cret-Pass!x' : 'N3w-Pass!word9';
    document.title = 'PWDTEST ready-' + phase;
  } else if (phase === 'fill') {
    u.addEventListener('focus', () => { document.title = 'PWDTEST focused'; });
    addEventListener('mousedown', (e) => { document.title = 'PWDTEST mousedown ' + e.clientX + ',' + e.clientY; });
    p.addEventListener('input', () => { document.title = 'PWDTEST filled u=' + u.value + ' p=' + p.value; });
    document.title = 'PWDTEST ready-fill';
  }
</script></body></html>`;

const WELCOME = `<!doctype html><html><head><meta charset="utf-8"><title>PWDTEST welcome</title></head>
<body><h1>Signed in</h1></body></html>`;

const FRAME = (port) => `<!doctype html><html><head><meta charset="utf-8"><title>frame</title>
<style>body{margin:0} iframe{position:absolute;left:20px;top:60px;width:400px;height:300px;border:0}</style></head>
<body><iframe id="x" src="http://localhost:${port}/pwd/inner.html"></iframe>
<script>
  addEventListener('message', (e) => {
    if (e.data && e.data.focused) document.title = 'PWDTEST frame-focused';
    if (e.data && typeof e.data.u === 'string') document.title = 'PWDTEST frame-filled u=' + e.data.u + ' p=' + e.data.p;
  });
  document.getElementById('x').addEventListener('load', () => { document.title = 'PWDTEST frame-ready'; });
</script></body></html>`;

const INNER = `<!doctype html><html><head><meta charset="utf-8"><title>inner</title>
<style>body{margin:0} #u{position:absolute;left:10px;top:10px;width:200px;height:30px}
#p{position:absolute;left:10px;top:60px;width:200px;height:30px}</style></head><body>
<form method="post" action="/pwd/welcome.html">
  <input id="u" name="username" autocomplete="username">
  <input id="p" name="password" type="password" autocomplete="current-password">
</form>
<script>
  const u = document.getElementById('u'), p = document.getElementById('p');
  const report = () => parent.postMessage({ u: u.value, p: p.value }, '*');
  u.addEventListener('input', report);
  p.addEventListener('input', report);
  u.addEventListener('focus', () => parent.postMessage({ focused: true }, '*'));
</script></body></html>`;

function log(req) {
  const entry = { t: Date.now(), method: req.method, host: req.headers.host || '', path: req.url };
  fs.appendFileSync(logFile, JSON.stringify(entry) + '\n');
}

function handler(req, res) {
  log(req);
  const url = new URL(req.url, 'http://x');
  const send = (body) => {
    res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8', 'Cache-Control': 'no-store' });
    res.end(body);
  };
  // Drain (and drop) any posted body: credentials never reach the log.
  req.on('data', () => {});
  req.on('end', () => {
    const port = server.address().port;
    if (url.pathname === '/pwd/login.html') return send(LOGIN);
    if (url.pathname === '/pwd/welcome.html') return send(WELCOME);
    if (url.pathname === '/pwd/frame.html') return send(FRAME(port));
    if (url.pathname === '/pwd/inner.html') return send(INNER);
    res.writeHead(404, { 'Content-Type': 'text/plain' });
    res.end('not found');
  });
}

const server = http.createServer(handler);
server.listen(0, '127.0.0.1', () => {
  const port = server.address().port;
  const v6 = http.createServer(handler);
  v6.on('error', () => {});
  v6.listen(port, '::1');
  fs.writeFileSync(portFile, String(port));
});
setInterval(() => {
  if (fs.existsSync(portFile + '.stop')) process.exit(0);
}, 200);
