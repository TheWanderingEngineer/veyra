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
 * The link between the hub and the selected wedge (UI-060), drawn for the wedge pointing up (0 degrees; the page
 * rotates it with the selection). |hub| is the hub's radius, |r0| the radius where the wedge's fill starts, |half| the
 * wedge's half span (degrees, wedgeSpan's a1) and |corner| the fill's corner radius.
 *  - arc: a slim arc of light in the middle of the gap between the hub and the wedge, as wide as the straight part of
 *    the wedge's inner edge (capped on wide wedges), stroked with round caps: the hub's light pointing at the wedge.
 *  - glow: the gap under that arc, softly lit (a radial fade from the hub), so arc, hub and wedge read together.
 * No beam, no arrow: nothing points or narrows.
 */
export function linkShape(hub: number, r0: number, half: number, corner: number): {
  arc: string;
  glow: string;
  r: number;
  arcHalf: number;
} {
  const r = (hub + r0) / 2;
  // The straight part of the wedge's inner edge (its rounded corners left out), at most 22 degrees each side.
  const arcHalf = Math.max(3, Math.min(half - (corner / r0 / RAD) - 1.5, 22));
  const arc = `M${pt(polar(r, -arcHalf))}A${f(r)} ${f(r)} 0 0 1 ${pt(polar(r, arcHalf))}`;
  const g = arcHalf + 2;
  const glow =
    `M${pt(polar(hub, -g))}A${f(hub)} ${f(hub)} 0 0 1 ${pt(polar(hub, g))}` +
    `L${pt(polar(r0 + 1, g))}A${f(r0 + 1)} ${f(r0 + 1)} 0 0 0 ${pt(polar(r0 + 1, -g))}Z`;
  return { arc, glow, r, arcHalf };
}
