// Local fixture server for tests/privacy/privacy_e2e.ps1 (--veyra-privacy-test). Listens on 127.0.0.1 (and
// [::1] when available) on one port, so http://127.0.0.1:<port> and http://localhost:<port> are two different
// sites for the browser; both are potentially trustworthy origins, so SameSite=None; Secure cookies work over
// plain HTTP. No external hosts, no files served from disk. Every request is appended as one JSON line to <log>.
// The port is written to <portfile>. Stops on SIGTERM/SIGINT or when <portfile>.stop exists.
//
//   /privacy/top.html?phase=N   the test page (first party); reports results in document.title
//   /privacy/third.html         third-party frame: Set-Cookie srv=1 (SameSite=None; Secure), sets tp=1 by script
//   /privacy/cookies            {cookie}: the Cookie header the server received
//   /privacy/referer            {referer}: the Referer header (CORS: *)
//   /privacy/popup.html         target of the window.open check
//   /autoplay/page.html?phase=N autoplay test page (MED-005, tests/privacy/autoplay_e2e.ps1)
//   /autoplay/silence.wav       silent audio for it
//
// usage: node privacy_server.js <log> <portfile>
'use strict';
const fs = require('fs');
const http = require('http');
const path = require('path');

const [logFile, portFile] = process.argv.slice(2).map((p) => path.resolve(p));
if (!logFile || !portFile) {
  console.error('usage: node privacy_server.js <log> <portfile>');
  process.exit(2);
}

const TOP = `<!doctype html>
<html><head><meta charset="utf-8"><title>privacy test</title></head>
<body><h1>Veyra privacy test</h1>
<script>
(async () => {
  const phase = new URLSearchParams(location.search).get('phase') || '1';
  const third = location.protocol + '//localhost:' + location.port;
  const r = {};
  const report = () => {
    document.title = 'PRIVACYTEST' + phase + ' ' + Object.entries(r).map(([k, v]) => k + '=' + v).join(' ');
  };
  try {
    // First-party cookie (control: cookies work at all).
    document.cookie = 'fp=1; path=/; max-age=3600';
    r.firstparty = document.cookie.includes('fp=1') ? 1 : 0;

    // Third-party cookies: a frame of another site sets and reads cookies.
    const tp = await new Promise((resolve) => {
      addEventListener('message', (e) => {
        if (e.origin === third && e.data && e.data.tp) resolve(e.data);
      });
      const f = document.createElement('iframe');
      f.src = third + '/privacy/third.html';
      document.body.appendChild(f);
      setTimeout(() => resolve({ timeout: 1 }), 6000);
    });
    r.tpjs = tp.js ? 1 : 0;
    r.tpsrv = tp.srv ? 1 : 0;
    r.tpsent = tp.sent ? 1 : 0;
    if (tp.timeout) r.tptimeout = 1;

    // Referrer: cross-origin with a page-requested unsafe-url policy, cross-origin default, same-origin.
    const echo = async (url, opts) => {
      try {
        const res = await fetch(url, opts);
        return (await res.json()).referer;
      } catch (e) {
        return 'ERR';
      }
    };
    const cross = await echo(third + '/privacy/referer', { referrerPolicy: 'unsafe-url' });
    const crossDefault = await echo(third + '/privacy/referer');
    const same = await echo('/privacy/referer', { referrerPolicy: 'unsafe-url' });
    r.refcap = cross === location.origin + '/' ? 1 : 0;
    r.refcapv = encodeURIComponent(cross);
    r.refdefault = crossDefault === location.origin + '/' ? 1 : 0;
    r.refsame = same === location.href ? 1 : 0;

    // WebRTC: no STUN server; candidates must not carry an address.
    r.webrtc = await (async () => {
      try {
        const pc = new RTCPeerConnection({ iceServers: [] });
        pc.createDataChannel('x');
        const cands = [];
        pc.onicecandidate = (e) => {
          if (e.candidate && e.candidate.candidate) cands.push(e.candidate.candidate);
        };
        await pc.setLocalDescription(await pc.createOffer());
        await new Promise((res) => {
          if (pc.iceGatheringState === 'complete') res();
          pc.onicegatheringstatechange = () => {
            if (pc.iceGatheringState === 'complete') res();
          };
          setTimeout(res, 4000);
        });
        const sdp = pc.localDescription ? pc.localDescription.sdp : '';
        pc.close();
        const leaks = cands.filter((c) => {
          const a = (c.split(' ')[4] || '');
          return a && !a.endsWith('.local') && a !== '0.0.0.0';
        });
        const sdpLeak = (sdp.match(/c=IN IP[46] \\S+/g) || []).some((l) => !/ (0\\.0\\.0\\.0|::)$/.test(l));
        return 'n' + cands.length + (leaks.length || sdpLeak ? 'leak' : 'ok');
      } catch (e) {
        return 'err';
      }
    })();

    // Pop-up without a user gesture.
    const w = window.open('/privacy/popup.html?phase=' + phase);
    r.popupnull = w === null ? 1 : 0;

    // External protocols (the browser's test mode never hands them to the OS).
    for (const u of ['veyra-e2e-test:probe', 'search-ms:query=veyra', 'mailto:nobody@example.invalid']) {
      const f = document.createElement('iframe');
      f.src = u;
      f.style.display = 'none';
      document.body.appendChild(f);
    }

    // file:// from a web page: fetch and a frame (the browser watches frames).
    try {
      await fetch('file:///C:/Windows/win.ini');
      r.filefetch = 1;
    } catch (e) {
      r.filefetch = 0;
    }
    const fi = document.createElement('iframe');
    fi.src = 'file:///C:/Windows/win.ini';
    document.body.appendChild(fi);
    await new Promise((res) => setTimeout(res, 1500));
  } catch (e) {
    r.error = encodeURIComponent(String(e));
  }
  report();
})();
</script></body></html>`;

const THIRD = `<!doctype html><meta charset="utf-8"><title>third</title>
<script>
(async () => {
  document.cookie = 'tp=1; SameSite=None; Secure; path=/; max-age=3600';
  const js = document.cookie.includes('tp=1');
  const srv = document.cookie.includes('srv=1');
  let sent = false;
  try {
    const res = await fetch('/privacy/cookies', { credentials: 'include' });
    sent = ((await res.json()).cookie || '').includes('srv=1');
  } catch (e) {}
  parent.postMessage({ tp: 1, js, srv, sent }, '*');
})();
</script>`;

const POPUP = '<!doctype html><meta charset="utf-8"><title>popup</title><p>popup</p>';

// MED-005 (tests/privacy/autoplay_e2e.ps1): 4 s of silent 8 kHz 16-bit mono PCM. The browser's autoplay rules
// treat an unmuted element as audible whatever its samples are, so the test makes no noise.
const SILENT_WAV = (() => {
  const rate = 8000;
  const data = rate * 2 * 4;
  const b = Buffer.alloc(44 + data);
  b.write('RIFF', 0, 'ascii');
  b.writeUInt32LE(36 + data, 4);
  b.write('WAVEfmt ', 8, 'ascii');
  b.writeUInt32LE(16, 16);
  b.writeUInt16LE(1, 20);         // PCM
  b.writeUInt16LE(1, 22);         // mono
  b.writeUInt32LE(rate, 24);
  b.writeUInt32LE(rate * 2, 28);  // byte rate
  b.writeUInt16LE(2, 32);         // block align
  b.writeUInt16LE(16, 34);        // bits per sample
  b.write('data', 36, 'ascii');
  b.writeUInt32LE(data, 40);
  return b;
})();

// /autoplay/page.html?phase=N: an unmuted <video autoplay>, a muted one, and a probe whose play() is called
// without a user gesture. Title: "AUTOPLAYTEST<N> sound=paused|playing muted=... probe=ok|<error name>
// ready=<readyState>". A click anywhere plays a fourth video ("AUTOPLAYTEST<N>C clickplay=ok|<error name>").
const AUTOPLAY = `<!doctype html>
<html><head><meta charset="utf-8"><title>autoplay test</title>
<style>body{margin:0;font:14px system-ui}video{width:160px;height:90px;background:#ccc}
#zone{position:fixed;left:0;top:120px;right:0;bottom:0;background:#eef}</style></head>
<body>
<video id="sound" autoplay loop playsinline src="/autoplay/silence.wav"></video>
<video id="muted" autoplay muted loop playsinline src="/autoplay/silence.wav"></video>
<video id="probe" loop playsinline preload="auto" src="/autoplay/silence.wav"></video>
<video id="clicked" loop playsinline preload="auto" src="/autoplay/silence.wav"></video>
<div id="zone">click area</div>
<script>
(async () => {
  const phase = new URLSearchParams(location.search).get('phase') || '1';
  const $ = (id) => document.getElementById(id);
  const settle = (el, ms) => new Promise((res) => {
    if (!el.paused && el.readyState > 2) return res();
    el.addEventListener('playing', res, { once: true });
    el.addEventListener('error', res, { once: true });
    setTimeout(res, ms);
  });
  const play = (el) => el.play().then(() => 'ok', (e) => (e && e.name) || 'error');
  await settle($('muted'), 6000);
  await settle($('sound'), 1500);
  const r = {
    sound: $('sound').paused ? 'paused' : 'playing',
    muted: $('muted').paused ? 'paused' : 'playing',
    probe: await play($('probe')),
    ready: $('sound').readyState,
  };
  if ($('sound').error) r.error = $('sound').error.code;
  document.addEventListener('click', async () => {
    document.title = 'AUTOPLAYTEST' + phase + 'C clickplay=' + (await play($('clicked')));
  }, { once: true });
  document.title = 'AUTOPLAYTEST' + phase + ' ' + Object.entries(r).map(([k, v]) => k + '=' + v).join(' ');
})();
</script></body></html>`;

function handle(req, res) {
  let status = 200;
  let type = 'text/html; charset=utf-8';
  let body = '';
  const headers = { 'Cache-Control': 'no-store' };
  const url = new URL(req.url, 'http://127.0.0.1');
  switch (url.pathname) {
    case '/privacy/top.html':
      body = TOP;
      break;
    case '/privacy/third.html':
      body = THIRD;
      headers['Set-Cookie'] = 'srv=1; SameSite=None; Secure; Path=/; Max-Age=3600';
      break;
    case '/privacy/cookies':
      type = 'application/json';
      body = JSON.stringify({ cookie: req.headers.cookie || '' });
      break;
    case '/privacy/referer':
      type = 'application/json';
      body = JSON.stringify({ referer: req.headers.referer || '' });
      headers['Access-Control-Allow-Origin'] = '*';
      break;
    case '/privacy/popup.html':
      body = POPUP;
      break;
    case '/autoplay/page.html':
      body = AUTOPLAY;
      break;
    case '/autoplay/silence.wav':
      type = 'audio/wav';
      body = SILENT_WAV;
      break;
    default:
      status = 404;
      type = 'text/plain';
      body = 'not found';
  }
  fs.appendFileSync(logFile, JSON.stringify({
    time: Date.now(),
    host: req.headers.host || '',
    path: url.pathname,
    status,
    referer: req.headers.referer || '',
    cookie: req.headers.cookie || '',
    gpc: req.headers['sec-gpc'] || '',
  }) + '\n');
  res.writeHead(status, { 'Content-Type': type, ...headers });
  res.end(body);
}

const v4 = http.createServer(handle);
v4.listen(0, '127.0.0.1', () => {
  const port = v4.address().port;
  // localhost may resolve to ::1 first; serve it there too when IPv6 loopback exists.
  const v6 = http.createServer(handle);
  v6.on('error', () => {});
  v6.listen(port, '::1', () => {});
  fs.writeFileSync(portFile, String(port));
  const stop = () => process.exit(0);
  process.on('SIGTERM', stop);
  process.on('SIGINT', stop);
  setInterval(() => {
    if (fs.existsSync(portFile + '.stop')) stop();
  }, 300);
});
