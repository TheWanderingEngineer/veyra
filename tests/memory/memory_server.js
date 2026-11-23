// Test pages for tests/memory/memory_e2e.ps1 and measure_sleep.ps1 (sleeping tabs, MEM-001..004). Listens on the
// loopback addresses only (127.0.0.1 and ::1, so "localhost" works for the never-sleep check; nothing is reachable
// from the network and no firewall prompt appears). Writes the port to <portfile>; stops on SIGTERM/SIGINT or when
// <portfile>.stop exists. GET only; every page is generated here (no files are served).
//
// usage: node memory_server.js <portfile>
'use strict';
const fs = require('fs');
const http = require('http');

const portFile = process.argv[2];
if (!portFile) {
  console.error('usage: node memory_server.js <portfile>');
  process.exit(2);
}

// 1x1 PNG: the /favicon.ico every page falls back to (the placeholder keeps it).
const FAVICON = Buffer.from(
  'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg==', 'base64');

const esc = (s) => String(s).replace(/[&<>"']/g, (c) => `&#${c.charCodeAt(0)};`);
const page = (title, body, script = '') =>
  `<!doctype html><meta charset=utf-8><title>${esc(title)}</title>` +
  `<style>body{font:16px system-ui;margin:2em}</style>${body}` + (script ? `<script>${script}</script>` : '');

// Silent PCM WAV (1 s, 8 kHz, 8-bit): audible by the browser's definition (playing, not muted, volume > 0) without
// making a sound on the test machine.
const SILENT_WAV_JS = `
  const n = 8000, b = new Uint8Array(44 + n), v = new DataView(b.buffer);
  const s = (o, t) => [...t].forEach((c, i) => b[o + i] = c.charCodeAt(0));
  s(0, 'RIFF'); v.setUint32(4, 36 + n, true); s(8, 'WAVEfmt '); v.setUint32(16, 16, true); v.setUint16(20, 1, true);
  v.setUint16(22, 1, true); v.setUint32(24, 8000, true); v.setUint32(28, 8000, true); v.setUint16(32, 1, true);
  v.setUint16(34, 8, true); s(36, 'data'); v.setUint32(40, n, true); b.fill(128, 44);
  const url = URL.createObjectURL(new Blob([b], {type: 'audio/wav'}));`;

function route(path) {
  let m;
  if (path === '/favicon.ico') return { type: 'image/png', body: FAVICON };
  if ((m = /^\/page\/([a-z0-9-]{1,40})$/.exec(path))) {
    return { body: page(`Mem ${m[1]}`, `<h1>${esc(m[1])}</h1>`) };
  }
  if (path === '/tall') {
    const rows = Array.from({ length: 400 }, (_, i) => `<p style="height:50px;margin:0">Row ${i}</p>`).join('');
    return { body: page('MemTall', rows) };
  }
  if (path === '/audio') {
    return {
      body: page('MemAudio', '<h1>Audio</h1>', `${SILENT_WAV_JS}
        const a = document.createElement('audio');
        a.src = url; a.loop = true; a.volume = 0.5; document.body.append(a);
        a.play().then(() => document.body.dataset.playing = '1', (e) => document.title = 'MemAudioBlocked ' + e.name);`),
    };
  }
  if (path === '/audio-frame') {
    // TAB-005: the audio page from the other site (localhost), in its own renderer process.
    return {
      body: page('MemAudioFrame', '<h1>Audio in a frame</h1>',
        "const f = document.createElement('iframe'); f.src = 'http://localhost:' + location.port + '/audio'; document.body.append(f);"),
    };
  }
  if (path === '/form') {
    return { body: page('MemForm', '<form><input name=q value=""><textarea name=t></textarea></form>') };
  }
  if (path === '/unload') {
    return {
      body: page('MemUnload', '<h1>Unsaved changes</h1>',
        "addEventListener('beforeunload', (e) => { e.preventDefault(); e.returnValue = ''; });"),
    };
  }
  if (path === '/camera') {
    return {
      body: page('MemCamera', '<h1>Camera</h1><video muted autoplay playsinline width=160></video>',
        "navigator.mediaDevices.getUserMedia({video: true}).then((s) => { const v = document.querySelector('video');" +
        " v.srcObject = s; document.title = 'MemCameraOn'; }," +
        " (e) => { document.title = 'MemCameraErr ' + e.name; });"),
    };
  }
  if ((m = /^\/private\/([a-z0-9]{1,64})$/.exec(path))) {
    return { body: page('MemPrivate', `<p>${esc(m[1])}</p>`) };
  }
  if ((m = /^\/heavy\/(\d{1,3})$/.exec(path))) {
    // A page with a busy-ish footprint: ~24 MB of JS heap data, 4000 DOM nodes and a drawn 1024x1024 canvas.
    return {
      body: page(`MemHeavy ${m[1]}`, '<canvas id=c width=1024 height=1024></canvas><div id=d></div>', `
        window.keep = []; for (let i = 0; i < 6; i++) { const a = new Float64Array(512 * 1024); for (let j = 0; j < a.length; j++) a[j] = Math.random(); keep.push(a); }
        const d = document.getElementById('d'); for (let i = 0; i < 4000; i++) { const p = document.createElement('p'); p.textContent = 'Item ' + i + ' ' + Math.random(); d.append(p); }
        const g = document.getElementById('c').getContext('2d'); for (let i = 0; i < 2000; i++) { g.fillStyle = '#' + (Math.random() * 0xffffff | 0).toString(16).padStart(6, '0'); g.fillRect(Math.random() * 1024, Math.random() * 1024, 40, 40); }`),
    };
  }
  return null;
}

function handler(req, res) {
  let r = null;
  try {
    r = req.method === 'GET' ? route(new URL(req.url, 'http://127.0.0.1').pathname) : null;
  } catch {
    r = null;
  }
  if (!r) {
    res.writeHead(404, { 'Content-Type': 'text/plain' });
    res.end('404');
    return;
  }
  res.writeHead(200, { 'Content-Type': r.type || 'text/html; charset=utf-8', 'Cache-Control': 'no-store' });
  res.end(r.body);
}

const v4 = http.createServer(handler);
v4.listen(0, '127.0.0.1', () => {
  const port = v4.address().port;
  const v6 = http.createServer(handler);
  v6.on('error', () => {}); // No IPv6 loopback: "localhost" still resolves to 127.0.0.1.
  v6.listen(port, '::1', () => {});
  fs.writeFileSync(portFile, String(port));
  setInterval(() => {
    if (fs.existsSync(portFile + '.stop')) process.exit(0);
  }, 500);
});
process.on('SIGTERM', () => process.exit(0));
process.on('SIGINT', () => process.exit(0));
