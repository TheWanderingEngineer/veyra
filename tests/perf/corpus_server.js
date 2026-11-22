// Local 20-tab corpus for PERF-011 (tests/perf/compare_browsers.ps1 -Scenarios corpus). A stand-in for the public
// corpus in docs/PERF_REFERENCE.md section 5 (news, video, docs, web apps) that needs no internet (TST-004), so
// Veyra and Chrome load byte-identical pages. Every page is generated here, deterministically (seeded), no files
// are served. Listens on 127.0.0.1 only; writes the port to <portfile>; stops on SIGTERM/SIGINT or when
// <portfile>.stop exists.
//
// Pages /c/1 .. /c/20:
//   news (1-4, 17-18)   article text, 40 inline SVG "photos", a sticky header, ~120 KB of markup
//   video (5-6)         a canvas "player" animating for 10 s, then paused (no media decoder needed)
//   docs (7-12)         long reference pages: ~2000 paragraphs, tables, code blocks
//   web apps (13-16)    a JS heap of ~15-25 MB (objects, typed arrays), a 3000-cell DOM grid, a running timer
//   search (19)         result list
//   local dev (20)      small SPA-like page with a module script
//
// usage: node corpus_server.js <portfile>
'use strict';
const fs = require('fs');
const http = require('http');

const portFile = process.argv[2];
if (!portFile) {
  console.error('usage: node corpus_server.js <portfile>');
  process.exit(2);
}

let seed = 1;
const rnd = () => ((seed = (seed * 1103515245 + 12345) % 2147483648) / 2147483648);
const WORDS = ('lorem ipsum dolor sit amet consectetur adipiscing elit sed do eiusmod tempor incididunt ut labore et ' +
  'dolore magna aliqua browser memory privacy tab window render layout paint network cache cookie storage script ' +
  'style event frame process thread engine shield tracker request response').split(' ');
const sentence = (n) => Array.from({ length: n }, () => WORDS[Math.floor(rnd() * WORDS.length)]).join(' ');
const para = (n) => `<p>${sentence(n)}.</p>`;
const svg = (i) => `<svg width="320" height="180" viewBox="0 0 320 180"><rect width="320" height="180" fill="hsl(${
  (i * 37) % 360},60%,70%)"/><circle cx="${80 + (i * 13) % 160}" cy="90" r="${30 + i % 40}" fill="hsl(${(i * 71) % 360},70%,40%)"/>` +
  `<text x="10" y="170" font-size="14">photo ${i}</text></svg>`;
const shell = (title, body, script = '') =>
  `<!doctype html><html lang="en"><head><meta charset="utf-8"><title>${title}</title>` +
  `<style>body{font:16px system-ui;margin:0}header{position:sticky;top:0;background:#123;color:#fff;padding:12px}` +
  `main{max-width:900px;margin:auto;padding:16px}table{border-collapse:collapse}td{border:1px solid #ccc;padding:2px 6px}` +
  `.grid{display:grid;grid-template-columns:repeat(30,1fr);gap:1px}.grid div{background:#eef;font-size:10px}</style>` +
  `</head><body><header>${title}</header><main>${body}</main>${script ? `<script>${script}</script>` : ''}</body></html>`;

function news(n) {
  let b = `<h1>Headline ${n}: ${sentence(8)}</h1>`;
  for (let i = 0; i < 40; i++) b += svg(n * 100 + i) + para(60) + para(40);
  return shell(`News ${n}`, b, `setInterval(()=>{document.title='News ${n} '+new Date().getSeconds()},30000);`);
}
function video(n) {
  return shell(`Video ${n}`, `<h1>Video ${n}</h1><canvas id=c width=854 height=480></canvas>${para(80)}`,
    `const c=document.getElementById('c').getContext('2d');const t0=performance.now();` +
    `function f(t){c.fillStyle='hsl('+(t/10%360)+',60%,50%)';c.fillRect(0,0,854,480);c.fillStyle='#fff';` +
    `c.fillText('frame '+Math.round(t),20,30);if(t-t0<10000)requestAnimationFrame(f);}requestAnimationFrame(f);`);
}
function docs(n) {
  let b = `<h1>Reference ${n}</h1>`;
  for (let s = 0; s < 100; s++) {
    b += `<h2>Section ${s}</h2>` + para(50) + para(70) + `<pre><code>function f${s}(a, b) {\n  return a + b * ${s};\n}</code></pre>`;
    if (s % 5 === 0) {
      b += '<table>';
      for (let r = 0; r < 20; r++) b += `<tr><td>${sentence(2)}</td><td>${sentence(4)}</td><td>${r * s}</td></tr>`;
      b += '</table>';
    }
    for (let k = 0; k < 15; k++) b += para(30);
  }
  return shell(`Docs ${n}`, b);
}
function app(n) {
  const mb = 15 + (n % 3) * 5;
  return shell(`App ${n}`, `<h1>Web app ${n}</h1><div class=grid id=g></div>`,
    `window.state={rows:[],buf:[]};for(let i=0;i<${mb * 6000};i++)state.rows.push({id:i,name:'row '+i,v:Math.random()});` +
    `for(let i=0;i<${mb};i++)state.buf.push(new Float64Array(16384).fill(i));` +
    `const g=document.getElementById('g');for(let i=0;i<3000;i++){const d=document.createElement('div');d.textContent=i;g.appendChild(d);}` +
    `setInterval(()=>{const d=g.children[Math.floor(Math.random()*3000)];d.textContent=Date.now()%1000;},5000);`);
}
function search() {
  let b = '<h1>Results</h1>';
  for (let i = 0; i < 30; i++) b += `<h3><a href="#r${i}">${sentence(6)}</a></h3>` + para(30);
  return shell('Search', b);
}
function dev() {
  return shell('Local dev app', '<div id=app></div>',
    `const s={n:0};const r=()=>{document.getElementById('app').innerHTML='<h1>Counter '+s.n+'</h1>'};r();setInterval(()=>{s.n++;r()},10000);`);
}

const cache = new Map();
function render(n) {
  if (cache.has(n)) return cache.get(n);
  seed = n * 7919;
  let html;
  if ([1, 2, 3, 4, 17, 18].includes(n)) html = news(n);
  else if (n === 5 || n === 6) html = video(n);
  else if (n >= 7 && n <= 12) html = docs(n);
  else if (n >= 13 && n <= 16) html = app(n);
  else if (n === 19) html = search();
  else html = dev();
  cache.set(n, html);
  return html;
}

function handler(req, res) {
  const m = /^\/c\/(\d+)$/.exec(req.url.split('?')[0]);
  const n = m ? Number(m[1]) : 0;
  if (req.method !== 'GET' || n < 1 || n > 20) {
    res.writeHead(404, { 'Content-Type': 'text/plain' });
    res.end('404');
    return;
  }
  res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8', 'Cache-Control': 'no-store' });
  res.end(render(n));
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
