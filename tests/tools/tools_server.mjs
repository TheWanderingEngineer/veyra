// Fixture server of tests/tools/tools_e2e.ps1 and tools_e2e_mac.sh (DL-008, DL-009, EXT-011) on 127.0.0.1:
//   /page                 a plain page (also reached as www.example.com through --host-resolver-rules: site access)
//   /dl/<name>            a download (Content-Disposition: attachment) whose first bytes are a real file signature
// node tools_server.mjs --port-file <file>
import { createServer } from 'node:http';
import { writeFileSync } from 'node:fs';

const arg = (name) => {
  const i = process.argv.indexOf(name);
  return i > 0 ? process.argv[i + 1] : '';
};

const bytes = (...parts) => Buffer.concat(parts.map((p) => (typeof p === 'string' ? Buffer.from(p, 'latin1') : Buffer.from(p))));
const pad = (b, n = 256) => Buffer.concat([b, Buffer.alloc(Math.max(0, n - b.length), 0x20)]);
const PNG = [0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0, 0, 0, 13, 0x49, 0x48, 0x44, 0x52];
const ZIP = [0x50, 0x4b, 0x03, 0x04, 20, 0, 0, 0];

// name -> [MIME type, body]. The expected categories are in tools_cdp.mjs.
export const FILES = {
  'report.pdf': ['application/pdf', pad(bytes('%PDF-1.4\n%fixture\n'))],
  'تقرير سنوي.docx': ['application/vnd.openxmlformats-officedocument.wordprocessingml.document', pad(bytes(ZIP, '[Content_Types].xml'))],
  'notes.txt': ['text/plain', pad(bytes('Plain notes for the downloads test.\n'))],
  'photo.png': ['image/png', pad(bytes(PNG))],
  'mystery.bin': ['application/octet-stream', pad(bytes(PNG))],
  'song.mp3': ['audio/mpeg', pad(bytes('ID3', [4, 0, 0, 0, 0, 0, 0]))],
  'clip.mp4': ['video/mp4', pad(bytes([0, 0, 0, 0x18], 'ftypisom', [0, 0, 2, 0], 'isomiso2'))],
  'archive.zip': ['application/zip', pad(bytes(ZIP, 'folder/'))],
  'data.json': ['application/json', pad(bytes('{"fixture": true, "items": [1, 2, 3]}\n'))],
};

const server = createServer((req, res) => {
  const path = decodeURIComponent((req.url ?? '/').split('?')[0]);
  if (path === '/page') {
    res.writeHead(200, { 'content-type': 'text/html; charset=utf-8' });
    res.end('<!doctype html><title>Tools fixture</title><h1>Tools fixture page</h1>');
    return;
  }
  const name = path.startsWith('/dl/') ? path.slice(4) : '';
  const file = FILES[name];
  if (!file) {
    res.writeHead(404, { 'content-type': 'text/plain' });
    res.end('not found');
    return;
  }
  res.writeHead(200, {
    'content-type': file[0],
    'content-length': file[1].length,
    'content-disposition': `attachment; filename="download.bin"; filename*=UTF-8''${encodeURIComponent(name)}`,
  });
  res.end(file[1]);
});

server.listen(0, '127.0.0.1', () => {
  const port = server.address().port;
  const out = arg('--port-file');
  if (out) writeFileSync(out, String(port));
  console.log(`tools fixture server on ${port}`);
});
