#!/usr/bin/env python3
"""Render a pt/* subproject wordmark from the shared prefix and font outlines."""

import argparse
import base64
import math
from pathlib import Path
import re

from fontTools.pens.boundsPen import BoundsPen
from fontTools.pens.svgPathPen import SVGPathPen
from fontTools.ttLib import TTFont


PREFIX = Path(__file__).with_name('pt-prefix.png')
HEIGHT = 336
BASELINE = 331
CAP_HEIGHT = 232
SUFFIX_X = 394
TRACKING_EM = -0.045
STROKE = 8


def glyph_bounds(glyph_set, name):
    pen = BoundsPen(glyph_set)
    glyph_set[name].draw(pen)
    return pen.bounds


def render(suffix, font_file):
    with TTFont(font_file) as font:
        glyphs = font.getGlyphSet()
        names = font.getBestCmap()
        units = font['head'].unitsPerEm
        cap_top = glyph_bounds(glyphs, names[ord('T')])[3]
        scale = CAP_HEIGHT / cap_top
        x = SUFFIX_X
        right = x
        bottom = BASELINE
        paths = []
        for char in suffix:
            name = names[ord(char)]
            pen = SVGPathPen(glyphs)
            glyphs[name].draw(pen)
            _, y_min, x_max, _ = glyph_bounds(glyphs, name)
            paths.append(
                f'    <path transform="translate({x:.3f} {BASELINE}) scale({scale:.6f} {-scale:.6f})" '
                f'd="{pen.getCommands()}"/>'
            )
            right = max(right, x + x_max * scale)
            bottom = max(bottom, BASELINE - y_min * scale)
            x += (glyphs[name].width + TRACKING_EM * units) * scale

    width = math.ceil(right + STROKE / 2 + 2)
    height = max(HEIGHT, math.ceil(bottom + STROKE / 2 + 2))
    prefix = base64.b64encode(PREFIX.read_bytes()).decode('ascii')
    outlines = '\n'.join(paths)
    return f'''<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}">
  <title>pt/{suffix}</title>
  <image width="404" height="{HEIGHT}" href="data:image/png;base64,{prefix}"/>
  <g fill="#000" stroke="#000" stroke-width="{STROKE / scale:.3f}" stroke-linejoin="round">
{outlines}
  </g>
</svg>
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('suffix', help='Case-sensitive project name after pt/')
    parser.add_argument('output', type=Path, help='Destination SVG file')
    parser.add_argument('--font', type=Path, required=True, help='Open Sans ExtraBold TTF file')
    args = parser.parse_args()
    if not re.fullmatch(r'[A-Za-z][A-Za-z0-9]*', args.suffix):
        parser.error('suffix must start with a letter and contain only ASCII letters and digits')
    args.output.write_text(render(args.suffix, args.font), encoding='utf-8')


if __name__ == '__main__':
    main()
