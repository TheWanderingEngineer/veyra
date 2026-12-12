// Loopback page for tests/security/dangerous_download_probe.ps1: a web page that starts downloads of file
// types that are dangerous to keep on disk (security audit 2026-12-12, S7), without any user action.
// Usage: node dangerous_download_server.js <port> [first file name]
'use strict';
const http = require('http');

const port = process.argv[2];
if (!/^\d+$/.test(port || '')) {
  console.error('usage: node dangerous_download_server.js <port>');
  process.exit(2);
}

// Harmless contents; only the names and types matter. .library-ms / .searchConnector-ms / .url are the
// types Explorer reads when it merely lists the folder (credential leak class); .exe is the usual one.
const files = {
  'probe.library-ms': ['application/octet-stream',
    '<?xml version="1.0" encoding="UTF-8"?><libraryDescription xmlns="http://schemas.microsoft.com/windows/2009/library"></libraryDescription>'],
  'probe.searchConnector-ms': ['application/octet-stream', '<?xml version="1.0"?><searchConnectorDescription/>'],
  'probe.url': ['application/octet-stream', '[InternetShortcut]\r\nURL=https://example.invalid/\r\n'],
  'probe.exe': ['application/x-msdownload', 'MZ-not-a-real-program'],
  'probe.txt': ['text/plain', 'control file'],
};

// The file named second on the command line goes first (Chromium lets a page start one download without a
// user gesture; later ones may be held as "multiple downloads").
const first = process.argv[3];
const names = Object.keys(files).sort((a, b) => (b === first) - (a === first));
const page = `<!doctype html><meta charset="utf-8"><title>DL-PROBE</title>
<script>
const names = ${JSON.stringify(names)};
let i = 0;
function next() {
  if (i >= names.length) { document.title = 'DL-PROBE-DONE'; return; }
  const a = document.createElement('a');
  a.href = '/f/' + names[i]; a.download = names[i]; document.body.appendChild(a); a.click();
  i++; setTimeout(next, 700);
}
window.addEventListener('load', () => setTimeout(next, 500));
</script><body>download probe</body>`;

http.createServer((req, res) => {
  const m = /^\/f\/([\w.-]+)$/.exec(req.url || '');
  if (m && files[m[1]]) {
    const [type, body] = files[m[1]];
    res.writeHead(200, { 'Content-Type': type, 'Content-Disposition': `attachment; filename="${m[1]}"` });
    res.end(body);
    return;
  }
  res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8', 'Cache-Control': 'no-store' });
  res.end(page);
}).listen(Number(port), '127.0.0.1');
