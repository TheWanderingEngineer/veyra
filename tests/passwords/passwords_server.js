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
//   /pwd/shadow.html?phase=save|fail|failed|fill
//                                            a login form inside an open shadow root (a web component, no
//                                            <form>), signed in by script: a click on its <div> "Sign in"
//                                            (save: fetch, then the form goes away; fail: navigates to
//                                            phase=failed, the same component again)
//   /pwd/api/login (POST)                    the script sign-in's endpoint ({"ok":true}; the body is dropped)
//   /pwd/frame-shadow.html                   a shadow-root login form on this site and a cross-site iframe
//                                            (localhost) with another one at (20,300)
//   /pwd/inner-shadow.html                   that iframe's shadow-root login form
//   /pwd/synthetic.html                      a filled login form on which the page dispatches Enter, submit and
//                                            click events itself, then removes the form
//   /pwd/signup.html                         sign-up form: username carol (20,60), new password (20,110),
//                                            confirmation (20,160), "Create account" (20,200)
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

// A <login-box> web component: username, password and a <div> "Sign in" in an open shadow root.
const SHADOW_BOX = `<script>
customElements.define('login-box', class extends HTMLElement {
  constructor() {
    super();
    this.attachShadow({ mode: 'open' }).innerHTML = \`<style>
      #u { position: absolute; left: 20px; top: 60px; width: 200px; height: 30px; }
      #p { position: absolute; left: 20px; top: 110px; width: 200px; height: 30px; }
      #go { position: absolute; left: 20px; top: 200px; width: 160px; height: 40px; background: #36c; color: #fff; }
    </style><div id="wrap"><input id="u" autocomplete="username" placeholder="Email">
      <input id="p" type="password" autocomplete="current-password" placeholder="Password">
      <div id="go">Sign in</div></div>\`;
  }
});
</script>`;

const SHADOW = `<!doctype html><html><head><meta charset="utf-8"><title>shadow</title>
<style>body { margin: 0; font: 14px sans-serif; }</style></head><body>${SHADOW_BOX}<login-box id="box"></login-box>
<script>
  const phase = new URLSearchParams(location.search).get('phase');
  const r = document.getElementById('box').shadowRoot;
  const u = r.getElementById('u'), p = r.getElementById('p'), go = r.getElementById('go');
  if (phase === 'save' || phase === 'fail') {
    u.value = 'bob';
    p.value = phase === 'save' ? 'Shad0w-Pass!7' : 'Wrong-Pass!1';
    go.addEventListener('click', async () => {
      if (phase === 'fail') { location.href = '/pwd/shadow.html?phase=failed'; return; }
      await fetch('/pwd/api/login', { method: 'POST', body: JSON.stringify({ u: u.value, p: p.value }) });
      r.getElementById('wrap').remove();
      document.title = 'PWDTEST shadow-signed-in';
    });
    document.title = 'PWDTEST ready-shadow-' + phase;
  } else if (phase === 'failed') {
    document.title = 'PWDTEST shadow-failed-page';
  }
</script></body></html>`;

const FRAME_SHADOW = (port) => `<!doctype html><html><head><meta charset="utf-8"><title>frame-shadow</title>
<style>body { margin: 0; font: 14px sans-serif; }
  iframe { position: absolute; left: 20px; top: 300px; width: 400px; height: 200px; border: 0; }</style></head>
<body>${SHADOW_BOX}<login-box id="box"></login-box>
<iframe id="x" src="http://localhost:${port}/pwd/inner-shadow.html"></iframe>
<script>
  const r = document.getElementById('box').shadowRoot;
  const u = r.getElementById('u'), p = r.getElementById('p');
  u.addEventListener('focus', () => { document.title = 'PWDTEST fs-top-focused'; });
  p.addEventListener('input', () => { document.title = 'PWDTEST fs-top-filled u=' + u.value + ' p=' + p.value; });
  addEventListener('message', (e) => {
    if (e.data && typeof e.data.u === 'string' && (e.data.u || e.data.p)) document.title = 'PWDTEST fs-frame-filled';
  });
  document.getElementById('x').addEventListener('load', () => { document.title = 'PWDTEST fs-ready'; });
</script></body></html>`;

const INNER_SHADOW = `<!doctype html><html><head><meta charset="utf-8"><title>inner-shadow</title>
<style>body { margin: 0; }</style></head><body><div id="host"></div>
<script>
  const r = document.getElementById('host').attachShadow({ mode: 'open' });
  r.innerHTML = '<style>#u{position:absolute;left:10px;top:10px;width:200px;height:30px}' +
    '#p{position:absolute;left:10px;top:60px;width:200px;height:30px}</style>' +
    '<input id="u" autocomplete="username"><input id="p" type="password" autocomplete="current-password">';
  const u = r.getElementById('u'), p = r.getElementById('p');
  const report = () => parent.postMessage({ u: u.value, p: p.value }, '*');
  u.addEventListener('input', report);
  p.addEventListener('input', report);
</script></body></html>`;

const SYNTHETIC = `<!doctype html><html><head><meta charset="utf-8"><title>synthetic</title>${STYLE}</head><body>
<form id="f" method="post" action="/pwd/welcome.html" onsubmit="return false">
  <input id="u" name="username" autocomplete="username">
  <input id="p" name="password" type="password" autocomplete="current-password">
  <div id="go">Sign in</div>
</form>
<script>
  const f = document.getElementById('f'), u = document.getElementById('u'), p = document.getElementById('p');
  u.value = 'mallory';
  p.value = 'Synth-Pass!1';
  setTimeout(() => {
    p.focus();  // A focused login field arms clicks on plain elements (focus is not what is checked).
    p.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter', bubbles: true }));
    f.dispatchEvent(new Event('submit', { bubbles: true, cancelable: true }));
    document.getElementById('go').dispatchEvent(new MouseEvent('click', { bubbles: true }));
    setTimeout(() => { f.remove(); document.title = 'PWDTEST synthetic-done'; }, 300);
  }, 300);
</script></body></html>`;

const SIGNUP = `<!doctype html><html><head><meta charset="utf-8"><title>signup</title>${STYLE}
<style>#c { position: absolute; left: 20px; top: 160px; width: 200px; height: 30px; }
  #go { top: 210px; }</style></head><body>
<form id="f" method="post" action="/pwd/welcome.html">
  <input id="u" name="username" autocomplete="username">
  <input id="p" name="new-password" type="password" autocomplete="new-password" placeholder="New password">
  <input id="c" name="confirm-password" type="password" autocomplete="new-password" placeholder="Repeat it">
  <button id="go" type="submit">Create account</button>
</form>
<script>
  const u = document.getElementById('u'), p = document.getElementById('p'), c = document.getElementById('c');
  u.value = 'carol';
  p.addEventListener('focus', () => { document.title = 'PWDTEST new-focused'; });
  c.addEventListener('input', () => {
    if (p.value && p.value === c.value) document.title = 'PWDTEST gen-filled ' + p.value.length;
  });
  document.title = 'PWDTEST ready-signup';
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
    if (url.pathname === '/pwd/shadow.html') return send(SHADOW);
    if (url.pathname === '/pwd/frame-shadow.html') return send(FRAME_SHADOW(port));
    if (url.pathname === '/pwd/inner-shadow.html') return send(INNER_SHADOW);
    if (url.pathname === '/pwd/signup.html') return send(SIGNUP);
    if (url.pathname === '/pwd/synthetic.html') return send(SYNTHETIC);
    if (url.pathname === '/pwd/api/login' && req.method === 'POST') {
      res.writeHead(200, { 'Content-Type': 'application/json', 'Cache-Control': 'no-store' });
      return res.end('{"ok":true}');
    }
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
