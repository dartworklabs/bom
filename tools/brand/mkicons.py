# mkicons.py OUTDIR : the Bom flower (F1) as SVGs — Bom.svg (macOS squircle tile), Bom-tile.svg
# (full-bleed Windows tile), Bom-wiz.svg (638x1240 installer side image), Bom-symbolic.svg (one colour)
import math, sys, os
out = sys.argv[1]


def squircle(cx=512, cy=512, half=412, n=5.0, steps=720):
    pts = []
    for i in range(steps):
        t = 2*math.pi*i/steps
        c, s = math.cos(t), math.sin(t)
        pts.append(f"{cx + half*math.copysign(abs(c)**(2/n), c):.1f} {cy + half*math.copysign(abs(s)**(2/n), s):.1f}")
    return "M" + "L".join(pts) + "Z"


SQ = squircle()
TILE, EDGE = "#F5DCD3", "#E8C6BB"


def flower(petal="#EC6E5A", centre="#2F4A3A", hole=False):
    g = ''.join(f'<circle cx="{512+150*math.cos(t):.1f}" cy="{528+150*math.sin(t):.1f}" r="112" fill="{petal}"/>'
                for t in [-math.pi/2 + k*2*math.pi/5 for k in range(5)])
    if hole:   # symbolic: cut the centre out instead of painting it
        return f'<mask id="m"><rect width="1024" height="1024" fill="#fff"/><circle cx="512" cy="528" r="74" fill="#000"/></mask><g mask="url(#m)">{g}</g>'
    return g + f'<circle cx="512" cy="528" r="74" fill="{centre}"/>'


def svg(w, h, body): return f'<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="{h}" viewBox="0 0 {w} {h}">{body}</svg>\n'


os.makedirs(out, exist_ok=True)
files = {
    "Bom.svg": svg(1024, 1024, f'<path d="{SQ}" fill="{TILE}" stroke="{EDGE}" stroke-width="6"/>' + flower()),
    "Bom-tile.svg": svg(1024, 1024, f'<rect width="1024" height="1024" fill="{TILE}"/><g transform="translate(512 512) scale(1.15) translate(-512 -512)">{flower()}</g>'),
    "Bom-wiz.svg": svg(638, 1240, f'<rect width="638" height="1240" fill="{TILE}"/><g transform="translate(319 620) scale(0.8) translate(-512 -512)">{flower()}</g>'),
    "Bom-symbolic.svg": svg(1024, 1024, f'<g transform="translate(512 512) scale(1.4) translate(-512 -512)">{flower(petal="#bebebe", hole=True)}</g>'),
}
for f, s in files.items():
    open(os.path.join(out, f), "w").write(s)
