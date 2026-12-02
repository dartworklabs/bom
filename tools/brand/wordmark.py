# wordmark.py FONT OUTDIR : "bom" in Comfortaa as vector paths, for each weight x tracking
# Run with the venv python and -I; the font file is downloaded data, only parsed here.
import sys, os
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont
from fontTools.pens.svgPathPen import SVGPathPen
from fontTools.pens.boundsPen import BoundsPen

font_path, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)
WEIGHTS = [300, 400, 500, 600, 700]
TRACK = [-0.06, -0.03, 0.0, 0.04, 0.09]     # em
INK = os.environ.get("INK", "#241F1E")


def word(weight, track, text="bom"):
    f = instantiateVariableFont(TTFont(font_path), {"wght": weight}, inplace=False)
    upm = f["head"].unitsPerEm
    gs = f.getGlyphSet()
    cmap = f.getBestCmap()
    x = 0.0
    parts = []
    xmin = ymin = 1e9
    xmax = ymax = -1e9
    for i, ch in enumerate(text):
        g = cmap[ord(ch)]
        pen = SVGPathPen(gs)
        gs[g].draw(pen)
        bp = BoundsPen(gs)
        gs[g].draw(bp)
        if bp.bounds:
            b = bp.bounds
            xmin, ymin = min(xmin, x + b[0]), min(ymin, b[1])
            xmax, ymax = max(xmax, x + b[2]), max(ymax, b[3])
        parts.append(f'<path transform="translate({x:.1f} 0)" d="{pen.getCommands()}"/>')
        x += gs[g].width + (track * upm if i < len(text) - 1 else 0)
    pad = 0.02 * upm
    w, h = xmax - xmin + 2 * pad, ymax - ymin + 2 * pad
    # font units are y-up; flip into SVG space and fit the ink bounds
    body = f'<g fill="{INK}" transform="translate({-xmin + pad:.1f} {ymax + pad:.1f}) scale(1 -1)">{"".join(parts)}</g>'
    return f'<svg xmlns="http://www.w3.org/2000/svg" width="{w/10:.1f}" height="{h/10:.1f}" viewBox="0 0 {w:.1f} {h:.1f}">{body}</svg>\n', w / h


aspects = {}
for wt in WEIGHTS:
    for tr in TRACK:
        svg, aspect = word(wt, tr)
        name = f"bom-w{wt}-t{int(round(tr*100)):+d}"
        open(f"{out}/{name}.svg", "w").write(svg)
        aspects[name] = aspect
print("\n".join(f"{k} {v:.3f}" for k, v in aspects.items()))
