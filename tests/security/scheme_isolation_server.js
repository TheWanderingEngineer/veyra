// Loopback page for tests/security/scheme_isolation_e2e.ps1: a web page that tries to use veyra://.
// Usage: node scheme_isolation_server.js <port> <css asset> <js asset>
'use strict';
const http = require('http');

const [port, cssAsset, jsAsset] = process.argv.slice(2);
if (!/^\d+$/.test(port || '') || !/^[\w.-]+\.css$/.test(cssAsset || '') || !/^[\w.-]+\.js$/.test(jsAsset || '')) {
  console.error('usage: node scheme_isolation_server.js <port> <css asset> <js asset>');
  process.exit(2);
}

// Each probe reports load/err in the title; the window title is read by the test.
const page = `<!doctype html><meta charset="utf-8"><title>probe</title>
<script>
const results = {};
const expected = 7;
function done(k, v) {
  results[k] = v;
  const keys = Object.keys(results).sort();
  document.title = (keys.length >= expected ? 'PROBE-DONE ' : 'PROBE ') + keys.map(k => k + '=' + results[k]).join(' ');
  // Last: a link-style navigation to an internal page (must be refused; the title then stays).
  if (keys.length >= expected) setTimeout(() => { location.href = 'veyra://settings/'; }, 100);
}
function css(k, url) { const l = document.createElement('link'); l.rel = 'stylesheet'; l.href = url;
  l.onload = () => done(k, 'load'); l.onerror = () => done(k, 'err'); document.head.appendChild(l); }
function js(k, url) { const s = document.createElement('script'); s.src = url;
  s.onload = () => done(k, 'load'); s.onerror = () => done(k, 'err'); document.head.appendChild(s); }
function img(k, url) { const i = new Image(); i.onload = () => done(k, 'load'); i.onerror = () => done(k, 'err'); i.src = url; }
window.addEventListener('DOMContentLoaded', () => {
  css('glossy', 'veyra://newtab/glossy.css');
  css('uicss', 'veyra://ui/assets/${cssAsset}');
  js('uijs', 'veyra://ui/assets/${jsAsset}');
  img('img', 'veyra://ui/index.html');
  fetch('veyra://ui/index.html', {mode: 'no-cors'}).then(() => done('fetch', 'load'), () => done('fetch', 'err'));
  done('cefquery', typeof window.cefQuery);
  // Control: a normal https-less subresource of this page's own origin still loads.
  css('own', '/own.css');
});
</script><body>probe</body>`;

http.createServer((req, res) => {
  if (req.method !== 'GET') { res.writeHead(405); res.end(); return; }
  if (req.url === '/') { res.writeHead(200, {'Content-Type': 'text/html; charset=utf-8'}); res.end(page); return; }
  if (req.url === '/own.css') { res.writeHead(200, {'Content-Type': 'text/css'}); res.end('body{margin:0}'); return; }
  res.writeHead(404); res.end();
}).listen(Number(port), '127.0.0.1', () => console.log('listening ' + port));
