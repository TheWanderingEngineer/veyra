"""Export PNGs from the brand SVGs using an installed Chrome/Edge in headless mode.

Run:  py export_png.py            (all)
      py export_png.py fold-16    (only outputs whose name contains a filter)
Writes to ../png/. No extra Python packages needed.
"""
import os
import re
import subprocess
import sys
import tempfile

BR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(BR, "png")
CANDIDATES = [r"C:\Program Files\Google\Chrome\Application\chrome.exe",
              r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
              "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"]
CHROME = next((c for c in CANDIDATES if os.path.exists(c)), None)


def file_url(path):
    return "file:///" + path.replace("\\", "/").lstrip("/").replace(" ", "%20")


def jobs():
    out = []
    for c in ("fold", "crest", "horizon"):
        for s in (16, 32, 64, 256, 1024):
            out.append((f"icon-{c}.svg", s, s, f"icon-{c}-{s}.png"))
        for s in (16, 32):
            out.append((f"icon-{c}-16.svg", s, s, f"icon-{c}-small-{s}.png"))
        for s in (32, 256):
            out.append((f"icon-{c}-flat.svg", s, s, f"icon-{c}-flat-{s}.png"))
    for name in ("logo-horizontal-on-light", "logo-horizontal-on-dark", "logo-stacked-on-light",
                 "logo-stacked-on-dark", "logo-wordmark-on-light", "logo-wordmark-on-dark"):
        txt = open(os.path.join(BR, name + ".svg"), encoding="utf-8").read()
        vb = [float(v) for v in re.search(r'viewBox="([^"]+)"', txt).group(1).split()]
        w = 600 if "stacked" in name else 1200
        out.append((name + ".svg", w, round(w * vb[3] / vb[2]), name + ".png"))
    return out


def main():
    if not CHROME:
        sys.exit("No Chrome/Edge found")
    os.makedirs(OUT, exist_ok=True)
    only = sys.argv[1:]
    tmp = tempfile.mkdtemp(prefix="veyra-png-")
    wrap = os.path.join(tmp, "wrap.html")
    for src, w, h, dst in jobs():
        if only and not any(o in dst for o in only):
            continue
        # An <img> wrapper pins the artwork to the top-left; headless Chrome
        # enforces a minimum window width, which would off-centre a bare SVG.
        with open(wrap, "w", encoding="utf-8") as fh:
            fh.write('<!doctype html><html><body style="margin:0;background:transparent">'
                     f'<img src="{file_url(os.path.join(BR, src))}" width="{w}" height="{h}" '
                     'style="display:block"></body></html>')
        subprocess.run([CHROME, "--headless=new", "--disable-gpu", "--hide-scrollbars",
                        "--default-background-color=00000000", f"--window-size={w},{h}",
                        f"--screenshot={os.path.join(OUT, dst)}", file_url(wrap)],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
        print(dst)


if __name__ == "__main__":
    main()
