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
 * The link from the hub to the selected wedge (UI-060), drawn for the wedge pointing up (0 degrees; the page rotates
 * it with the selection). |hub| is the hub's radius, |wedgeInner| the radius where the wedge's fill starts, |half| the
 * wedge's half span (degrees, wedgeSpan's a1) and |corner| the fill's corner radius.
 *  - arc: a short, crisp stretch of the hub's rim facing the wedge (stroked);
 *  - neck: a slim bridge across the gap, from that arc into the straight part of the wedge's inner edge. Its sides
 *    are concave curves that leave the hub and meet the wedge tangentially, like a fillet: hub, bridge and wedge read
 *    as one quietly lit shape, never as an arrow. It starts just under the arc and ends just under the wedge's fill
 *    (both drawn in the same radial light, so the joins are seamless).
 * Wide wedges (few actions) keep a slender bridge: its spread is capped.
 */
export function linkShape(hub: number, wedgeInner: number, half: number, corner: number): {
  neck: string;
  arc: string;
  start: number;
  end: number;
  root: number;
  spread: number;
  arcHalf: number;
} {
  const start = hub - 1.5;
  const end = wedgeInner + 2;
  const gap = end - start;
  // The straight part of the wedge's inner edge (its rounded corners excluded), capped for wide wedges.
  const spread = Math.max(4, Math.min(half - (corner / wedgeInner / RAD) * 0.9, 24));
  // The bridge's root on the hub: about half as wide (in pixels) as where it lands.
  const root = Math.max(3, Math.min((spread * end) / start * 0.5, 12));
  const arcHalf = Math.min(root + 4, half);
  const side = (k: number) => [
    polar(start + gap * 0.5, k * root * 0.7),
    polar(end - gap * 0.35, k * spread * 0.62),
    polar(end, k * spread),
  ];
  const [l1, l2, l3] = side(-1);
  const [r1, r2, r3] = side(1);
  const neck =
    `M${pt(polar(start, -root))}C${pt(l1!)} ${pt(l2!)} ${pt(l3!)}` +
    `A${f(end)} ${f(end)} 0 0 1 ${pt(r3!)}C${pt(r2!)} ${pt(r1!)} ${pt(polar(start, root))}` +
    `A${f(start)} ${f(start)} 0 0 0 ${pt(polar(start, -root))}Z`;
  const ra = hub - 1;
  const arc = `M${pt(polar(ra, -arcHalf))}A${f(ra)} ${f(ra)} 0 0 1 ${pt(polar(ra, arcHalf))}`;
  return { neck, arc, start, end, root, spread, arcHalf };
}
