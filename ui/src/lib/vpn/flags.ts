// Country flags drawn locally (no emoji: Windows has no flag glyphs; no images fetched): each flag is a short list of
// drawing steps in a 30x20 box, simplified so it reads at 16-24 px (coats of arms become a plain shape, small text
// and fine detail are left out). Countries without an entry get a neutral tile with their code (Flag.svelte).
//
// Steps, separated by ';' (colors are hex without '#'):
//   h c1 c2 ..           equal horizontal stripes          v c1 c2 ..         equal vertical stripes
//   H w:c w:c ..         weighted horizontal stripes       V w:c ..           weighted vertical stripes
//   r x y w h c          rectangle                         o cx cy r c        disc
//   S cx cy r c          upper half disc                   p x,y x,y .. c     polygon
//   s cx cy r c          five-pointed star                 N cx cy r ri n c   n-pointed star (or sun)
//   m cx cy r dx k c     crescent opening right (disc r minus a disc r*k moved dx right; dx < 0 opens left)
//   + x y w c            cross through the whole flag (Nordic when x is off center)
//   c x y len w c        small cross centered at x,y       x w c              diagonal saltire
//   R cx cy w h deg c    rotated rectangle                 g x y cols rows dx dy r c   grid of dots
//   T cx cy r w c        hexagram outline                  k cx cy r w c      pentagram outline
//   u x y w h            Union Jack in that box

export interface Shape {
  d: string;
  fill?: string;
  stroke?: string;
  width?: number;
}

const W = 30;
const H = 20;

const LEAF =
  'p 15,4.6 15.9,6.6 17.4,6.1 17,9.2 19.3,7.6 19.8,8.9 21.8,8.6 21,10.7 22,11.2 18.6,13.9 19,15 15.4,14.6 15.4,17 14.6,17 14.6,14.6 11,15 11.4,13.9 8,11.2 9,10.7 8.2,8.6 10.2,8.9 10.7,7.6 13,9.2 12.6,6.1 14.1,6.6 d52b1e';

const FLAGS: Record<string, string> = {
  AD: 'v 0018a8 fedf00 d0103a;r 13.6 7.5 2.8 4.5 c7b37f',
  AE: 'h 00732f fff 000;r 0 0 7.5 20 ff0000',
  AL: 'r 0 0 30 20 e41e20;p 15,4.5 17.5,7 20,6.5 18,10 19.5,14 15,12.5 10.5,14 12,10 10,6.5 12.5,7 000',
  AM: 'h d90012 0033a0 f2a800',
  AR: 'h 74acdf fff 74acdf;N 15 10 2.4 1.5 16 f6b40e;o 15 10 1.3 f6b40e',
  AT: 'h ed2939 fff ed2939',
  AU: 'r 0 0 30 20 012169;u 0 0 15 10;s 7.5 15.5 2.3 fff;s 22.5 16.5 1.2 fff;s 19.5 9 1.2 fff;s 25.5 7.5 1.2 fff;s 22.5 3.5 1.2 fff;s 23.6 11 .6 fff',
  AZ: 'h 00b5e2 ef3340 509e2f;m 14.2 10 3 .9 .8 fff;s 17.6 10 1.2 fff',
  BA: 'r 0 0 30 20 002395;p 8.5,0 21.5,0 21.5,20 fecb00;s 9 2.2 .9 fff;s 10.8 4.6 .9 fff;s 12.6 7 .9 fff;s 14.4 9.4 .9 fff;s 16.2 11.8 .9 fff;s 18 14.2 .9 fff;s 19.8 16.6 .9 fff',
  BD: 'r 0 0 30 20 006a4e;o 13.5 10 6 f42a41',
  BE: 'v 000 fdda24 ef3340',
  BG: 'h fff 00966e d62612',
  BH: 'r 0 0 30 20 ce1126;p 0,0 8,0 11,2 8,4 11,6 8,8 11,10 8,12 11,14 8,16 11,18 8,20 0,20 fff',
  BO: 'h d52b1e f9e300 007934',
  BR: 'r 0 0 30 20 009c3b;p 3,10 15,2.2 27,10 15,17.8 ffdf00;o 15 10 4.2 002776;R 15 10.2 8.2 .7 12 fff',
  BY: 'H 2:c8313e 1:4aa657;r 0 0 3.2 20 fff;g 1.6 1.2 1 9 0 2 .55 c8313e',
  CA: 'V 1:d52b1e 2:fff 1:d52b1e;' + LEAF,
  CH: 'r 0 0 30 20 da291c;r 13 4 4 12 fff;r 9 8 12 4 fff',
  CL: 'H 1:fff 1:d52b1e;r 0 0 10 10 0039a6;s 5 5 2.2 fff',
  CN: 'r 0 0 30 20 ee1c25;s 5 5 3 ffde00;s 10 2 1 ffde00;s 12 4 1 ffde00;s 12 7 1 ffde00;s 10 9 1 ffde00',
  CO: 'H 2:fcd116 1:003893 1:ce1126',
  CR: 'H 1:002b7f 1:fff 2:ce1126 1:fff 1:002b7f',
  CY: 'r 0 0 30 20 fff;p 8.5,9.5 12,7.5 17,6.8 21.5,5.8 19.5,8 16.5,10.2 12,10.8 d57800;p 11.5,13.6 15,15.3 18.5,13.6 15,14.5 4e5b31',
  CZ: 'H 1:fff 1:d7141a;p 0,0 15,10 0,20 11457e',
  DE: 'h 000 dd0000 ffce00',
  DK: 'r 0 0 30 20 c8102e;+ 11 10 3 fff',
  DZ: 'v 006233 fff;m 15.2 10 5 1.5 .82 d21034;s 17.6 10 2 d21034',
  EC: 'H 2:ffdd00 1:034ea2 1:ed1c24;o 15 9.6 2.4 8a6d3b;o 15 9.6 1.6 4c9bd6',
  EE: 'h 0072ce 000 fff',
  EG: 'h ce1126 fff 000;p 13.6,8 16.4,8 16.4,11 15,12.3 13.6,11 c09300',
  ES: 'H 1:aa151b 2:f1bf00 1:aa151b;r 7.2 7.2 3.4 5.6 aa151b;r 7.9 8 2 2 f1bf00',
  FI: 'r 0 0 30 20 fff;+ 11 10 4 002f6c',
  FR: 'v 002654 fff ce1126',
  GB: 'u 0 0 30 20',
  GE: 'r 0 0 30 20 fff;+ 15 10 3 f00;c 7 5 3.6 1.1 f00;c 23 5 3.6 1.1 f00;c 7 15 3.6 1.1 f00;c 23 15 3.6 1.1 f00',
  GL: 'H 1:fff 1:d00c33;o 11 10 4.6 fff;S 11 10 4.6 d00c33',
  GR: 'h 0d5eaf fff 0d5eaf fff 0d5eaf fff 0d5eaf fff 0d5eaf;r 0 0 11.1 11.1 0d5eaf;r 4.44 0 2.22 11.1 fff;r 0 4.44 11.1 2.22 fff',
  HK: 'r 0 0 30 20 de2910;N 15 10 4.6 1.9 5 fff;o 15 10 .8 de2910',
  HR: 'h ff0000 fff 171796;r 12.5 6 5 6.2 fff;r 12.5 6 1.25 1.55 f00;r 15 6 1.25 1.55 f00;r 13.75 7.55 1.25 1.55 f00;r 16.25 7.55 1.25 1.55 f00;r 12.5 9.1 1.25 1.55 f00;r 15 9.1 1.25 1.55 f00;r 13.75 10.65 1.25 1.55 f00;r 16.25 10.65 1.25 1.55 f00',
  HU: 'h ce2939 fff 477050',
  ID: 'h ff0000 fff',
  IE: 'v 169b62 fff ff883e',
  IL: 'r 0 0 30 20 fff;r 0 2.4 30 2.8 0038b8;r 0 14.8 30 2.8 0038b8;T 15 10 3.4 .9 0038b8',
  IN: 'h ff9933 fff 138808;o 15 10 2.3 000080;o 15 10 1.8 fff;N 15 10 1.8 .3 12 000080',
  IQ: 'h ce1126 fff 000;r 10.5 9.2 9 1.6 007a3d',
  IR: 'h 239f40 fff da0000;o 15 10 1.7 da0000;o 15 10 1.1 fff;r 14.6 8.6 .8 2.8 da0000',
  IS: 'r 0 0 30 20 02529c;+ 11 10 4.4 fff;+ 11 10 2.2 dc1e35',
  IT: 'v 009246 fff ce2b37',
  JM: 'r 0 0 30 20 009b3a;p 0,0 15,10 0,20 000;p 30,0 15,10 30,20 000;x 3 fed100',
  JP: 'r 0 0 30 20 fff;o 15 10 6 bc002d',
  KE: 'H 6:000 1:fff 6:bb0000 1:fff 6:006600;p 15,3 17.2,6 17.6,10 17.2,14 15,17 12.8,14 12.4,10 12.8,6 bb0000;R 15 10 1.2 13 0 000',
  KR: 'r 0 0 30 20 fff;o 15 10 5 0047a0;S 15 10 5 cd2e3a;o 12.5 10 2.5 cd2e3a;o 17.5 10 2.5 0047a0;R 6.4 4.3 4.6 2.8 -56.3 000;R 23.6 15.7 4.6 2.8 -56.3 000;R 23.6 4.3 4.6 2.8 56.3 000;R 6.4 15.7 4.6 2.8 56.3 000',
  KZ: 'r 0 0 30 20 00afca;N 15 9 4.4 3.2 32 fec50c;o 15 9 2.9 fec50c;r 1.6 1 1.2 18 fec50c',
  LT: 'h fdb913 006a44 c1272d',
  LU: 'h ed2939 fff 00a1de',
  LV: 'H 2:9e3039 1:fff 2:9e3039',
  MA: 'r 0 0 30 20 c1272d;k 15 10.4 4.4 .95 006233',
  MC: 'h ce1126 fff',
  MD: 'v 0046ae ffd200 cc092f;p 13.2,7 16.8,7 16.8,11 15,13 13.2,11 b07e55',
  ME: 'r 0 0 30 20 d4af37;r 1 1 28 18 c40308;p 15,5 18,7 20,6 18.5,10 19.5,14 15,13 10.5,14 11.5,10 10,6 12,7 d4af37',
  MK: 'r 0 0 30 20 d20000;p 13.6,10 0,0 4,0 ffe600;p 16.4,10 30,0 26,0 ffe600;p 13.6,10 0,20 4,20 ffe600;p 16.4,10 30,20 26,20 ffe600;p 15,8.6 13.6,0 16.4,0 ffe600;p 15,11.4 13.6,20 16.4,20 ffe600;p 15,8.6 0,8.6 0,11.4 15,11.4 ffe600;p 15,8.6 30,8.6 30,11.4 15,11.4 ffe600;o 15 10 3.4 ffe600;o 15 10 2.8 d20000;o 15 10 2.3 ffe600',
  MT: 'v fff cf142b;r 3.6 1.8 1.2 4 c0c0c0;r 2.2 3.2 4 1.2 c0c0c0',
  MX: 'v 006847 fff ce1126;o 15 10 2.4 8c5a2b;o 15 10.6 1.4 5d8a3a',
  MY: 'h cc0001 fff cc0001 fff cc0001 fff cc0001 fff cc0001 fff cc0001 fff cc0001 fff;r 0 0 15 11.43 010066;m 6.3 5.7 3.7 1.25 .8 fc0;N 11.1 5.7 2.2 .9 14 fc0',
  NG: 'v 008751 fff 008751',
  NL: 'h ae1c28 fff 21468b',
  NO: 'r 0 0 30 20 ba0c2f;+ 11 10 4.4 fff;+ 11 10 2.2 00205b',
  NZ: 'r 0 0 30 20 012169;u 0 0 15 10;s 22.5 4.6 1.5 fff;s 22.5 4.6 1 c8102e;s 19.6 9.6 1.4 fff;s 19.6 9.6 .9 c8102e;s 25.6 8.6 1.3 fff;s 25.6 8.6 .8 c8102e;s 22.5 16 1.6 fff;s 22.5 16 1.1 c8102e',
  PA: 'r 0 0 30 20 fff;r 15 0 15 10 da121a;r 0 10 15 10 072357;s 7.5 5 2.3 072357;s 22.5 15 2.3 da121a',
  PE: 'v d91023 fff d91023',
  PH: 'H 1:0038a8 1:ce1126;p 0,0 17.3,10 0,20 fff;N 5.6 10 2.6 1.3 8 fcd116;o 5.6 10 1.2 fcd116;s 1.9 2.6 .9 fcd116;s 1.9 17.4 .9 fcd116;s 13.6 10 .9 fcd116',
  PK: 'r 0 0 30 20 01411c;r 0 0 7.5 20 fff;m 18.4 10.6 5 1.8 .84 fff;s 21.4 8.2 1.6 fff',
  PL: 'h fff dc143c',
  PT: 'V 2:006600 3:ff0000;o 12 10 3.8 ffcc00;o 12 10 2.9 ff0000;p 10.5,8 13.5,8 13.5,11.2 12,12.4 10.5,11.2 fff;r 11.4 9 1.2 1.6 003399',
  PY: 'h d52b1e fff 0038a8;o 15 10 1.8 fff;o 15 10 1.6 006b3f;o 15 10 1.2 fff;s 15 10 .7 fcd116',
  QA: 'r 0 0 30 20 8a1538;p 0,0 9,0 11,1.1 9,2.2 11,3.3 9,4.4 11,5.6 9,6.7 11,7.8 9,8.9 11,10 9,11.1 11,12.2 9,13.3 11,14.4 9,15.6 11,16.7 9,17.8 11,18.9 9,20 0,20 fff',
  RO: 'v 002b7f fcd116 ce1126',
  RS: 'h c6363c 0c4076 fff;p 7.4,5.2 12.2,5.2 12.2,11.4 9.8,13.2 7.4,11.4 c6363c;c 9.8 8.8 3.8 .9 fff',
  RU: 'h fff 0039a6 d52b1e',
  SA: 'r 0 0 30 20 006c35;r 8 6.2 14 .8 fff;r 9.5 8.4 11 .8 fff;r 7 12.6 16 1 fff;r 21.6 12.1 1.2 2 fff',
  SE: 'r 0 0 30 20 006aa7;+ 11 10 4 fecc00',
  SG: 'H 1:ef3340 1:fff;m 5.6 5 3.6 1.3 .82 fff;s 9.6 2.9 .65 fff;s 11.4 4.3 .65 fff;s 10.7 6.4 .65 fff;s 8.5 6.4 .65 fff;s 7.8 4.3 .65 fff',
  SI: 'h fff 0000ff ff0000;p 6.8,4 11.2,4 11.2,8.6 9,10.4 6.8,8.6 005ce5;p 7.3,8.4 9,5.8 10.7,8.4 9,9.7 fff;s 9 4.9 .5 ffdd00',
  SK: 'h fff 0b4ea2 ee1c25;p 6.6,4.8 13.4,4.8 13.4,11.2 10,14.4 6.6,11.2 fff;p 7.2,5.4 12.8,5.4 12.8,11 10,13.6 7.2,11 ee1c25;c 10 8.6 4.4 .8 fff;r 8.4 7.4 3.2 .7 fff;p 7.4,11.4 8.8,10.1 10,11.1 11.2,10.1 12.6,11.4 10,13.5 0b4ea2',
  TH: 'H 1:a51931 1:f4f5f8 2:2d2a4a 1:f4f5f8 1:a51931',
  TR: 'r 0 0 30 20 e30a17;m 11.6 10 5 1.3 .8 fff;s 17.8 10 1.9 fff',
  TW: 'r 0 0 30 20 fe0000;r 0 0 15 10 000095;N 7.5 5 3.6 2.2 12 fff;o 7.5 5 1.9 000095;o 7.5 5 1.55 fff',
  UA: 'h 0057b7 ffd700',
  US: 'h b22234 fff b22234 fff b22234 fff b22234 fff b22234 fff b22234 fff b22234;r 0 0 12 10.77 3c3b6e;g 1 1.05 6 5 2 2.15 .42 fff;g 2 2.13 5 4 2 2.15 .42 fff',
  UY: 'h fff 0038a8 fff 0038a8 fff 0038a8 fff 0038a8 fff;r 0 0 11 11.1 fff;N 5.5 5.5 3.6 2.3 16 fcd116;o 5.5 5.5 1.9 fcd116',
  VE: 'h ffcc00 00247d cf142b;s 9.9 11.4 .6 fff;s 10.7 9.6 .6 fff;s 12.1 8.3 .6 fff;s 14 7.6 .6 fff;s 16 7.6 .6 fff;s 17.9 8.3 .6 fff;s 19.3 9.6 .6 fff;s 20.1 11.4 .6 fff',
  VN: 'r 0 0 30 20 da251d;s 15 10.4 6 ff0',
  ZA: 'H 1:e03c31 1:001489;p 0,0 3,0 13.5,7 30,7 30,13 13.5,13 3,20 0,20 fff;p 0,2.4 11.6,8.3 30,8.3 30,11.7 11.6,11.7 0,17.6 007a4d;p 0,4.4 8.4,10 0,15.6 ffb612;p 0,5.7 6.6,10 0,14.3 000',
};

const n = (s: string | undefined) => Number(s ?? 0);
const color = (c: string | undefined) => `#${c ?? '000'}`;
const pt = (x: number, y: number) => `${+x.toFixed(2)} ${+y.toFixed(2)}`;
const poly = (points: [number, number][]) => `M${points.map(([x, y]) => pt(x, y)).join('L')}Z`;
const rect = (x: number, y: number, w: number, h: number) => `M${pt(x, y)}h${+w.toFixed(2)}v${+h.toFixed(2)}h${-w.toFixed(2)}Z`;
const disc = (cx: number, cy: number, r: number) => `M${pt(cx - r, cy)}a${r} ${r} 0 1 0 ${2 * r} 0a${r} ${r} 0 1 0 ${-2 * r} 0Z`;

function star(cx: number, cy: number, r: number, ri: number, points: number): string {
  const out: [number, number][] = [];
  for (let i = 0; i < points * 2; i++) {
    const a = -Math.PI / 2 + (i * Math.PI) / points;
    const rr = i % 2 ? ri : r;
    out.push([cx + rr * Math.cos(a), cy + rr * Math.sin(a)]);
  }
  return poly(out);
}

function crescent(cx: number, cy: number, r: number, dx: number, k: number): string {
  const r2 = r * k;
  // Where the two circles cross (x relative to the outer center).
  const x = (r * r - r2 * r2 + dx * dx) / (2 * dx);
  const y = Math.sqrt(Math.max(0, r * r - x * x));
  const top = pt(cx + x, cy - y);
  const bottom = pt(cx + x, cy + y);
  const right = dx > 0;
  // Outer arc the long way round the far side; inner arc back along the near side of the moved disc.
  const innerLarge = right ? (x - dx > 0 ? 1 : 0) : x - dx < 0 ? 1 : 0;
  return right
    ? `M${top}A${r} ${r} 0 1 0 ${bottom}A${r2} ${r2} 0 ${innerLarge} 1 ${top}Z`
    : `M${top}A${r} ${r} 0 1 1 ${bottom}A${r2} ${r2} 0 ${innerLarge} 0 ${top}Z`;
}

function rotated(cx: number, cy: number, w: number, h: number, deg: number): string {
  const a = (deg * Math.PI) / 180;
  const c = Math.cos(a);
  const s = Math.sin(a);
  const corners: [number, number][] = [
    [-w / 2, -h / 2],
    [w / 2, -h / 2],
    [w / 2, h / 2],
    [-w / 2, h / 2],
  ];
  return poly(corners.map(([x, y]) => [cx + x * c - y * s, cy + x * s + y * c]));
}

function unionJack(x: number, y: number, w: number, h: number): Shape[] {
  const sx = w / 60;
  const sy = h / 30;
  const P = (px: number, py: number): [number, number] => [x + px * sx, y + py * sy];
  const band = (x1: number, y1: number, x2: number, y2: number, t: number): string => {
    const dx = x2 - x1;
    const dy = y2 - y1;
    const len = Math.hypot(dx, dy);
    const ox = (-dy / len) * t;
    const oy = (dx / len) * t;
    return poly([P(x1 + ox, y1 + oy), P(x2 + ox, y2 + oy), P(x2 - ox, y2 - oy), P(x1 - ox, y1 - oy)]);
  };
  return [
    { d: rect(x, y, w, h), fill: '#012169' },
    { d: band(0, 0, 60, 30, 3) + band(0, 30, 60, 0, 3), fill: '#fff' },
    { d: band(0, 0, 60, 30, 1) + band(0, 30, 60, 0, 1), fill: '#c8102e' },
    { d: rect(x + 25 * sx, y, 10 * sx, h) + rect(x, y + 10 * sy, w, 10 * sy), fill: '#fff' },
    { d: rect(x + 27 * sx, y, 6 * sx, h) + rect(x, y + 12 * sy, w, 6 * sy), fill: '#c8102e' },
  ];
}

function stripes(spec: string[], horizontal: boolean, weighted: boolean): Shape[] {
  const parts = spec.map((t) => (weighted ? t.split(':') : ['1', t]));
  const total = parts.reduce((sum, [w]) => sum + n(w), 0) || 1;
  const out: Shape[] = [];
  let at = 0;
  for (const [w, c] of parts) {
    const size = (n(w) / total) * (horizontal ? H : W);
    // A hair of overlap hides the seam between stripes when scaled.
    out.push({ d: horizontal ? rect(0, at, W, size + 0.05) : rect(at, 0, size + 0.05, H), fill: color(c) });
    at += size;
  }
  return out;
}

function compile(spec: string): Shape[] {
  const out: Shape[] = [];
  for (const step of spec.split(';')) {
    const [op, ...a] = step.trim().split(/\s+/);
    const last = a[a.length - 1];
    switch (op) {
      case 'h':
      case 'v':
        out.push(...stripes(a, op === 'h', false));
        break;
      case 'H':
      case 'V':
        out.push(...stripes(a, op === 'H', true));
        break;
      case 'r':
        out.push({ d: rect(n(a[0]), n(a[1]), n(a[2]), n(a[3])), fill: color(a[4]) });
        break;
      case 'o':
        out.push({ d: disc(n(a[0]), n(a[1]), n(a[2])), fill: color(a[3]) });
        break;
      case 'S': {
        const [cx, cy, r] = [n(a[0]), n(a[1]), n(a[2])];
        out.push({ d: `M${pt(cx - r, cy)}a${r} ${r} 0 0 1 ${2 * r} 0Z`, fill: color(a[3]) });
        break;
      }
      case 'p':
        out.push({
          d: poly(a.slice(0, -1).map((xy) => xy.split(',').map(Number) as [number, number])),
          fill: color(last),
        });
        break;
      case 's':
        out.push({ d: star(n(a[0]), n(a[1]), n(a[2]), n(a[2]) * 0.382, 5), fill: color(a[3]) });
        break;
      case 'N':
        out.push({ d: star(n(a[0]), n(a[1]), n(a[2]), n(a[3]), n(a[4])), fill: color(a[5]) });
        break;
      case 'm':
        out.push({ d: crescent(n(a[0]), n(a[1]), n(a[2]), n(a[3]), n(a[4])), fill: color(a[5]) });
        break;
      case '+': {
        const [x, y, w] = [n(a[0]), n(a[1]), n(a[2])];
        out.push({ d: rect(x - w / 2, 0, w, H) + rect(0, y - w / 2, W, w), fill: color(a[3]) });
        break;
      }
      case 'c': {
        const [x, y, len, w] = [n(a[0]), n(a[1]), n(a[2]), n(a[3])];
        out.push({ d: rect(x - w / 2, y - len / 2, w, len) + rect(x - len / 2, y - w / 2, len, w), fill: color(a[4]) });
        break;
      }
      case 'x': {
        const w = n(a[0]);
        out.push({ d: `M0 0L${W} ${H}M${W} 0L0 ${H}`, stroke: color(a[1]), width: w });
        break;
      }
      case 'R':
        out.push({ d: rotated(n(a[0]), n(a[1]), n(a[2]), n(a[3]), n(a[4])), fill: color(a[5]) });
        break;
      case 'g': {
        const [x, y, cols, rows, dx, dy, r] = a.slice(0, 7).map(Number);
        let d = '';
        for (let i = 0; i < rows; i++) for (let j = 0; j < cols; j++) d += disc(x + j * dx, y + i * dy, r);
        out.push({ d, fill: color(a[7]) });
        break;
      }
      case 'T': {
        const [cx, cy, r] = [n(a[0]), n(a[1]), n(a[2])];
        const tri = (flip: number) =>
          poly([0, 1, 2].map((i) => {
            const ang = flip * (-Math.PI / 2) + (i * 2 * Math.PI) / 3;
            return [cx + r * Math.cos(ang), cy + r * Math.sin(ang)] as [number, number];
          }));
        out.push({ d: tri(1) + tri(-1), stroke: color(a[4]), width: n(a[3]) });
        break;
      }
      case 'k': {
        const [cx, cy, r] = [n(a[0]), n(a[1]), n(a[2])];
        const p: [number, number][] = [0, 2, 4, 1, 3].map((i) => {
          const ang = -Math.PI / 2 + (i * 2 * Math.PI) / 5;
          return [cx + r * Math.cos(ang), cy + r * Math.sin(ang)];
        });
        out.push({ d: poly(p), stroke: color(a[4]), width: n(a[3]) });
        break;
      }
      case 'u':
        out.push(...unionJack(n(a[0]), n(a[1]), n(a[2]), n(a[3])));
        break;
    }
  }
  return out;
}

const cache = new Map<string, Shape[]>();

/** The drawing of |code|'s flag in a 30x20 box, or null when Veyra has none (Flag.svelte shows the code then). */
export function flagShapes(code: string): Shape[] | null {
  const spec = FLAGS[code];
  if (!spec) return null;
  let shapes = cache.get(code);
  if (!shapes) {
    shapes = compile(spec);
    cache.set(code, shapes);
  }
  return shapes;
}

export const FLAG_CODES = Object.keys(FLAGS);
