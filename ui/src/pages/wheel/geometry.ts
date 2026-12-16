// Quick Wheel (UI-060) drawing geometry: wedge shapes and where icons and labels sit. Pure functions (unit tested
// in ui/tests/wheel.test.mjs). Angles in degrees, 0 = up, clockwise (as app/features/wheel/core/wheel_gesture.h);
// y grows downwards, the ring's centre is (0, 0).

const RAD = Math.PI / 180;

export interface Point {
  x: number;
  y: number;
}

/** The point at |radius| in direction |deg|. */
export function polar(radius: number, deg: number): Point {
  return { x: radius * Math.sin(deg * RAD), y: -radius * Math.cos(deg * RAD) };
}

const f = (n: number) => (Math.abs(n) < 1e-9 ? '0' : n.toFixed(2).replace(/\.?0+$/, ''));
const pt = (p: Point) => `${f(p.x)} ${f(p.y)}`;

/**
 * An annular sector from |a0| to |a1| between radii |r0| < |r1|, with rounded corners of radius |corner| (quadratic
 * curves; clamped so the corners never overlap). A full circle (a1 - a0 >= 360) is a donut.
 */
export function sectorPath(r0: number, r1: number, a0: number, a1: number, corner = 0): string {
  const span = a1 - a0;
  if (span >= 359.999) {
    const o0 = polar(r1, 0), o1 = polar(r1, 180), i0 = polar(r0, 0), i1 = polar(r0, 180);
    return `M${pt(o0)}A${f(r1)} ${f(r1)} 0 1 1 ${pt(o1)}A${f(r1)} ${f(r1)} 0 1 1 ${pt(o0)}Z` +
      `M${pt(i0)}A${f(r0)} ${f(r0)} 0 1 0 ${pt(i1)}A${f(r0)} ${f(r0)} 0 1 0 ${pt(i0)}Z`;
  }
  const c = Math.max(0, Math.min(corner, (r1 - r0) / 2, (span * RAD * r0) / 2));
  const dOuter = c > 0 ? c / r1 / RAD : 0;
  const dInner = c > 0 ? c / r0 / RAD : 0;
  const large = span > 180 ? 1 : 0;
  if (c === 0) {
    return `M${pt(polar(r1, a0))}A${f(r1)} ${f(r1)} 0 ${large} 1 ${pt(polar(r1, a1))}` +
      `L${pt(polar(r0, a1))}A${f(r0)} ${f(r0)} 0 ${large} 0 ${pt(polar(r0, a0))}Z`;
  }
  return [
    `M${pt(polar(r1 - c, a0))}`,
    `Q${pt(polar(r1, a0))} ${pt(polar(r1, a0 + dOuter))}`,
    `A${f(r1)} ${f(r1)} 0 ${large} 1 ${pt(polar(r1, a1 - dOuter))}`,
    `Q${pt(polar(r1, a1))} ${pt(polar(r1 - c, a1))}`,
    `L${pt(polar(r0 + c, a1))}`,
    `Q${pt(polar(r0, a1))} ${pt(polar(r0, a1 - dInner))}`,
    `A${f(r0)} ${f(r0)} 0 ${large} 0 ${pt(polar(r0, a0 + dInner))}`,
    `Q${pt(polar(r0, a0))} ${pt(polar(r0 + c, a0))}`,
    'Z',
  ].join('');
}

/** The centre angle of wedge |i| of |count|. */
export const wedgeCenter = (i: number, count: number): number => (count > 0 ? (360 * i) / count : 0);

/** The wedge's start and end angles, with |gapPx| of space between neighbours measured at |radius|. */
export function wedgeSpan(i: number, count: number, gapPx: number, radius: number): [number, number] {
  const half = 180 / count;
  const gap = count > 1 ? Math.min(half * 0.5, gapPx / 2 / radius / RAD) : 0;
  const c = wedgeCenter(i, count);
  return count > 1 ? [c - half + gap, c + half - gap] : [0, 360];
}

/**
 * The rotation that brings the highlight from |from| to wedge angle |to| the short way round (the stored angle keeps
 * growing or shrinking, so a CSS transition never spins the long way).
 */
export function nearestRotation(from: number, to: number): number {
  let d = (to - from) % 360;
  if (d > 180) d -= 360;
  if (d < -180) d += 360;
  return from + d;
}

/** Where wedge |i|'s icon and label go: the middle radius, the icon nudged in and the label out when both show. */
export function itemPosition(i: number, count: number, r0: number, r1: number, withLabel: boolean): {
  icon: Point;
  label: Point;
} {
  const mid = (r0 + r1) / 2;
  const a = wedgeCenter(i, count);
  if (!withLabel) return { icon: polar(mid, a), label: polar(mid, a) };
  const icon = polar(mid, a);
  const label = polar(mid, a);
  // Stack them vertically around the middle point whatever the angle: icon above, label below.
  return { icon: { x: icon.x, y: icon.y - 8 }, label: { x: label.x, y: label.y + 13 } };
}

/**
 * The selected wedge lit and linked to the hub (UI-060), drawn for the wedge pointing up (0 degrees; the page rotates
 * it with the selection). |hub| is the hub's radius, |r0| / |r1| the wedge fill's inner and outer radius, |half| the
 * wedge's half span (degrees, wedgeSpan's a1) and |corner| the fill's corner radius.
 *  - lit: ONE shape, the wedge grown out of the hub. A stem leaves the hub's rim and flares out with concave sides that
 *    meet the wedge tangentially: on a narrow wedge (most rings) they run straight into its sides (the wedge's inner
 *    corners become the flare), on a wide one (two to four actions) they land on its inner edge like a fillet before
 *    its rounded corners. No arrow, no seam, no notch; the outer corners are the wedge's own.
 *  - arc: a short stretch of the hub's rim around the stem's root (stroked), where the light leaves the hub.
 */
export function linkShape(hub: number, r0: number, r1: number, half: number, corner: number): {
  lit: string;
  arc: string;
  start: number;
  flare: number;
  root: number;
  spread: number;
  arcHalf: number;
} {
  const start = hub - 1;
  // The stem's root: about 14 px wide on the comfortable ring (a little less on narrow wedges).
  const root = Math.min((7 / start / RAD) * Math.min(1, hub / 47), half * 0.45);
  const c = Math.max(0, Math.min(corner, (r1 - r0) / 2));
  const dOuter = c / r1 / RAD;
  const dInner = c / r0 / RAD;
  const wide = half > 24;
  // Where the flare meets the wedge: its side just above the inner edge (narrow) or its inner edge (wide).
  const flare = wide ? r0 : r0 + 2;
  const spread = wide ? Math.min(24, half - dInner - 2) : half;
  const g = flare - start;
  const large = 2 * half > 180 ? 1 : 0;
  // From the root at the hub out to the wedge (k = -1: the left side) or back (k = 1).
  const out = (k: number) =>
    wide
      ? `C${pt(polar(start + g * 0.55, k * root))} ${pt(polar(flare, k * (root + (spread - root) * 0.45)))} ${pt(polar(flare, k * spread))}` +
        `A${f(r0)} ${f(r0)} 0 0 ${k < 0 ? 0 : 1} ${pt(polar(r0, k * (half - dInner)))}Q${pt(polar(r0, k * half))} ${pt(polar(r0 + c, k * half))}`
      : `C${pt(polar(start + g * 0.55, k * root))} ${pt(polar(flare - g * 0.4, k * half))} ${pt(polar(flare, k * half))}`;
  const back = (k: number) =>
    wide
      ? `L${pt(polar(r0 + c, k * half))}Q${pt(polar(r0, k * half))} ${pt(polar(r0, k * (half - dInner)))}` +
        `A${f(r0)} ${f(r0)} 0 0 ${k < 0 ? 1 : 0} ${pt(polar(flare, k * spread))}` +
        `C${pt(polar(flare, k * (root + (spread - root) * 0.45)))} ${pt(polar(start + g * 0.55, k * root))} ${pt(polar(start, k * root))}`
      : `L${pt(polar(flare, k * half))}C${pt(polar(flare - g * 0.4, k * half))} ${pt(polar(start + g * 0.55, k * root))} ${pt(polar(start, k * root))}`;
  const lit =
    `M${pt(polar(start, -root))}${out(-1)}` +
    `L${pt(polar(r1 - c, -half))}Q${pt(polar(r1, -half))} ${pt(polar(r1, -half + dOuter))}` +
    `A${f(r1)} ${f(r1)} 0 ${large} 1 ${pt(polar(r1, half - dOuter))}Q${pt(polar(r1, half))} ${pt(polar(r1 - c, half))}` +
    `${back(1)}A${f(start)} ${f(start)} 0 0 0 ${pt(polar(start, -root))}Z`;
  const arcHalf = Math.min(root + 6, half);
  const ra = hub - 1;
  const arc = `M${pt(polar(ra, -arcHalf))}A${f(ra)} ${f(ra)} 0 0 1 ${pt(polar(ra, arcHalf))}`;
  return { lit, arc, start, flare, root, spread, arcHalf };
}
