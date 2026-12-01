// Test pages for tests/basics/basics_e2e.ps1 (page basics: context menus CTX-001/CTX-002, drag and drop
// DND-001/DND-002, JavaScript dialogs UI-032, web notifications UI-030). Listens on 127.0.0.1 only (nothing is
// reachable from the network, no firewall prompt). Writes the port to <portfile>; stops on SIGTERM/SIGINT or when
// <portfile>.stop exists. GET only, except PUT /video.webm (the test's own recorded video, see MAKE_VIDEO); every
// page is generated here (no files are served).
//
// usage: node basics_server.js <portfile>
'use strict';
const fs = require('fs');
const http = require('http');

const portFile = process.argv[2];
if (!portFile) {
  console.error('usage: node basics_server.js <portfile>');
  process.exit(2);
}

// 64x64 opaque PNG (solid indigo), so "copy image" / "open image in new tab" have real pixels.
const IMAGE = Buffer.from(
  'iVBORw0KGgoAAAANSUhEUgAAAEAAAABACAIAAAAlC+aJAAAAR0lEQVR42u3PMQ0AAAgDIJfc6BrDzwMKkLrqKwkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJiQ8Lh7oBnaZ1XyQAAAAASUVORK5CYII=',
  'base64');

const esc = (s) => String(s).replace(/[&<>"']/g, (c) => `&#${c.charCodeAt(0)};`);
const page = (title, body, script = '', style = '') =>
  `<!doctype html><meta charset=utf-8><title>${esc(title)}</title>` +
  `<style>html,body{margin:0;height:100%;font:16px system-ui}${style}</style>${body}` +
  (script ? `<script>${script}</script>` : '');

// Every element of the menu page sits at a fixed CSS position, so the test can right-click it by coordinates:
// link (20,10)-(220,50), image (20,80)-(84,144), text (20,170)-(420,200), textarea (20,230)-(420,290),
// a thumbnail (a link around an image, like a video tile) (20,320)-(84,384), a video with controls
// (20,410)-(180,500), a link around a video (220,410)-(380,500), plain page area around (700,500).
// #dl (500,10)-(700,50) is an ordinary download link (clicked by script, never right-clicked).
const MENU_STYLE =
  '#link{position:absolute;left:20px;top:10px;width:200px;height:40px;line-height:40px;display:block}' +
  '#img{position:absolute;left:20px;top:80px;width:64px;height:64px}' +
  '#text{position:absolute;left:20px;top:170px;width:400px;height:30px;margin:0}' +
  '#area{position:absolute;left:20px;top:230px;width:400px;height:60px;font:16px system-ui}' +
  '#thumb{position:absolute;left:20px;top:320px;width:64px;height:64px;display:block}' +
  '#thumb img{width:64px;height:64px;display:block}' +
  '#video{position:absolute;left:20px;top:410px;width:160px;height:90px;background:#000}' +
  '#vlink{position:absolute;left:220px;top:410px;width:160px;height:90px;display:block}' +
  '#vlink video{width:160px;height:90px;display:block;background:#000}' +
  '#dl{position:absolute;left:500px;top:10px;width:200px;height:40px;line-height:40px;display:block}';

// CTX-001 videos: the test records a short real video once (/make-video: a canvas through MediaRecorder, WebM) and
// stores it here with PUT /video.webm (127.0.0.1 only, at most 4 MB, kept in memory), so the menu page has a
// <video> with a video track and an http(s) address, which "Open / Save / Copy video address" need (Chromium keeps
// them disabled for MediaSource and blob: videos, e.g. YouTube's).
let VIDEO = null;
const MAKE_VIDEO = `
  (async () => {
    try {
      const c = document.createElement('canvas'); c.width = 160; c.height = 90; document.body.append(c);
      const g = c.getContext('2d'); let n = 0;
      const draw = () => { g.fillStyle = 'hsl(' + (n++ * 9 % 360) + ' 70% 50%)'; g.fillRect(0, 0, 160, 90); };
      draw(); const timer = setInterval(draw, 40);
      const types = ['video/webm;codecs=vp8', 'video/webm;codecs=vp9', 'video/webm'];
      const rec = new MediaRecorder(c.captureStream(25), { mimeType: types.find((t) => MediaRecorder.isTypeSupported(t)) });
      const parts = []; rec.ondataavailable = (e) => parts.push(e.data);
      const done = new Promise((r) => (rec.onstop = r));
      rec.start(); await new Promise((r) => setTimeout(r, 1500)); rec.stop(); await done; clearInterval(timer);
      const blob = new Blob(parts, { type: 'video/webm' });
      const res = await fetch('/video.webm', { method: 'PUT', body: blob });
      document.title = res.ok ? 'VIDEO READY ' + blob.size : 'VIDEO FAILED ' + res.status;
    } catch (e) { document.title = 'VIDEO FAILED ' + e; }
  })();`;

function route(path, query) {
  let m;
  if (path === '/favicon.ico') return { type: 'image/png', body: IMAGE };
  if (path === '/image.png') return { type: 'image/png', body: IMAGE };
  if (path === '/menu') {
    return {
      body: page('BasicsMenu',
        '<a id="link" href="/target/linked">Linked page</a>' +
        '<img id="img" src="/image.png" alt="square">' +
        '<p id="text">veyraselection words</p>' +
        '<textarea id="area" spellcheck="true">This is a mispeled wrod</textarea>' +
        '<a id="thumb" href="/target/watch"><img src="/image.png" alt="thumbnail"></a>' +
        '<video id="video" src="/video.webm" controls muted loop playsinline></video>' +
        '<a id="vlink" href="/target/videolink"><video src="/video.webm" muted playsinline></video></a>' +
        '<a id="dl" href="/files/report.txt">Download report</a>',
        '', MENU_STYLE),
    };
  }
  // DL-002: an ordinary download (the server says "attachment"): saved without a dialog while
  // downloads.askWhere is off.
  if (path === '/files/report.txt') {
    return {
      type: 'text/plain',
      headers: { 'Content-Disposition': 'attachment; filename="report.txt"' },
      body: 'Veyra report\n',
    };
  }
  if (path === '/make-video') return { body: page('BasicsMakeVideo', '<h1>Recording</h1>', MAKE_VIDEO) };
  if (path === '/video.webm') return VIDEO ? { type: 'video/webm', body: VIDEO } : null;
  if (path === '/drop') {
    // DND-002: an upload drop zone covering the page. The dropped file's name and first bytes end up in
    // window.__dropped (read by the test through DevTools), like an upload form would see them.
    return {
      body: page('BasicsDrop', '<div id="zone">Drop a file here</div>', `
        const zone = document.getElementById('zone');
        zone.addEventListener('dragover', (e) => { e.preventDefault(); e.dataTransfer.dropEffect = 'copy'; });
        zone.addEventListener('drop', async (e) => {
          e.preventDefault();
          const f = e.dataTransfer.files[0];
          window.__dropped = f ? f.name + ' ' + f.size + ' ' + (await f.text()).slice(0, 200) : 'no file';
          zone.textContent = 'Dropped: ' + window.__dropped;
        });`, '#zone{position:fixed;inset:0;display:grid;place-items:center;border:4px dashed #888}'),
    };
  }
  if (path === '/unload') {
    // UI-032: a page that asks before it is left (once the user typed into it).
    return {
      body: page('BasicsUnload', '<input id="field">',
        "addEventListener('beforeunload', (e) => { e.preventDefault(); e.returnValue = ''; });"),
    };
  }
  if ((m = /^\/target\/([a-z0-9-]{1,40})$/.exec(path))) {
    return { body: page(`Target ${m[1]}`, `<h1>${esc(m[1])}</h1>`) };
  }
  if (path === '/search') {
    return { body: page(`Search ${query.get('q') || ''}`, `<h1>search: ${esc(query.get('q') || '')}</h1>`) };
  }
  return null;
}

function handler(req, res) {
  if (req.method === 'PUT' && req.url === '/video.webm') {
    const parts = [];
    let size = 0;
    req.on('data', (d) => {
      size += d.length;
      if (size > 4 * 1024 * 1024) req.destroy();
      else parts.push(d);
    });
    req.on('end', () => {
      VIDEO = Buffer.concat(parts);
      res.writeHead(204);
      res.end();
    });
    return;
  }
  let r = null;
  try {
    const u = new URL(req.url, 'http://127.0.0.1');
    r = req.method === 'GET' ? route(u.pathname, u.searchParams) : null;
  } catch {
    r = null;
  }
  if (!r) {
    res.writeHead(404, { 'Content-Type': 'text/plain' });
    res.end('404');
    return;
  }
  res.writeHead(200, {
    'Content-Type': r.type || 'text/html; charset=utf-8',
    'Cache-Control': 'no-store',
    ...(r.headers || {}),
  });
  res.end(r.body);
}

const server = http.createServer(handler);
server.listen(0, '127.0.0.1', () => {
  fs.writeFileSync(portFile, String(server.address().port));
  setInterval(() => {
    if (fs.existsSync(portFile + '.stop')) process.exit(0);
  }, 500);
});
process.on('SIGTERM', () => process.exit(0));
process.on('SIGINT', () => process.exit(0));
