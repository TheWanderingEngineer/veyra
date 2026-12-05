// Prints CSS linear() easings sampled from a damped spring (docs/design/REDESIGN.md, motion). The curve is the
// position of a mass on a spring released at 0 towards 1 with zero velocity, time-normalized so that the spring
// is within 0.1 % of rest at t = 1.  node tools/design/spring.mjs [zeta ...]
//   zeta 1     critically damped (no overshoot): "glide"
//   zeta 0.72  about 4 % overshoot: "spring" (rows settling, markers, popovers)
//   zeta 0.5   about 16 % overshoot: "bounce" (small playful marks only)
const spring = (zeta) => (t, w) => {
  if (zeta >= 1) return 1 - Math.exp(-w * t) * (1 + w * t);
  const wd = w * Math.sqrt(1 - zeta * zeta);
  return 1 - Math.exp(-zeta * w * t) * (Math.cos(wd * t) + ((zeta * w) / wd) * Math.sin(wd * t));
};

function easing(zeta, tolerance) {
  const f = spring(zeta);
  // Find w so that |1 - x| stays under 0.001 from t = 1 on.
  let w = 1;
  for (; w < 200; w += 0.01) {
    let settled = true;
    for (let t = 1; t < 3 && settled; t += 0.002) settled = Math.abs(1 - f(t, w)) < 0.001;
    if (settled) break;
  }
  // Sample densely, then keep the points a polyline needs (greedy).
  const dense = Array.from({ length: 401 }, (_, i) => [i / 400, f(i / 400, w)]);
  const keep = [dense[0]];
  let from = 0;
  while (from < dense.length - 1) {
    let to = dense.length - 1;
    for (; to > from + 1; to--) {
      const [x0, y0] = dense[from];
      const [x1, y1] = dense[to];
      let ok = true;
      for (let i = from + 1; i < to && ok; i++) ok = Math.abs(y0 + ((y1 - y0) * (dense[i][0] - x0)) / (x1 - x0) - dense[i][1]) < tolerance;
      if (ok) break;
    }
    keep.push(dense[to]);
    from = to;
  }
  keep[keep.length - 1] = [1, 1];
  const fmt = (n) => String(Math.round(n * 1000) / 1000);
  return `linear(${keep.map(([x, y], i) => (i === 0 || i === keep.length - 1 ? fmt(y) : `${fmt(y)} ${fmt(x * 100)}%`)).join(', ')})`;
}

const args = process.argv.slice(2).map(Number);
const tolerance = 0.004;
for (const zeta of args.length ? args : [1, 0.72, 0.5]) {
  const s = easing(zeta, tolerance);
  console.log(`zeta ${zeta} (${s.length} bytes):\n  ${s}\n`);
}
