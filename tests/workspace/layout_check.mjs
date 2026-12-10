// A layout check for internal pages (used by dashboard_cdp.mjs and pomodoro_cdp.mjs; not a test itself): walks every
// visible piece of text on the page and reports
//   edge     text closer than 8 px (left/right) to the edge of the box whose background it sits on (a card, a bar, a
//            button, a pill, a sheet), or closer than 4 px (6 px for boxes 48 px and taller) at the top or bottom;
//   overlap  text under a control that is not its own (a button, a link, a field), also one that only shows on hover
//            (opacity 0 still counts: it shows up exactly where it is laid out);
//   collide  two pieces of text drawn over each other.
// Text that is scrolled or clipped away (overflow) is measured as far as it is visible; an ellipsis cut counts as the
// visible part. Decorative text (aria-hidden), screen-reader-only text and anything not rendered is skipped.
// Returns a list of { kind, text, detail } (empty = clean). Run in the page with Runtime.evaluate:
//   await p.js(`(${layoutCheck.toString()})(${JSON.stringify(opts)})`)
export function layoutCheck(opts = {}) {
  const EDGE_X = opts.edgeX ?? 8;
  const root = document.querySelector(opts.root ?? 'body');
  const out = [];
  const say = (kind, el, detail) => {
    const text = (el.innerText || el.value || el.placeholder || el.textContent || '').trim().replace(/\s+/g, ' ').slice(0, 48);
    out.push({ kind, text, where: describe(el), detail });
  };
  const describe = (el) => {
    const parts = [];
    for (let e = el; e && e !== document.body && parts.length < 4; e = e.parentElement) {
      parts.unshift(e.tagName.toLowerCase() + (e.id ? `#${e.id}` : '') + (typeof e.className === 'string' && e.className ? '.' + e.className.trim().split(/\s+/).filter((c) => !c.startsWith('s-') && !c.startsWith('svelte-')).slice(0, 2).join('.') : ''));
    }
    return parts.join(' > ');
  };
  const cs = (el) => getComputedStyle(el);
  const hidden = (el) => {
    for (let e = el; e && e !== document.documentElement; e = e.parentElement) {
      const s = cs(e);
      if (s.display === 'none' || s.visibility === 'hidden' || s.visibility === 'collapse') return true;
      if (e.getAttribute('aria-hidden') === 'true' || e.hasAttribute('inert') && opts.skipInert) return true;
      if (s.clipPath === 'inset(50%)' || (e.offsetWidth <= 1 && e.offsetHeight <= 1 && s.overflow === 'hidden')) return true;
      if (Number(s.opacity) === 0 && !opts.countInvisibleText) return true;
    }
    return false;
  };
  const alpha = (c) => {
    const m = c.match(/rgba?\(([^)]+)\)/);
    if (!m) return c === 'transparent' ? 0 : 1;
    const parts = m[1].split(/[ ,/]+/).filter(Boolean);
    return parts.length > 3 ? Number(parts[3]) : 1;
  };
  /** The box the element's text is painted on: the nearest ancestor (or itself) with a visible background or ring. */
  const ground = (el) => {
    for (let e = el; e && e !== document.body && e !== document.documentElement; e = e.parentElement) {
      const s = cs(e);
      const bg = alpha(s.backgroundColor) > 0.04 || (s.backgroundImage !== 'none' && !/^url\(/.test(s.backgroundImage) && e !== el.ownerDocument.body);
      // A border makes a box only on both sides (a hairline above or below a row is a divider, not a background).
      const side = (k) => parseFloat(s[`border${k}Width`]) > 0 && alpha(s[`border${k}Color`]) > 0.04;
      const border = side('Left') && side('Right');
      if (bg || border) return e;
    }
    return null;
  };
  /** The rectangle |r| clipped by every ancestor of |el| that clips its overflow (up to and including |stop|). */
  const clip = (el, r, stop) => {
    let { left, top, right, bottom } = r;
    for (let e = el; e && e !== document.documentElement; e = e.parentElement) {
      const s = cs(e);
      if (s.overflowX !== 'visible' || s.overflowY !== 'visible' || s.textOverflow === 'ellipsis') {
        const b = e.getBoundingClientRect();
        if (s.overflowX !== 'visible' || s.textOverflow === 'ellipsis') {
          left = Math.max(left, b.left + e.clientLeft);
          right = Math.min(right, b.left + e.clientLeft + e.clientWidth);
        }
        if (s.overflowY !== 'visible') {
          top = Math.max(top, b.top + e.clientTop);
          bottom = Math.min(bottom, b.top + e.clientTop + e.clientHeight);
        }
      }
      if (e === stop) break;
    }
    left = Math.max(left, 0);
    top = Math.max(top, 0);
    right = Math.min(right, innerWidth);
    bottom = Math.min(bottom, innerHeight);
    return right - left > 1 && bottom - top > 1 ? { left, top, right, bottom } : null;
  };
  /** The ink box of an element's own text (its direct text nodes), or of a field's value / placeholder. */
  const textBox = (el) => {
    if (el.matches('input:not([type=checkbox], [type=radio], [type=range], [type=color], [type=file], [type=hidden]), textarea, select')) {
      if (!(el.value || el.placeholder)) return null;
      const s = cs(el);
      const b = el.getBoundingClientRect();
      const pl = parseFloat(s.paddingLeft) + parseFloat(s.borderLeftWidth);
      const pr = parseFloat(s.paddingRight) + parseFloat(s.borderRightWidth);
      const lh = parseFloat(s.fontSize) * 1.2;
      const cy = b.top + b.height / 2;
      return { left: b.left + pl, right: b.right - pr, top: cy - lh / 2, bottom: cy + lh / 2 };
    }
    const range = document.createRange();
    let box = null;
    for (const n of el.childNodes) {
      if (n.nodeType !== 3 || !n.textContent.trim()) continue;
      range.selectNodeContents(n);
      for (const r of range.getClientRects()) {
        if (r.width < 1 || r.height < 1) continue;
        box = box
          ? { left: Math.min(box.left, r.left), top: Math.min(box.top, r.top), right: Math.max(box.right, r.right), bottom: Math.max(box.bottom, r.bottom) }
          : { left: r.left, top: r.top, right: r.right, bottom: r.bottom };
      }
    }
    if (!box) return null;
    // The ink of a line is its font size tall, centred in the line box Range reports (ascent + descent).
    const fs = parseFloat(cs(el).fontSize);
    const ink = Math.min(box.bottom - box.top, fs * 1.02);
    const lines = Math.max(1, Math.round((box.bottom - box.top) / (fs * 1.22)));
    if (lines === 1) {
      const cy = (box.top + box.bottom) / 2;
      box = { ...box, top: cy - ink / 2, bottom: cy + ink / 2 };
    }
    return box;
  };

  const texts = [];
  const walker = document.createTreeWalker(root, NodeFilter.SHOW_ELEMENT);
  for (let el = walker.currentNode; el; el = walker.nextNode()) {
    if (!(el instanceof HTMLElement) || el.closest('svg, script, style, template')) continue;
    if (opts.ignore && el.closest(opts.ignore)) continue;
    const raw = textBox(el);
    if (!raw || hidden(el)) continue;
    const g = ground(el);
    const box = clip(el, raw, g);
    if (!box) continue;
    texts.push({ el, box, g });
    if (!g) continue;
    const b = g.getBoundingClientRect();
    const tall = b.height >= 48;
    const ey = tall ? 6 : opts.edgeYSmall ?? 3;
    const d = { left: box.left - b.left, right: b.right - box.right, top: box.top - b.top, bottom: b.bottom - box.bottom };
    const bad = [];
    if (d.left < EDGE_X - 0.5) bad.push(`left ${d.left.toFixed(1)}`);
    if (d.right < EDGE_X - 0.5) bad.push(`right ${d.right.toFixed(1)}`);
    if (d.top < ey - 0.5) bad.push(`top ${d.top.toFixed(1)}`);
    if (d.bottom < ey - 0.5) bad.push(`bottom ${d.bottom.toFixed(1)}`);
    if (bad.length) say('edge', el, `${bad.join(', ')} px from ${describe(g)}`);
  }

  // Controls: text under a control that is not its own.
  const controls = [...root.querySelectorAll('button, a[href], input, select, textarea, [role="button"], [role="menuitem"]')].filter((c) => {
    const s = cs(c);
    if (s.display === 'none' || s.visibility === 'hidden') return false;
    const r = c.getBoundingClientRect();
    return r.width > 1 && r.height > 1 && !(opts.ignore && c.closest(opts.ignore));
  });
  const meet = (a, b, pad = 1) => Math.min(a.right, b.right) - Math.max(a.left, b.left) > pad && Math.min(a.bottom, b.bottom) - Math.max(a.top, b.top) > pad;
  for (const c of controls) {
    const r = c.getBoundingClientRect();
    for (const t of texts) {
      if (c.contains(t.el) || t.el.contains(c)) continue;
      // Inside a control's own label (a <label> around a switch) is fine.
      if (t.el.closest('label') && t.el.closest('label') === c.closest('label')) continue;
      if (meet(t.box, r)) say('overlap', t.el, `under ${describe(c)}`);
    }
  }
  // Text over text.
  for (let i = 0; i < texts.length; i++) {
    for (let j = i + 1; j < texts.length; j++) {
      const a = texts[i];
      const b = texts[j];
      if (a.el.contains(b.el) || b.el.contains(a.el)) continue;
      const w = Math.min(a.box.right, b.box.right) - Math.max(a.box.left, b.box.left);
      const h = Math.min(a.box.bottom, b.box.bottom) - Math.max(a.box.top, b.box.top);
      if (w > 2 && h > 2) say('collide', a.el, `with "${(b.el.innerText || '').trim().slice(0, 30)}" (${w.toFixed(0)}x${h.toFixed(0)} px)`);
      // On one line with no room between them (one runs into the next: "32 GB0 KB/s").
      else if (h > 0.5 * Math.min(a.box.bottom - a.box.top, b.box.bottom - b.box.top) && w > -2.5)
        say('crowd', a.el, `runs into "${(b.el.innerText || '').trim().slice(0, 30)}" (${(-w).toFixed(1)} px apart)`);
    }
  }
  return out;
}

/** Runs the check in page |p| (ws_cdp_lib connection or one with .js) and returns the problems. */
export async function layoutProblems(p, opts = {}) {
  return p.js(`(${layoutCheck.toString()})(${JSON.stringify(opts)})`);
}
