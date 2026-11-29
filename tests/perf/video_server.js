// Local video pages for tests/perf/measure_video.ps1 -Local (no network: 127.0.0.1 only).
//   node video_server.js <portfile> <video file>
// /make: records a 1080p60 test video in the page (a moving pattern on a canvas through MediaRecorder: H.264 if the
// build has it, else VP9 / VP8) and stores it with PUT /video (saved to <video file>, reused by later runs).
// /play: that video, muted and looping, filling the window. /hang: a page that never finishes loading (the tab
// keeps its loading spinner in the sidebar). Stops on SIGTERM/SIGINT or when <portfile>.stop exists.
'use strict';
const fs = require('fs');
const http = require('http');

const [portFile, videoFile] = process.argv.slice(2);
if (!portFile || !videoFile) {
  console.error('usage: node video_server.js <portfile> <video file>');
  process.exit(2);
}

const page = (title, body, script = '') =>
  `<!doctype html><meta charset=utf-8><title>${title}</title>` +
  '<style>html,body{margin:0;height:100%;background:#000;color:#fff;font:16px system-ui;overflow:hidden}' +
  'video{width:100vw;height:100vh;display:block;object-fit:contain}</style><body>' + body +
  (script ? `<script>${script}</script>` : '');

const MAKE = `
(async () => {
  try {
    const c = document.createElement('canvas'); c.width = 1920; c.height = 1080; document.body.append(c);
    c.style.width = '480px';
    const g = c.getContext('2d');
    let n = 0;
    const draw = () => {
      n++;
      g.fillStyle = '#123'; g.fillRect(0, 0, 1920, 1080);
      for (let i = 0; i < 12; i++) {
        g.fillStyle = 'hsl(' + ((i * 30 + n * 3) % 360) + ' 70% 55%)';
        g.fillRect(((n * (4 + i)) % 2120) - 200, i * 90, 200, 80);
      }
      g.fillStyle = '#fff'; g.font = 'bold 120px system-ui'; g.fillText('frame ' + n, 700, 600);
      requestAnimationFrame(draw);
    };
    requestAnimationFrame(draw);
    const types = ['video/mp4;codecs=avc1.640028', 'video/webm;codecs=vp9', 'video/webm;codecs=vp8'];
    const mimeType = types.find((t) => MediaRecorder.isTypeSupported(t));
    const rec = new MediaRecorder(c.captureStream(60), { mimeType, videoBitsPerSecond: 8000000 });
    const parts = []; rec.ondataavailable = (e) => parts.push(e.data);
    const done = new Promise((r) => (rec.onstop = r));
    rec.start(1000); await new Promise((r) => setTimeout(r, 45000)); rec.stop(); await done;
    const blob = new Blob(parts, { type: mimeType.split(';')[0] });
    const res = await fetch('/video?type=' + encodeURIComponent(blob.type), { method: 'PUT', body: blob });
    document.title = res.ok ? 'VIDEO READY ' + mimeType + ' ' + blob.size : 'VIDEO FAILED ' + res.status;
  } catch (e) { document.title = 'VIDEO FAILED ' + e; }
})();`;

let videoType = fs.existsSync(videoFile + '.type') ? fs.readFileSync(videoFile + '.type', 'utf8') : 'video/mp4';

function handler(req, res) {
  const u = new URL(req.url, 'http://127.0.0.1');
  if (req.method === 'PUT' && u.pathname === '/video') {
    const parts = [];
    let size = 0;
    req.on('data', (d) => {
      size += d.length;
      if (size > 200 * 1024 * 1024) req.destroy();
      else parts.push(d);
    });
    req.on('end', () => {
      videoType = /^video\/(mp4|webm)$/.test(u.searchParams.get('type') || '') ? u.searchParams.get('type') : 'video/webm';
      fs.writeFileSync(videoFile, Buffer.concat(parts));
      fs.writeFileSync(videoFile + '.type', videoType);
      res.writeHead(204);
      res.end();
    });
    return;
  }
  if (req.method !== 'GET') {
    res.writeHead(405);
    res.end();
    return;
  }
  if (u.pathname === '/make') {
    res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8' });
    res.end(page('VideoMake', '', MAKE));
  } else if (u.pathname === '/play') {
    res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8' });
    res.end(page('VideoPlay', '<video src="/video" muted loop autoplay playsinline></video>'));
  } else if (u.pathname === '/video' && fs.existsSync(videoFile)) {
    // Range support, so the media pipeline can seek and loop.
    const size = fs.statSync(videoFile).size;
    const m = /^bytes=(\d+)-(\d*)$/.exec(req.headers.range || '');
    if (m) {
      const start = Number(m[1]);
      const end = m[2] ? Math.min(Number(m[2]), size - 1) : size - 1;
      res.writeHead(206, { 'Content-Type': videoType, 'Content-Range': `bytes ${start}-${end}/${size}`,
                           'Content-Length': end - start + 1, 'Accept-Ranges': 'bytes' });
      fs.createReadStream(videoFile, { start, end }).pipe(res);
    } else {
      res.writeHead(200, { 'Content-Type': videoType, 'Content-Length': size, 'Accept-Ranges': 'bytes' });
      fs.createReadStream(videoFile).pipe(res);
    }
  } else if (u.pathname === '/hang') {
    // Headers and a title, then the body never ends.
    res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8' });
    res.write('<!doctype html><title>VideoHang</title><p>Still loading');
  } else {
    res.writeHead(404);
    res.end();
  }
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
