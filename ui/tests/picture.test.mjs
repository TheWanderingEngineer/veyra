// Covers: PRF-003 (profile pictures: the editor's file checks by signature, header sizes, crop geometry, the
// encoder's size rules and the data URL check shared with lib/profiles.ts and Avatar.svelte).
//
// Run with `npm test`. lib/picture.ts is transpiled with TypeScript (no DOM needed).
import assert from 'node:assert/strict';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const dir = new URL('../node_modules/.cache/veyra-tests/', import.meta.url);
mkdirSync(dir, { recursive: true });
const src = readFileSync(new URL('../src/lib/picture.ts', import.meta.url), 'utf8');
const js = ts.transpileModule(src, { compilerOptions: { target: ts.ScriptTarget.ES2022, module: ts.ModuleKind.ESNext, verbatimModuleSyntax: true } }).outputText;
const file = new URL('picture.mjs', dir);
writeFileSync(file, js);
const P = await import(file.href);

const bytes = (...parts) => new Uint8Array(parts.flatMap((p) => (typeof p === 'string' ? [...p].map((c) => c.charCodeAt(0)) : p)));
const pad = (b, n) => {
  const out = new Uint8Array(Math.max(n, b.length));
  out.set(b);
  return out;
};
const be32 = (v) => [(v >>> 24) & 255, (v >>> 16) & 255, (v >>> 8) & 255, v & 255];
const le16 = (v) => [v & 255, (v >> 8) & 255];
const le24 = (v) => [v & 255, (v >> 8) & 255, (v >> 16) & 255];

const png = (w, h) => pad(bytes([0x89], 'PNG', [13, 10, 26, 10], [0, 0, 0, 13], 'IHDR', be32(w), be32(h)), 64);
const gif = (w, h) => pad(bytes('GIF89a', le16(w), le16(h)), 64);
const webpLossy = (w, h) => pad(bytes('RIFF', [0, 0, 0, 0], 'WEBP', 'VP8 ', [0, 0, 0, 0], [0, 0, 0], [0x9d, 0x01, 0x2a], le16(w), le16(h)), 64);
const webpX = (w, h) => pad(bytes('RIFF', [0, 0, 0, 0], 'WEBP', 'VP8X', [10, 0, 0, 0], [0, 0, 0, 0], le24(w - 1), le24(h - 1)), 64);
function webpLossless(w, h) {
  // 14 bits width-1, 14 bits height-1, little endian bit order, after the 0x2f signature.
  const v = (w - 1) | ((h - 1) << 14);
  return pad(bytes('RIFF', [0, 0, 0, 0], 'WEBP', 'VP8L', [0, 0, 0, 0], [0x2f], [v & 255, (v >> 8) & 255, (v >> 16) & 255, (v >>> 24) & 255]), 64);
}
const jpeg = (w, h) =>
  pad(
    bytes([0xff, 0xd8], [0xff, 0xe0, 0, 16], 'JFIF', [0, 1, 1, 0, 0, 1, 0, 1, 0, 0], [0xff, 0xe1, 0, 4, 1, 2], [0xff, 0xc2, 0, 17, 8], [(h >> 8) & 255, h & 255], [(w >> 8) & 255, w & 255], 3),
    64,
  );

test('files are recognized by signature, not name', () => {
  assert.equal(P.sniffImage(png(1, 1)), 'png');
  assert.equal(P.sniffImage(gif(1, 1)), 'gif');
  assert.equal(P.sniffImage(bytes('GIF87a', [1, 0, 1, 0])), 'gif');
  assert.equal(P.sniffImage(webpLossy(1, 1)), 'webp');
  assert.equal(P.sniffImage(jpeg(1, 1)), 'jpeg');
  assert.equal(P.sniffImage(bytes('RIFF', [0, 0, 0, 0], 'AVI LIST')), null);
  assert.equal(P.sniffImage(bytes('<svg xmlns="http://www.w3.org/2000/svg">')), null);
  assert.equal(P.sniffImage(bytes('BM', [0, 0, 0, 0, 0, 0, 0, 0, 0, 0])), null); // BMP is not offered
  assert.equal(P.sniffImage(new Uint8Array(0)), null);
});

test('image sizes come from the header', () => {
  assert.deepEqual(P.imageSize(png(4032, 3024)), { w: 4032, h: 3024 });
  assert.deepEqual(P.imageSize(gif(320, 200)), { w: 320, h: 200 });
  assert.deepEqual(P.imageSize(webpLossy(800, 600)), { w: 800, h: 600 });
  assert.deepEqual(P.imageSize(webpLossless(1000, 750)), { w: 1000, h: 750 });
  assert.deepEqual(P.imageSize(webpX(16383, 9000)), { w: 16383, h: 9000 });
  assert.deepEqual(P.imageSize(jpeg(6000, 4000)), { w: 6000, h: 4000 });
  // A JPEG whose frame header comes after the image data (never valid) or is cut off: unknown.
  assert.equal(P.imageSize(pad(bytes([0xff, 0xd8], [0xff, 0xda, 0, 2]), 64)), null);
  assert.equal(P.imageSize(bytes([0xff, 0xd8, 0xff, 0xe0, 0x40, 0])), null);
});

test('file problems: empty, too big, not an image, too many pixels', () => {
  assert.equal(P.fileProblem(1000, png(512, 512)), null);
  assert.equal(P.fileProblem(1000, jpeg(4000, 3000)), null);
  assert.match(P.fileProblem(0, png(1, 1)), /empty/);
  assert.match(P.fileProblem(P.MAX_INPUT_BYTES + 1, png(1, 1)), /15 MB/);
  assert.equal(P.fileProblem(P.MAX_INPUT_BYTES, png(1, 1)), null);
  assert.match(P.fileProblem(1000, bytes('%PDF-1.7 not an image at all')), /not a PNG/);
  assert.match(P.fileProblem(1000, png(20000, 20000)), /megapixels/);
  assert.match(P.fileProblem(1000, png(0, 10)), /damaged/);
});

test('crop: the image always covers the round window', () => {
  const f = { w: 1200, h: 800, crop: 216 };
  const c0 = P.clampCrop(f, { zoom: 1, x: 0, y: 0 });
  // Zoom 1: the short side fits the window exactly; the long side can move.
  assert.equal(P.scaleOf(f, 1), 216 / 800);
  const right = P.moveBy(f, c0, 1000, 1000);
  assert.equal(right.y, 0, 'no vertical room at zoom 1');
  assert.equal(right.x, (1200 * (216 / 800) - 216) / 2);
  const sq = P.sourceSquare(f, right);
  assert.ok(Math.abs(sq.sx) < 1e-9, 'moved right: the left edge of the image is under the window');
  assert.ok(Math.abs(sq.side - 800) < 1e-9);
  // Zoom limits: 1..8, and the saved square spans at least 64 image pixels.
  assert.equal(P.maxZoom(f), 8);
  assert.equal(P.maxZoom({ w: 300, h: 200, crop: 216 }), 200 / 64);
  assert.equal(P.maxZoom({ w: 40, h: 40, crop: 216 }), 1);
  assert.equal(P.clampCrop(f, { zoom: 99, x: 0, y: 0 }).zoom, 8);
  assert.equal(P.clampCrop(f, { zoom: 0.2, x: 0, y: 0 }).zoom, 1);
  assert.deepEqual(P.clampCrop(f, { zoom: NaN, x: NaN, y: Infinity }), { zoom: 1, x: 0, y: 0 });
  // Every reachable crop keeps the square inside the image.
  for (const zoom of [1, 1.5, 3, 8]) {
    for (const [dx, dy] of [[-9999, -9999], [9999, 9999], [123, -45]]) {
      const c = P.moveBy(f, P.zoomAt(f, c0, zoom), dx, dy);
      const s = P.sourceSquare(f, c);
      assert.ok(s.sx >= -1e-9 && s.sy >= -1e-9, `${zoom} ${dx}`);
      assert.ok(s.sx + s.side <= f.w + 1e-9 && s.sy + s.side <= f.h + 1e-9, `${zoom} ${dx}`);
    }
  }
});

test('crop: zooming keeps the point under the pointer still', () => {
  const f = { w: 2000, h: 2000, crop: 216 };
  const c = P.zoomAt(f, { zoom: 2, x: 30, y: -20 }, 2);
  const anchor = [50, 40];
  const before = P.scaleOf(f, c.zoom);
  // Image point under the anchor: (anchor - offset) / scale.
  const pt = [(anchor[0] - c.x) / before, (anchor[1] - c.y) / before];
  const z = P.zoomAt(f, c, 3, ...anchor);
  const after = P.scaleOf(f, z.zoom);
  assert.ok(Math.abs((anchor[0] - z.x) / after - pt[0]) < 1e-9);
  assert.ok(Math.abs((anchor[1] - z.y) / after - pt[1]) < 1e-9);
  // Drawing rectangle and saved square agree: the window's centre is the square's centre.
  const r = P.drawRect(f, z, 264);
  const s = P.sourceSquare(f, z);
  const centreX = r.dx + ((s.sx + s.side / 2) / f.w) * r.dw;
  assert.ok(Math.abs(centreX - 132) < 1e-9);
});

test('picture data URLs: format, base64 and size', () => {
  const b64 = (n) => Buffer.alloc(n, 7).toString('base64');
  assert.equal(P.isPictureUrl(`data:image/webp;base64,${b64(9000)}`), true);
  assert.equal(P.isPictureUrl(`data:image/png;base64,${b64(10)}`), true);
  assert.equal(P.isPictureUrl(`data:image/jpeg;base64,${b64(P.MAX_PICTURE_BYTES)}`), true);
  assert.equal(P.isPictureUrl(`data:image/jpeg;base64,${b64(P.MAX_PICTURE_BYTES + 3)}`), false);
  assert.equal(P.isPictureUrl(`data:image/gif;base64,${b64(10)}`), false);
  assert.equal(P.isPictureUrl(`data:image/svg+xml;base64,${b64(10)}`), false);
  assert.equal(P.isPictureUrl(`data:image/webp;base64,${b64(10)}`.slice(0, -1)), false);
  assert.equal(P.isPictureUrl(`data:image/webp;base64,${b64(10)} `), false);
  assert.equal(P.isPictureUrl('https://example.com/a.webp'), false);
  assert.equal(P.isPictureUrl(''), false);
  assert.equal(P.isPictureUrl(42), false);
  assert.equal(P.MAX_PICTURE_URL, 23 + 4 * Math.ceil((40 * 1024) / 3)); // profiles::kMaxPictureDataUrlBytes
  assert.equal(P.dataUrlBytes(`data:image/webp;base64,${b64(9001)}`), 9001);
  // Avatar.svelte has its own copy of the check (the sidebar's startup bundle does not load lib/picture.ts).
  const avatar = readFileSync(new URL('../src/components/profiles/Avatar.svelte', import.meta.url), 'utf8');
  assert.ok(avatar.includes(`picture.length <= ${P.MAX_PICTURE_URL.toLocaleString('en').replace(',', '_')}`), 'Avatar.svelte limit');
});

test('encoder: steps quality down to the target, WebP first, JPEG where WebP is missing', async () => {
  const blob = (type, size) => ({ type, size });
  // Big at high quality, fits at the third step.
  const sizes = { 0.9: 60_000, 0.84: 40_000, 0.76: 20_000 };
  const calls = [];
  const got = await P.encodePicture(async (type, q) => {
    calls.push([type, q]);
    return blob(type, sizes[q] ?? 10_000);
  });
  assert.deepEqual(got, blob('image/webp', 20_000));
  assert.equal(calls.length, 3);
  // No WebP encoder (toBlob falls back to PNG): JPEG.
  const jpegOnly = await P.encodePicture(async (type) => blob(type === 'image/webp' ? 'image/png' : type, 15_000));
  assert.deepEqual(jpegOnly, blob('image/jpeg', 15_000));
  // Never above the hard limit; the smallest acceptable one if the target is never reached.
  const stubborn = await P.encodePicture(async (type, q) => blob(type, q >= 0.6 ? 50_000 : 30_000));
  assert.deepEqual(stubborn, blob('image/webp', 30_000));
  assert.equal(await P.encodePicture(async (type) => blob(type, 90_000)), null);
  assert.equal(await P.encodePicture(async () => null), null);
});
