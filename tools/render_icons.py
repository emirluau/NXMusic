#!/usr/bin/env python3
"""Render Lucide (ISC) icons and the NXMusic SVG logos to white PNGs for romfs.

    python3 tools/render_icons.py <path-to-lucide-static/icons>

Needs rsvg-convert. The app tints the white pixels at draw time.
"""
import os, re, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "app", "romfs", "icons")
ASSETS = os.path.join(ROOT, "app", "romfs", "assets")
SIZE = 96

ICONS = """house search library settings play pause skip-back skip-forward shuffle repeat repeat-1 heart plus
download folder music list-music mic-vocal volume-2 volume-x maximize-2 minimize-2 chevron-left chevron-right
battery-full wifi user check globe palette qr-code cookie upload smartphone x ellipsis radio disc-3 sun moon
trash-2 refresh-cw languages circle-user hard-drive list-plus list-ordered log-out sliders-horizontal pencil circle-alert""".split()
FILLED = {"play", "pause", "skip-back", "skip-forward", "heart"}   # also rendered as <name>-fill

def render(svg: str, out: str, w: int, h: int):
    with tempfile.NamedTemporaryFile("w", suffix=".svg", delete=False) as f:
        f.write(svg)
    try:
        subprocess.run(["rsvg-convert", "-w", str(w), "-h", str(h), "-o", out, f.name], check=True)
    finally:
        os.unlink(f.name)

def main():
    src = sys.argv[1]
    os.makedirs(OUT, exist_ok=True)
    for n in ICONS:
        svg = open(os.path.join(src, n + ".svg")).read().replace("currentColor", "#ffffff")
        render(svg, os.path.join(OUT, n + ".png"), SIZE, SIZE)
        if n in FILLED:
            render(svg.replace('fill="none"', 'fill="#ffffff"', 1), os.path.join(OUT, n + "-fill.png"), SIZE, SIZE)
    a = os.path.join(ROOT, "assets")
    for name, out, w in (("spotifysvg.svg", "spotify.png", 160), ("ytlogosvg.svg", "youtube.png", 220),
                         ("hello.svg", "hello.png", 220), ("nxmusic_wordmark.svg", "wordmark.png", 890)):
        svg = open(os.path.join(a, name)).read()
        m = re.search(r'viewBox="0 0 ([\d.]+) ([\d.]+)"', svg)
        h = round(w * float(m.group(2)) / float(m.group(1)))
        render(svg, os.path.join(ASSETS, out), w, h)
    # Icon-only mask: the left 282 units of the wordmark.
    svg = open(os.path.join(a, "nxmusic_wordmark.svg")).read()
    svg = svg.replace('width="890"', 'width="282"').replace('viewBox="0 0 890 309"', 'viewBox="0 0 282 309"')
    render(svg, os.path.join(ASSETS, "logo_mask.png"), 282, 309)
    print("rendered", len(ICONS) + len(FILLED), "icons")

main()
