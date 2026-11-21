"""Veyra brand asset generator.

Regenerates every SVG in ../ plus ../preview.html from the geometry below.
Run:  py build_brand.py     (Python 3.9+, standard library only)

If you hand-edit an SVG afterwards, either port the change here or stop
using this script; it overwrites its outputs.
"""
import json
import math
import os

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.dirname(HERE)

# ---------------------------------------------------------------- palette
PAL = {
    "indigo":   "#4B3FD1",  # primary accent (light UI, plates)
    "indigo_d": "#3A2FB0",  # plate gradient bottom
    "indigo_l": "#5D51E3",  # plate gradient top
    "iris":     "#A49BFF",  # accent on dark UI
    "lavender": "#C9C3FF",  # secondary tint, decorative only
    "violet":   "#8478F0",  # back-arm tone on light backgrounds
    "ink":      "#13121A",  # neutral dark
    "ink_2":    "#1D1C27",  # raised dark surface
    "paper":    "#F7F7FA",  # neutral light
    "slate":    "#5F5E6E",  # secondary text on light
    "fog":      "#A09FB0",  # secondary text on dark
}


def f(v):
    s = f"{v:.2f}".rstrip("0").rstrip(".")
    return "0" if s in ("-0", "") else s


def fp(p):
    return f"{f(p[0])} {f(p[1])}"


def poly_d(poly):
    return "M" + "L".join(fp(p) for p in poly) + "Z"


def clip_half(poly, p, n):
    """Keep the part of polygon where (X - p) . n >= 0 (Sutherland-Hodgman)."""
    out = []
    for i in range(len(poly)):
        a, b = poly[i], poly[(i + 1) % len(poly)]
        da = (a[0] - p[0]) * n[0] + (a[1] - p[1]) * n[1]
        db = (b[0] - p[0]) * n[0] + (b[1] - p[1]) * n[1]
        if da >= 0:
            out.append(a)
        if (da >= 0) != (db >= 0):
            t = da / (da - db)
            out.append((a[0] + t * (b[0] - a[0]), a[1] + t * (b[1] - a[1])))
    return out


def toward(a, b, d):
    dx, dy = b[0] - a[0], b[1] - a[1]
    ln = math.hypot(dx, dy)
    return (a[0] + dx / ln * d, a[1] + dy / ln * d)


def rounded_d(poly, radii):
    """Polygon path with soft (quadratic) corners; radius = tangent length."""
    d = ""
    n = len(poly)
    for i, v in enumerate(poly):
        r = radii[i]
        cmd = "M" if i == 0 else "L"
        if r <= 0:
            d += cmd + fp(v)
        else:
            a = toward(v, poly[i - 1], r)
            b = toward(v, poly[(i + 1) % n], r)
            d += cmd + fp(a) + "Q" + fp(v) + " " + fp(b)
    return d + "Z"


def xf(poly, s, ox, oy, cx=0.0, cy=0.0, sy=None):
    sy = s if sy is None else sy
    return [((x - cx) * s + ox, (y - cy) * sy + oy) for x, y in poly]


def bbox(polys):
    xs = [p[0] for poly in polys for p in poly]
    ys = [p[1] for poly in polys for p in poly]
    return min(xs), min(ys), max(xs), max(ys)


# ---------------------------------------------------------------- concepts
# All glyphs are drawn in the 1024 x 1024 macOS grid (plate 824 @ 100,100).

def fold_geom(gap=20.0, dy=10.0, k=1.0):
    """Two bars form a V; the right bar tucks behind the left one.

    k scales the glyph about its centre (used to size it on the plate).
    """
    y0, y1 = 330 + dy, 698 + dy
    left = [(296, y0), (420, y0), (574, y1), (450, y1)]
    right = [(604, y0), (728, y0), (574, y1), (450, y1)]
    d = (154.0, 368.0)
    ln = math.hypot(*d)
    n = (d[1] / ln, -d[0] / ln)
    p = (420 + gap * n[0], y0 + gap * n[1])
    rc = clip_half(right, p, n)
    if k != 1.0:
        cy = (y0 + y1) / 2
        sc = lambda poly: [(512 + (x - 512) * k, cy + (y - cy) * k) for x, y in poly]
        left, rc, right = sc(left), sc(rc), sc(right)
    return left, rc, right


def crest_geom(ct=356.0, cb=740.0, hw=220.0, band=74.0, gap=26.0,
               r_top=34.0, r_mid=7.0, r_tip=40.0, cx=512.0):
    def half(y):
        return hw * (cb - y) / (cb - ct)
    yb = ct + band
    y2 = yb + gap
    top = [(cx - hw, ct), (cx + hw, ct), (cx + half(yb), yb), (cx - half(yb), yb)]
    body = [(cx - half(y2), y2), (cx + half(y2), y2), (cx, cb)]
    return top, [r_top, r_top, r_mid, r_mid], body, [r_mid, r_mid, r_tip]


def horizon_pts(y=450.0, dip=176.0, cx=512.0, half_dip=120.0, reach=230.0):
    return [(cx - reach, y), (cx - half_dip, y), (cx, y + dip),
            (cx + half_dip, y), (cx + reach, y)]


HORIZON_W = 64.0

SHADOW = ('<filter id="{id}" x="-10%" y="-10%" width="120%" height="126%">'
          '<feDropShadow dx="0" dy="12" stdDeviation="14" flood-color="#0B0A1A" '
          'flood-opacity=".26"/></filter>')


def plate(pid, fill, stroke=None):
    s = f' stroke="{stroke}" stroke-width="2"' if stroke else ""
    return (f'<rect x="100" y="100" width="824" height="824" rx="185" '
            f'fill="{fill}"{s} filter="url(#{pid}-sh)"/>')


def grad(gid, top, bottom):
    return (f'<linearGradient id="{gid}" x1="0" y1="0" x2="0" y2="1">'
            f'<stop offset="0" stop-color="{top}"/><stop offset="1" stop-color="{bottom}"/>'
            f'</linearGradient>')


# --- glyph markup builders (return inner SVG markup) -----------------------

def fold_glyph(c_front, c_back, s=1.0, ox=0.0, oy=0.0, cx=0.0, cy=0.0, gap=20.0, sy=None, k=1.0):
    left, rc, _ = fold_geom(gap=gap, k=k)
    return (f'<path fill="{c_back}" d="{poly_d(xf(rc, s, ox, oy, cx, cy, sy))}"/>'
            f'<path fill="{c_front}" d="{poly_d(xf(left, s, ox, oy, cx, cy, sy))}"/>')


def crest_glyph(c_top, c_body, **kw):
    top, rt, body, rb = crest_geom(**kw)
    return (f'<path fill="{c_top}" d="{rounded_d(top, rt)}"/>'
            f'<path fill="{c_body}" d="{rounded_d(body, rb)}"/>')


def horizon_glyph(color, pts=None, w=HORIZON_W):
    pts = pts or horizon_pts()
    d = "M" + "L".join(fp(p) for p in pts)
    return (f'<path d="{d}" fill="none" stroke="{color}" stroke-width="{f(w)}" '
            f'stroke-linecap="round" stroke-linejoin="round"/>')


# glyph bounding boxes in 1024 space (used for flat/square crops)
def glyph_box(name):
    if name == "fold":
        l, r, _ = fold_geom()
        return bbox([l, r])
    if name == "crest":
        t, _, b, _ = crest_geom()
        return bbox([t, b])
    p = horizon_pts()
    x0, y0, x1, y1 = bbox([p])
    h = HORIZON_W / 2
    return x0 - h, y0 - h, x1 + h, y1 + h


def square_viewbox(name, fill=0.86):
    x0, y0, x1, y1 = glyph_box(name)
    side = max(x1 - x0, y1 - y0) / fill
    cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
    return f"{f(cx - side / 2)} {f(cy - side / 2)} {f(side)} {f(side)}"


def svg(viewbox, body, title, w=None, h=None):
    size = f' width="{w}" height="{h}"' if w else ""
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="{viewbox}"{size} '
            f'role="img" aria-label="{title}">\n<title>{title}</title>\n{body}\n</svg>\n')


P = PAL


def glyph_markup(name, variant):
    """variant: plate | flat | flatdark | black | white."""
    if name == "fold":
        cols = {"plate": ("#FFFFFF", P["lavender"]), "flat": (P["indigo"], P["violet"]),
                "flatdark": (P["iris"], "#6E62EC"), "black": ("#000000",) * 2,
                "white": ("#FFFFFF",) * 2}[variant]
        return fold_glyph(*cols, k=1.1 if variant == "plate" else 1.0)
    if name == "crest":
        cols = {"plate": ("#ECEAFF", P["iris"]), "flat": (P["ink"], P["indigo"]),
                "flatdark": (P["paper"], P["iris"]), "black": ("#000000",) * 2,
                "white": ("#FFFFFF",) * 2}[variant]
        return crest_glyph(*cols)
    col = {"plate": P["indigo"], "flat": P["indigo"], "flatdark": P["iris"],
           "black": "#000000", "white": "#FFFFFF"}[variant]
    return horizon_glyph(col)


def plate_icon(name, idp=None):
    idp = idp or name
    if name == "fold":
        defs = grad(f"{idp}-bg", P["indigo_l"], P["indigo_d"]) + SHADOW.format(id=f"{idp}-sh")
        pl = plate(idp, f"url(#{idp}-bg)")
    elif name == "crest":
        defs = grad(f"{idp}-bg", "#201E30", P["ink"]) + SHADOW.format(id=f"{idp}-sh")
        pl = plate(idp, f"url(#{idp}-bg)", stroke="#3A3850")
    else:
        defs = grad(f"{idp}-bg", "#FFFFFF", "#ECEBF3") + SHADOW.format(id=f"{idp}-sh")
        pl = plate(idp, f"url(#{idp}-bg)")
    return f"<defs>{defs}</defs>\n{pl}\n{glyph_markup(name, 'plate')}"


# --- 16 px variants (full-bleed plate, thicker strokes, no hairlines) -------

def small_icon(name, mono=None):
    if name == "fold":
        bg, front, back = P["indigo"], "#FFFFFF", P["lavender"]
        left, _, right = fold_geom()
        s, sy = 0.025, 9.0 / 368
        x0, y0, x1, y1 = bbox([left, right])
        tr = lambda poly: xf(poly, s, 8, 3.6, 512, y0, sy)
        g = (f'<path fill="{back}" d="{poly_d(tr(right))}"/>'
             f'<path fill="{front}" d="{poly_d(tr(left))}"/>')
    elif name == "crest":
        bg = P["ink"]
        top, rt, body, rb = crest_geom(ct=3.4, cb=13.4, hw=6.1, band=2.1, gap=1.3,
                                       r_top=1.0, r_mid=0.2, r_tip=1.4, cx=8)
        g = (f'<path fill="#ECEAFF" d="{rounded_d(top, rt)}"/>'
             f'<path fill="{P["iris"]}" d="{rounded_d(body, rb)}"/>')
    else:
        bg = "#FFFFFF"
        pts = horizon_pts(y=6.2, dip=4.4, cx=8, half_dip=3.0, reach=5.4)
        g = horizon_glyph(P["indigo"], pts, 2.3)
    border = (' stroke="#D9D8E3" stroke-width=".6"' if name == "horizon" else "")
    inset = 0.3 if name == "horizon" else 0
    rect = (f'<rect x="{f(inset)}" y="{f(inset)}" width="{f(16 - 2 * inset)}" '
            f'height="{f(16 - 2 * inset)}" rx="3.6" fill="{bg}"{border}/>')
    return rect + "\n" + g


# ---------------------------------------------------------------- wordmark
# Custom geometric lowercase, drawn as filled outlines (no font involved).
# Units: x-height 100 (y 20..120), baseline y=120, descender y=160, stem 16.

def P_(cx, cy, r, a):
    return (cx + r * math.cos(math.radians(a)), cy - r * math.sin(math.radians(a)))


def ring_seg(cx, cy, R, r, a0, a1):
    large = 1 if (a1 - a0) > 180 else 0
    p0, p1 = P_(cx, cy, R, a0), P_(cx, cy, R, a1)
    q1, q0 = P_(cx, cy, r, a1), P_(cx, cy, r, a0)
    return (f"M{fp(p0)}A{f(R)} {f(R)} 0 {large} 0 {fp(p1)}"
            f"L{fp(q1)}A{f(r)} {f(r)} 0 {large} 1 {fp(q0)}Z")


def ring(cx, cy, R, r):
    return (f"M{f(cx - R)} {f(cy)}a{f(R)} {f(R)} 0 1 0 {f(2 * R)} 0"
            f"a{f(R)} {f(R)} 0 1 0 {f(-2 * R)} 0Z"
            f"M{f(cx - r)} {f(cy)}a{f(r)} {f(r)} 0 1 1 {f(2 * r)} 0"
            f"a{f(r)} {f(r)} 0 1 1 {f(-2 * r)} 0Z")


def rect_d(x0, y0, x1, y1):
    return f"M{f(x0)} {f(y0)}H{f(x1)}V{f(y1)}H{f(x0)}Z"


def letters():
    """Return list of path d strings for 'veyra' and the advance width."""
    paths = []
    sh = lambda poly, dx: [(x + dx, y) for x, y in poly]
    # v
    v = [(0, 20), (17.6, 20), (46, 96.8), (74.4, 20), (92, 20), (55, 120), (37, 120)]
    paths.append(poly_d(sh(v, 0)))
    # e
    ex = 96 + 51
    a0 = -math.degrees(math.asin(8 / 51))          # ring covers the bar's end
    paths.append(ring_seg(ex, 70, 51, 35, a0, 322))
    paths.append(rect_d(ex - 36, 62, ex + math.sqrt(51**2 - 8**2) - 0.05, 78))
    # y
    y = [(0, 20), (17.6, 20), (46, 96.8), (74.4, 20), (92, 20), (40.2, 160),
         (22.6, 160), (37.2, 120.5)]
    paths.append(poly_d(sh(y, 206)))
    # r
    rx = 309
    paths.append(rect_d(rx, 20, rx + 16, 120))
    paths.append(ring_seg(rx + 44, 63, 44, 28, 40, 180))
    # a
    ax = 394 + 51
    paths.append(ring(ax, 70, 51, 35))
    paths.append(rect_d(ax + 35, 20, ax + 51, 120))
    return paths, WM_W


WM_W = 496.0
WM_BOX = (0.0, 19.0, WM_W, 160.0)  # x0, y0, x1, y1 (incl. overshoot/descender)


def wordmark_markup(color, dx=0.0, dy=0.0, s=1.0):
    paths, _ = letters()
    t = f' transform="translate({f(dx)} {f(dy)}) scale({f(s)})"' if (dx or dy or s != 1) else ""
    return f'<g fill="{color}"{t}>' + "".join(f'<path d="{d}"/>' for d in paths) + "</g>"


def mark_in_box(front, back, x, y, h):
    """Fold mark scaled so its height is h, top-left at (x, y). Returns (markup, width)."""
    l, rc, _ = fold_geom()
    x0, y0, x1, y1 = bbox([l, rc])
    s = h / (y1 - y0)
    return fold_glyph(front, back, s, x, y, x0, y0), (x1 - x0) * s


def lockup_horizontal(on):
    front, back, text = ((P["indigo"], P["violet"], P["ink"]) if on == "light"
                         else (P["iris"], "#6E62EC", P["paper"]))
    mh = 150.0                       # mark height = 1.5 x-height
    my = 70 - mh / 2                 # centered on the x-height band
    mark, mw = mark_in_box(front, back, 0, my, mh)
    gap = 0.36 * mw
    wm = wordmark_markup(text, dx=mw + gap)
    x1 = mw + gap + WM_W
    vb = f"0 {f(my)} {f(x1)} {f(160 - my)}"
    return vb, mark + wm


def lockup_stacked(on):
    front, back, text = ((P["indigo"], P["violet"], P["ink"]) if on == "light"
                         else (P["iris"], "#6E62EC", P["paper"]))
    mh = 250.0
    l, rc, _ = fold_geom()
    x0, y0, x1, y1 = bbox([l, rc])
    mw = (x1 - x0) * mh / (y1 - y0)
    mark, _ = mark_in_box(front, back, WM_W / 2 - mw / 2, 0, mh)
    wy = mh + 64 - 19                # 64 units between mark and x-height top
    wm = wordmark_markup(text, dy=wy)
    vb = f"0 0 {f(WM_W)} {f(wy + 160)}"
    return vb, mark + wm


# ---------------------------------------------------------------- color math

def hex_rgb(h):
    h = h.lstrip("#")
    return tuple(int(h[i:i + 2], 16) / 255 for i in (0, 2, 4))


def lin(c):
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def lum(h):
    r, g, b = (lin(c) for c in hex_rgb(h))
    return 0.2126 * r + 0.7152 * g + 0.0722 * b


def contrast(a, b):
    la, lb = sorted((lum(a), lum(b)), reverse=True)
    return (la + 0.05) / (lb + 0.05)


def to_oklch(h):
    r, g, b = (lin(c) for c in hex_rgb(h))
    l_ = 0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b
    m_ = 0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b
    s_ = 0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b
    l_, m_, s_ = (math.copysign(abs(v) ** (1 / 3), v) for v in (l_, m_, s_))
    L = 0.2104542553 * l_ + 0.7936177850 * m_ - 0.0040720468 * s_
    A = 1.9779984951 * l_ - 2.4285922050 * m_ + 0.4505937099 * s_
    B = 0.0259040371 * l_ + 0.7827717662 * m_ - 0.8086757660 * s_
    return L, math.hypot(A, B), math.degrees(math.atan2(B, A)) % 360


def from_oklch(L, C, H):
    A, B = C * math.cos(math.radians(H)), C * math.sin(math.radians(H))
    l_ = (L + 0.3963377774 * A + 0.2158037573 * B) ** 3
    m_ = (L - 0.1055613458 * A - 0.0638541728 * B) ** 3
    s_ = (L - 0.0894841775 * A - 1.2914855480 * B) ** 3
    r = 4.0767416621 * l_ - 3.3077115913 * m_ + 0.2309699292 * s_
    g = -1.2684380046 * l_ + 2.6097574011 * m_ - 0.3413193965 * s_
    b = -0.0041960863 * l_ - 0.7034186147 * m_ + 1.7076147010 * s_
    return r, g, b


def gamma(c):
    return 12.92 * c if c <= 0.0031308 else 1.055 * c ** (1 / 2.4) - 0.055


def oklch_hex(L, C, H):
    for _ in range(60):                       # reduce chroma until in sRGB gamut
        rgb = from_oklch(L, C, H)
        if all(-1e-4 <= v <= 1 + 1e-4 for v in rgb):
            break
        C *= 0.95
    return "#" + "".join(f"{round(max(0, min(1, gamma(max(0, v)))) * 255):02X}" for v in rgb)


def ramp(accent):
    _, C, H = to_oklch(accent)
    steps = [(50, .975), (100, .945), (200, .89), (300, .79), (400, .68), (500, .58),
             (600, .5), (700, .43), (800, .35), (900, .27), (950, .2)]
    out = []
    for k, L in steps:
        c = C * (0.25 if L > .93 else 0.55 if L > .85 else 0.8 if L < .4 else 1.0)
        out.append((k, oklch_hex(L, c, H)))
    return out


# ---------------------------------------------------------------- writing

FILES = []


def write(name, text):
    with open(os.path.join(OUT, name), "w", encoding="utf-8", newline="\n") as fh:
        fh.write(text)
    FILES.append(name)


CONCEPTS = [
    ("fold", "Fold"),
    ("crest", "Crest"),
    ("horizon", "Horizon"),
]


def build_svgs():
    for key, label in CONCEPTS:
        write(f"icon-{key}.svg", svg("0 0 1024 1024", plate_icon(key), f"Veyra app icon, {label}"))
        vb = square_viewbox(key)
        write(f"icon-{key}-flat.svg", svg(vb, glyph_markup(key, "flat"),
                                          f"Veyra mark, {label}, for light backgrounds"))
        write(f"icon-{key}-flat-dark.svg", svg(vb, glyph_markup(key, "flatdark"),
                                               f"Veyra mark, {label}, for dark backgrounds"))
        write(f"icon-{key}-mono-black.svg", svg(vb, glyph_markup(key, "black"),
                                                f"Veyra mark, {label}, black"))
        write(f"icon-{key}-mono-white.svg", svg(vb, glyph_markup(key, "white"),
                                                f"Veyra mark, {label}, white"))
        write(f"icon-{key}-16.svg", svg("0 0 16 16", small_icon(key),
                                        f"Veyra icon, {label}, 16 px"))
    vb = f"{f(WM_BOX[0])} {f(WM_BOX[1])} {f(WM_BOX[2] - WM_BOX[0])} {f(WM_BOX[3] - WM_BOX[1])}"
    write("logo-wordmark-on-light.svg", svg(vb, wordmark_markup(P["ink"]), "veyra"))
    write("logo-wordmark-on-dark.svg", svg(vb, wordmark_markup(P["paper"]), "veyra"))
    for on in ("light", "dark"):
        v, b = lockup_horizontal(on)
        write(f"logo-horizontal-on-{on}.svg", svg(v, b, "Veyra"))
        v, b = lockup_stacked(on)
        write(f"logo-stacked-on-{on}.svg", svg(v, b, "Veyra"))


# ---------------------------------------------------------------- preview

SLOGANS = [
    ("The web, quietly.", "Calm interface, no telemetry, idle means idle: three promises the spec already makes.", True),
    ("Quiet by default.", "Same idea as a principle: nothing phones home and nothing shouts for attention."),
    ("Yours, end to end.", "Self-hosted, end-to-end encrypted sync; the data and the server belong to you."),
    ("Less chrome. More page.", "Content first: a small frame and vertical tabs leave the page the room."),
    ("Calm, private, keyboard-fast.", "The three product values, said plainly."),
    ("Your browser, on your terms.", "Owned infrastructure: sync and updates run where you decide."),
    ("Nothing phones home.", "No telemetry; an idle install talks only to endpoints you configured (SC-4)."),
    ("Browse with a clear head.", "Calm UI and blocking reduce noise; a human benefit, not a tech claim."),
]
DESCRIPTOR = ("Veyra is a calm, private Chromium-based browser for Windows and macOS, "
              "with built-in blocking, end-to-end encrypted sync to your own server, "
              "and an AI assistant that works on the pages you choose.")


CONCEPT_NOTES = {
    "fold": ("Two bars form a V; the right bar tucks behind the left one. Two devices, one "
             "continuous thread: the sync idea, reduced to a letter.",
             "Angular two-part letterform on an indigo plate. No circle, no animal, no swirl; "
             "unlike Vivaldi's rounded single-stroke V with a dot, it is built from straight "
             "parallel bars with a visible tuck."),
    "crest": ("An inverted rounded triangle split by one horizontal cut: the top band is the "
              "browser frame, the body is the page, and the silhouette reads as both a V and a "
              "quiet shield.",
              "A flat geometric badge on a near-black plate. Not a lion (Brave), not an onion "
              "(Tor), not an orb; the shield cue is implied by the silhouette only."),
    "horizon": ("A single line: a level horizon that dips once into a V. One path, nothing "
                "extra; calm, content first.",
                "Monoline on a light plate, matching a stroke icon set (Lucide/Phosphor). No "
                "circle or globe; nothing like the filled shapes of other browser icons."),
}


def symbol(sid, viewbox, body):
    return f'<symbol id="{sid}" viewBox="{viewbox}">{body}</symbol>'


def build_preview():
    syms = []
    standalone = {}
    for key, _ in CONCEPTS:
        syms.append(symbol(f"{key}-plate", "0 0 1024 1024", plate_icon(key, f"s-{key}")))
        vb = square_viewbox(key)
        syms.append(symbol(f"{key}-flat", vb, glyph_markup(key, "flat")))
        syms.append(symbol(f"{key}-flatdark", vb, glyph_markup(key, "flatdark")))
        syms.append(symbol(f"{key}-black", vb, glyph_markup(key, "black")))
        syms.append(symbol(f"{key}-white", vb, glyph_markup(key, "white")))
        syms.append(symbol(f"{key}-16", "0 0 16 16", small_icon(key)))
        standalone[f"{key}-16"] = svg("0 0 16 16", small_icon(key), key)
        standalone[f"{key}-plate"] = svg("0 0 1024 1024", plate_icon(key, f"x-{key}"), key)
    for on in ("light", "dark"):
        v, b = lockup_horizontal(on)
        syms.append(symbol(f"lock-h-{on}", v, b))
        v, b = lockup_stacked(on)
        syms.append(symbol(f"lock-s-{on}", v, b))
    vb = f"0 19 {f(WM_W)} 141"
    syms.append(symbol("wm-light", vb, wordmark_markup(P["ink"])))
    syms.append(symbol("wm-dark", vb, wordmark_markup(P["paper"])))

    def use(sid, size, cls="", extra=""):
        return (f'<svg class="{cls}" width="{size}" height="{size}" {extra}>'
                f'<use href="#{sid}"/></svg>')

    # --- concept sections
    sec = []
    for key, label in CONCEPTS:
        meaning, diff = CONCEPT_NOTES[key]
        rec = ' <span class="badge">Recommended</span>' if key == "fold" else ""
        rows = []
        for theme in ("light", "dark"):
            flat = "flat" if theme == "light" else "flatdark"
            mono = "black" if theme == "light" else "white"
            cells = "".join(
                f'<figure>{use(key + "-plate", s)}<figcaption>{s}</figcaption></figure>'
                for s in (256, 64, 32, 16))
            cells += (f'<figure>{use(key + "-16", 32)}<figcaption>32 · small</figcaption></figure>'
                      f'<figure>{use(key + "-16", 16)}<figcaption>16 · small</figcaption></figure>'
                      f'<figure>{use(key + "-" + flat, 64)}<figcaption>flat 64</figcaption></figure>'
                      f'<figure>{use(key + "-" + flat, 24)}<figcaption>flat 24</figcaption></figure>'
                      f'<figure>{use(key + "-" + flat, 16)}<figcaption>flat 16</figcaption></figure>'
                      f'<figure>{use(key + "-" + mono, 64)}<figcaption>mono</figcaption></figure>'
                      f'<figure>{use(key + "-" + mono, 16)}<figcaption>mono 16</figcaption></figure>')
            rows.append(f'<div class="strip {theme}">{cells}</div>')
        pix = (f'<div class="pix"><div><canvas data-src="{key}-16" data-px="16"></canvas>'
               f'<span>16 px raster, small variant, ×6</span></div>'
               f'<div><canvas data-src="{key}-plate" data-px="32"></canvas>'
               f'<span>32 px raster, full icon, ×3</span></div>'
               f'<div><canvas data-src="{key}-plate" data-px="16"></canvas>'
               f'<span>16 px raster, full icon, ×6</span></div></div>')
        big = (f'<details><summary>Show at 1024 px (actual size), light and dark</summary>'
               f'<div class="big"><div class="light">{use(key + "-plate", 1024)}</div>'
               f'<div class="dark">{use(key + "-plate", 1024)}</div></div></details>')
        sec.append(f'<section id="c-{key}"><h2>{label}{rec}</h2>'
                   f'<p class="lede">{meaning}</p><p class="note"><b>How it differs:</b> {diff}</p>'
                   f'{"".join(rows)}{pix}{big}</section>')

    # --- dock & taskbar
    def ph(color, shape):
        return (f'<svg width="64" height="64" viewBox="0 0 1024 1024"><rect x="100" y="100" '
                f'width="824" height="824" rx="185" fill="{color}"/>{shape}</svg>')
    placeholders = [
        ph("#E9E9EE", '<rect x="300" y="300" width="424" height="424" rx="40" fill="#B8B8C4"/>'),
        ph("#2E7D5B", '<rect x="290" y="380" width="444" height="70" rx="35" fill="#fff"/>'
                      '<rect x="290" y="560" width="300" height="70" rx="35" fill="#fff"/>'),
        ph("#F2B33D", '<rect x="330" y="300" width="364" height="424" rx="30" fill="#fff"/>'),
    ]
    dock_icons = (placeholders[0] + use("fold-plate", 64, "dk") + placeholders[1]
                  + use("crest-plate", 64, "dk") + use("horizon-plate", 64, "dk") + placeholders[2])
    dock = ""
    for theme in ("light", "dark"):
        dock += (f'<div class="desk {theme}"><div class="dock">{dock_icons}</div></div>')
    tb_items = ""
    for key, _ in CONCEPTS:
        tb_items += f'<span class="tbi">{use(key + "-flat", 24, "", "")}</span>'
    tb_dark = ""
    for key, _ in CONCEPTS:
        tb_dark += f'<span class="tbi">{use(key + "-flatdark", 24)}</span>'
    generic = '<span class="tbi"><svg width="24" height="24"><rect x="3" y="3" width="18" height="18" rx="4" fill="#8A8A99"/></svg></span>'
    taskbar = (f'<div class="taskbar light">{generic}{tb_items}{generic}</div>'
               f'<div class="taskbar dark">{generic}{tb_dark}{generic}</div>')

    # --- mock browser (vertical tabs, light + dark)
    def mock(theme):
        tabs = [("veyra", "New Tab", True), ("A", "Arch notes · docs", False),
                ("G", "issue #142 · tracker", False), ("M", "Mail", False),
                ("R", "Reading: color in OKLCH", False)]
        items = ""
        for fav, title, active in tabs:
            if fav == "veyra":
                icon = f'<svg width="16" height="16"><use class="swap16" href="#fold-16"/></svg>'
            else:
                icon = f'<span class="fav">{fav}</span>'
            items += f'<li class="{"on" if active else ""}">{icon}<span>{title}</span></li>'
        flat = "flat" if theme == "light" else "flatdark"
        wm = "wm-light" if theme == "light" else "wm-dark"
        return (f'<div class="win {theme}"><div class="titlebar"><span class="lights">'
                f'<i></i><i></i><i></i></span><span class="nav">‹ › ↻</span>'
                f'<span class="omni">veyra://newtab</span><span class="shield">◇</span></div>'
                f'<div class="body"><aside><div class="brandrow"><svg width="18" height="18">'
                f'<use class="swapflat" data-t="{flat}" href="#fold-{flat}"/></svg>'
                f'<svg width="52" height="15"><use href="#{wm}"/></svg></div>'
                f'<ul>{items}</ul><div class="newtab">＋ New tab</div></aside>'
                f'<main><svg width="72" height="72"><use class="swapflat" data-t="{flat}" href="#fold-{flat}"/></svg>'
                f'<div class="search">Search or enter address</div>'
                f'<p class="quiet">The web, quietly.</p></main></div></div>')
    mocks = mock("light") + mock("dark")

    # --- palette
    sw = [("Indigo", "indigo", "Primary accent; buttons, links and focus on light; icon plate."),
          ("Iris", "iris", "Accent on dark surfaces; links, focus, active tab marker."),
          ("Lavender", "lavender", "Secondary tint; decorative only (back arm, highlights)."),
          ("Ink", "ink", "Neutral dark; text on light, dark theme background."),
          ("Paper", "paper", "Neutral light; light theme background, text on dark."),
          ("Slate", "slate", "Secondary text on light."),
          ("Fog", "fog", "Secondary text on dark.")]
    swatches = ""
    for name, k, use_ in sw:
        hx = P[k]
        cw, ci = contrast(hx, "#FFFFFF"), contrast(hx, P["ink"])
        cp = contrast(hx, P["paper"])
        swatches += (f'<div class="sw"><div class="chip" style="background:{hx}"></div>'
                     f'<b>{name}</b><code>{hx}</code><small>{use_}</small>'
                     f'<small class="cr">vs white {cw:.2f} · vs Paper {cp:.2f} · vs Ink {ci:.2f}</small></div>')
    pairs = [("White on Indigo (button)", "#FFFFFF", P["indigo"]),
             ("Indigo on Paper (link)", P["indigo"], P["paper"]),
             ("Ink on Iris (dark button)", P["ink"], P["iris"]),
             ("Iris on Ink (dark link)", P["iris"], P["ink"]),
             ("Ink on Paper (body)", P["ink"], P["paper"]),
             ("Slate on Paper (secondary)", P["slate"], P["paper"]),
             ("Fog on Ink (secondary)", P["fog"], P["ink"]),
             ("Iris on Ink-2 (raised)", P["iris"], P["ink_2"])]
    ptab = ""
    for lbl, fg, bg in pairs:
        c = contrast(fg, bg)
        ok = "AA" if c >= 4.5 else ("AA large/UI" if c >= 3 else "fail")
        ptab += (f'<tr><td><span class="pair" style="color:{fg};background:{bg}">Aa veyra</span></td>'
                 f'<td>{lbl}</td><td>{c:.2f}:1</td><td>{ok}</td></tr>')
    rmp = "".join(f'<div class="rs" style="background:{h}"><span style="color:'
                  f'{"#13121A" if lum(h) > .18 else "#fff"}">{k}<br>{h}</span></div>'
                  for k, h in ramp(P["indigo"]))

    slog = "".join(
        f'<li class="{"rec" if len(s) > 2 else ""}"><b>{s[0]}</b>'
        f'{" <span class=badge>Recommended</span>" if len(s) > 2 else ""}<br><small>{s[1]}</small></li>'
        for s in SLOGANS)

    lock = (f'<div class="locks"><div class="light">{use("lock-h-light", 0, "lh")}'
            f'{use("lock-s-light", 0, "ls")}{use("wm-light", 0, "lw")}</div>'
            f'<div class="dark">{use("lock-h-dark", 0, "lh")}{use("lock-s-dark", 0, "ls")}'
            f'{use("wm-dark", 0, "lw")}</div></div>')

    data_js = json.dumps(standalone)
    html = TEMPLATE
    for k, v in {
        "%%SYMBOLS%%": "".join(syms), "%%SECTIONS%%": "".join(sec), "%%DOCK%%": dock,
        "%%TASKBAR%%": taskbar, "%%MOCKS%%": mocks, "%%SWATCHES%%": swatches,
        "%%PAIRS%%": ptab, "%%RAMP%%": rmp, "%%SLOGANS%%": slog, "%%LOCKUPS%%": lock,
        "%%DESCRIPTOR%%": DESCRIPTOR, "%%DATA%%": data_js,
        "%%INDIGO%%": P["indigo"], "%%IRIS%%": P["iris"], "%%INK%%": P["ink"],
        "%%INK2%%": P["ink_2"], "%%PAPER%%": P["paper"], "%%SLATE%%": P["slate"],
        "%%FOG%%": P["fog"],
    }.items():
        html = html.replace(k, v)
    write("preview.html", html)


TEMPLATE = r"""<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Veyra Brand Preview</title>
<style>
:root{--ink:%%INK%%;--ink2:%%INK2%%;--paper:%%PAPER%%;--indigo:%%INDIGO%%;--iris:%%IRIS%%;--slate:%%SLATE%%;--fog:%%FOG%%;
--bg:#EEEEF3;--fg:var(--ink);--card:#fff;--line:#DCDBE6;--muted:var(--slate)}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--fg);font:15px/1.5 "Segoe UI Variable","Segoe UI",-apple-system,BlinkMacSystemFont,"SF Pro Text",system-ui,sans-serif}
header,section,.wrap{max-width:1180px;margin:0 auto;padding:0 20px}
header{padding-top:36px;padding-bottom:8px}
header .hl{display:flex;align-items:center;gap:20px;flex-wrap:wrap}
h1{font-size:28px;margin:0;font-weight:600;letter-spacing:-.01em}
h2{font-size:20px;margin:40px 0 6px;font-weight:600}
h3{font-size:15px;margin:22px 0 8px;font-weight:600;color:var(--muted);text-transform:uppercase;letter-spacing:.06em}
.lede{margin:0 0 4px;max-width:760px}.note{margin:0 0 14px;color:var(--muted);max-width:820px;font-size:14px}
nav{display:flex;gap:6px;flex-wrap:wrap;margin:14px 0 0}
nav a{color:var(--indigo);text-decoration:none;font-size:14px;padding:4px 10px;border:1px solid var(--line);border-radius:99px;background:#fff}
.badge{display:inline-block;font-size:11px;font-weight:600;letter-spacing:.04em;text-transform:uppercase;background:var(--indigo);color:#fff;border-radius:99px;padding:2px 8px;vertical-align:middle;margin-left:8px}
.light{background:#FFFFFF;color:var(--ink)}.dark{background:#16151D;color:var(--paper)}
.strip{display:flex;align-items:flex-end;gap:22px;flex-wrap:wrap;padding:20px;border-radius:14px;margin:0 0 10px;border:1px solid var(--line)}
.strip.dark{border-color:#2A2935}
figure{margin:0;display:flex;flex-direction:column;align-items:center;gap:6px}
figcaption{font-size:11px;opacity:.6;white-space:nowrap}
.pix{display:flex;gap:24px;flex-wrap:wrap;margin:6px 0 10px;font-size:12px;color:var(--muted)}
.pix>div{display:flex;flex-direction:column;gap:6px;align-items:flex-start}
.pix canvas{width:96px;height:96px;image-rendering:pixelated;border:1px solid var(--line);background:#fff;background-image:linear-gradient(45deg,#eee 25%,transparent 25%,transparent 75%,#eee 75%),linear-gradient(45deg,#eee 25%,transparent 25%,transparent 75%,#eee 75%);background-size:12px 12px;background-position:0 0,6px 6px}
details{margin:6px 0 0}summary{cursor:pointer;color:var(--indigo);font-size:14px}
.big{overflow-x:auto;display:flex;gap:0;margin-top:10px;border-radius:14px}
.big>div{flex:0 0 auto;line-height:0}
.desk{padding:38px 20px 16px;border-radius:14px;margin-bottom:10px;display:flex;justify-content:center}
.desk.light{background:linear-gradient(160deg,#DCD9F2,#F3EEE6)}.desk.dark{background:linear-gradient(160deg,#1E1C33,#0E0E14)}
.dock{display:flex;gap:8px;padding:8px 10px;border-radius:24px;background:rgba(255,255,255,.45);border:1px solid rgba(255,255,255,.6);backdrop-filter:blur(10px)}
.desk.dark .dock{background:rgba(40,38,52,.6);border-color:rgba(255,255,255,.12)}
.dock svg{display:block}
.taskbar{display:flex;justify-content:center;gap:4px;padding:4px;border-radius:10px;margin-bottom:10px;border:1px solid var(--line)}
.taskbar.light{background:#F3F3F6}.taskbar.dark{background:#202027;border-color:#2c2c36}
.tbi{width:40px;height:40px;display:flex;align-items:center;justify-content:center;border-radius:6px}
.tbi:hover{background:rgba(127,127,127,.15)}
.switch{display:flex;gap:6px;margin:6px 0 14px;flex-wrap:wrap}
.switch button{font:inherit;font-size:14px;padding:5px 14px;border-radius:99px;border:1px solid var(--line);background:#fff;color:var(--ink);cursor:pointer}
.switch button[aria-pressed=true]{background:var(--indigo);color:#fff;border-color:var(--indigo)}
.mocks{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,520px),1fr));gap:16px}
.win{border-radius:12px;overflow:hidden;border:1px solid var(--line);box-shadow:0 10px 30px rgba(20,18,40,.12);font-size:13px}
.win.dark{border-color:#2A2935}
.titlebar{height:40px;display:flex;align-items:center;gap:12px;padding:0 12px;border-bottom:1px solid rgba(127,127,140,.18)}
.win.light .titlebar{background:#F4F4F8}.win.dark .titlebar{background:#1B1A23}
.lights{display:flex;gap:7px}.lights i{width:11px;height:11px;border-radius:50%;background:#E25C55}.lights i:nth-child(2){background:#E6B33E}.lights i:nth-child(3){background:#5DBE5A}
.nav{opacity:.55;letter-spacing:6px;font-size:14px}
.omni{flex:1;height:26px;border-radius:8px;display:flex;align-items:center;padding:0 12px;font-size:12.5px}
.win.light .omni{background:#fff;border:1px solid #E2E1EA;color:var(--slate)}.win.dark .omni{background:#24232E;color:var(--fog)}
.shield{opacity:.6}
.body{display:flex;height:300px}
aside{width:210px;padding:10px 8px;display:flex;flex-direction:column;gap:4px}
.win.light aside{background:#F4F4F8}.win.dark aside{background:#1B1A23}
.brandrow{display:flex;align-items:flex-start;gap:8px;padding:4px 8px 10px}.brandrow svg+svg{margin-top:3px}
aside ul{list-style:none;margin:0;padding:0;display:flex;flex-direction:column;gap:2px}
aside li{display:flex;align-items:center;gap:9px;padding:6px 8px;border-radius:8px;white-space:nowrap;overflow:hidden}
aside li span:last-child{overflow:hidden;text-overflow:ellipsis}
.win.light li.on{background:#fff;box-shadow:0 1px 2px rgba(20,18,40,.08),inset 2px 0 0 var(--indigo)}
.win.dark li.on{background:#2A2936;box-shadow:inset 2px 0 0 var(--iris)}
.fav{width:16px;height:16px;border-radius:4px;display:inline-flex;align-items:center;justify-content:center;font-size:10px;font-weight:700;background:#8A8A99;color:#fff;flex:0 0 16px}
.newtab{padding:6px 8px;opacity:.55}
main{flex:1;display:flex;flex-direction:column;align-items:center;justify-content:center;gap:16px}
.win.light main{background:#fff}.win.dark main{background:#13121A}
.search{width:min(80%,340px);height:38px;border-radius:12px;display:flex;align-items:center;padding:0 14px;font-size:13px}
.win.light .search{background:#F4F4F8;color:var(--slate)}.win.dark .search{background:#22212C;color:var(--fog)}
.quiet{margin:0;font-size:12.5px;opacity:.55}
.locks{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,440px),1fr));gap:12px}
.locks>div{border-radius:14px;padding:34px;display:flex;flex-direction:column;align-items:center;gap:40px;border:1px solid var(--line)}
.locks .dark{border-color:#2A2935}
.lh{width:min(100%,330px);height:auto;aspect-ratio:3.9/1}.ls{width:150px;height:auto;aspect-ratio:1/0.95}.lw{width:200px;height:auto;aspect-ratio:496/141}
.lh,.ls,.lw{display:block}
.sws{display:grid;grid-template-columns:repeat(auto-fill,minmax(150px,1fr));gap:12px}
.sw{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:10px;display:flex;flex-direction:column;gap:3px}
.chip{height:64px;border-radius:8px;border:1px solid rgba(0,0,0,.06);margin-bottom:6px}
.sw code{font-size:13px}.sw small{color:var(--muted);font-size:12px;line-height:1.35}.sw .cr{font-size:11px}
table{border-collapse:collapse;width:100%;background:var(--card);border-radius:12px;overflow:hidden;border:1px solid var(--line);font-size:14px}
td{padding:8px 12px;border-top:1px solid var(--line)}tr:first-child td{border-top:0}
.pair{display:inline-block;padding:4px 10px;border-radius:6px;font-weight:600}
.ramp{display:flex;border-radius:12px;overflow:hidden;border:1px solid var(--line)}
.rs{flex:1;min-height:76px;display:flex;align-items:flex-end;padding:6px;font-size:10.5px;line-height:1.25}
.slog{list-style:none;padding:0;margin:0;display:grid;grid-template-columns:repeat(auto-fill,minmax(260px,1fr));gap:10px}
.slog li{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:12px 14px}
.slog li b{font-size:17px;font-weight:600}.slog li small{color:var(--muted)}
.slog li.rec{border-color:var(--indigo);box-shadow:0 0 0 1px var(--indigo)}
.desc{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:14px 16px;max-width:820px}
footer{max-width:1180px;margin:40px auto;padding:0 20px;color:var(--muted);font-size:13px}
@media (max-width:600px){.body{height:auto;flex-direction:column}aside{width:auto}main{padding:24px 0}.strip{gap:14px;padding:14px}}
</style></head>
<body>
<svg width="0" height="0" style="position:absolute" aria-hidden="true"><defs>%%SYMBOLS%%</defs></svg>
<header>
<div class="hl"><svg class="lh" style="width:260px" ><use href="#lock-h-light"/></svg></div>
<h1 style="margin-top:14px">Brand exploration: icon, logo, color, slogan</h1>
<p class="lede">Three icon concepts, each shown at 256 / 64 / 32 / 16 px (1024 behind the toggle) on light and dark, plus a small-size variant, flat and monochrome marks. Fold is the recommendation.</p>
<nav><a href="#c-fold">Fold</a><a href="#c-crest">Crest</a><a href="#c-horizon">Horizon</a><a href="#context">In context</a><a href="#logo">Logo</a><a href="#color">Color</a><a href="#slogan">Slogan</a></nav>
</header>
%%SECTIONS%%
<section id="context"><h2>In context</h2>
<h3>macOS Dock (64 px), light and dark wallpaper</h3>%%DOCK%%
<h3>Windows taskbar (flat glyph, 24 px)</h3>%%TASKBAR%%
<h3>Browser window: vertical tabs, light and dark</h3>
<div class="switch" role="group" aria-label="Concept shown in the mock windows">
<button data-c="fold" aria-pressed="true">Fold</button><button data-c="crest" aria-pressed="false">Crest</button><button data-c="horizon" aria-pressed="false">Horizon</button></div>
<div class="mocks">%%MOCKS%%</div>
</section>
<section id="logo"><h2>Logo</h2>
<p class="lede">Lowercase wordmark <b>veyra</b>, custom geometric letterforms drawn as outlines. Horizontal and stacked lockups with the Fold mark.</p>
%%LOCKUPS%%</section>
<section id="color"><h2>Color</h2>
<div class="sws">%%SWATCHES%%</div>
<h3>Contrast checks (WCAG 2.x)</h3><table>%%PAIRS%%</table>
<h3>THM-003 illustration: ramp generated from Indigo in OKLCH (same hue, lightness steps)</h3>
<div class="ramp">%%RAMP%%</div>
</section>
<section id="slogan"><h2>Slogan</h2><ul class="slog">%%SLOGANS%%</ul>
<h3>About-page descriptor</h3><p class="desc">%%DESCRIPTOR%%</p></section>
<footer>All artwork is inline SVG; this page makes no network requests. Generated by branding/source/build_brand.py.</footer>
<script>
const DATA = %%DATA%%;
document.querySelectorAll('canvas[data-src]').forEach(cv => {
  const px = +cv.dataset.px, img = new Image();
  cv.width = px; cv.height = px;
  img.onload = () => { const g = cv.getContext('2d'); g.clearRect(0,0,px,px); g.drawImage(img,0,0,px,px); };
  img.src = 'data:image/svg+xml;charset=utf-8,' + encodeURIComponent(DATA[cv.dataset.src]);
});
document.querySelectorAll('.switch button').forEach(b => b.addEventListener('click', () => {
  const c = b.dataset.c;
  document.querySelectorAll('.switch button').forEach(x => x.setAttribute('aria-pressed', x === b));
  document.querySelectorAll('use.swap16').forEach(u => u.setAttribute('href', '#' + c + '-16'));
  document.querySelectorAll('use.swapflat').forEach(u => u.setAttribute('href', '#' + c + '-' + u.dataset.t));
}));
</script>
</body></html>
"""


if __name__ == "__main__":
    build_svgs()
    build_preview()
    print("wrote", len(FILES), "files")
    for k in ("indigo", "iris", "slate", "fog"):
        print(k, PAL[k], "white %.2f paper %.2f ink %.2f" % (
            contrast(PAL[k], "#FFFFFF"), contrast(PAL[k], PAL["paper"]), contrast(PAL[k], PAL["ink"])))
    print("ramp", ramp(PAL["indigo"]))
    print("oklch indigo", to_oklch(PAL["indigo"]))
