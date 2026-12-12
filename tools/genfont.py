#!/usr/bin/env python3
"""Génère fonts.c : polices lissées (niveaux de gris) pour FarfaOS.
Inter (SIL Open Font License) pour l'interface, DejaVu Sans Mono pour le Terminal.
Caractères 32 à 255 (Latin-1), sauf pour la grande police (chiffres et symboles)."""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import lzpack
from PIL import Image, ImageDraw, ImageFont

INTER = '/usr/share/fonts/opentype/inter/'
DEJAVU = '/usr/share/fonts/truetype/dejavu/'
FULL = [c for c in range(32, 256) if not (127 <= c < 160)] + [0x80]   # 0x80 : € (Windows-1252)
DIGITS = [ord(c) for c in " 0123456789,.-+=:%/()eE×÷"] + [0xD7, 0xF7]

FONTS = [
    # nom C, fichier, taille en pixels, caractères
    # (graisse Medium et courbe de contraste : texte plus lisible sur les écrans ordinaires)
    ('font_ui', INTER + 'Inter-Medium.otf', 14, FULL),
    ('font_uib', INTER + 'Inter-SemiBold.otf', 14, FULL),
    ('font_sm', INTER + 'Inter-Medium.otf', 12, FULL),
    ('font_title', INTER + 'Inter-SemiBold.otf', 20, FULL),
    ('font_big', INTER + 'Inter-Medium.otf', 20, FULL),
    ('font_huge', INTER + 'InterDisplay-Regular.otf', 38, sorted(set(DIGITS))),
    ('font_mono', DEJAVU + 'DejaVuSansMono.ttf', 14, FULL),
]
GAMMA = 0.85                    # < 1 : renforce les pixels à demi couverts
LUT = bytes(min(255, int(round(255 * (a / 255) ** GAMMA))) for a in range(256))


def build(name, path, size, chars, out, blob):
    f = ImageFont.truetype(path, size)
    asc, desc = f.getmetrics()
    data = bytearray()
    glyphs = {}
    for c in chars:
        ch = '\u20ac' if c == 0x80 else chr(c)
        adv = int(round(f.getlength(ch)))
        bbox = f.getbbox(ch, anchor='ls')
        x0, y0, x1, y1 = bbox
        w, h = max(0, x1 - x0), max(0, y1 - y0)
        off = len(data)
        if w and h:
            im = Image.new('L', (w, h), 0)
            ImageDraw.Draw(im).text((-x0, -y0), ch, font=f, fill=255, anchor='ls')
            data += im.tobytes().translate(LUT)
        glyphs[c] = (w, h, x0, y0, adv, off)
    out.append(f'static const struct glyph {name}_g[256] = {{')
    for c in range(256):
        if c in glyphs:
            w, h, x0, y0, adv, off = glyphs[c]
            out.append(f'  {{{w},{h},{x0},{y0},{adv},{off}}}, /* {c} */')
        else:
            out.append('  {0,0,0,0,0,0},')
    out.append('};')
    out.append(f'struct font {name} = {{ {asc}, {desc}, {asc + desc}, {name}_g, 0 }};')
    base = len(blob)
    blob += data
    return base


def main():
    out = ['/* fonts.c - généré par tools/genfont.py : ne pas modifier */',
           '#include "gfx.h"']
    blob = bytearray()
    bases = []
    for spec in FONTS:
        bases.append((spec[0], build(*spec, out, blob)))
    packed = lzpack.compress(blob)
    assert lzpack.decompress(packed, len(blob)) == bytes(blob)
    out += lzpack.c_array('font_blob', packed)
    out.append('void fonts_init(void) {')
    out.append(f'    u8 *p = kalloc({len(blob)});')
    out.append(f'    unpack(font_blob, p, {len(blob)});')
    for name, b in bases:
        out.append(f'    {name}.px = p + {b};')
    out.append('}')
    open(sys.argv[1] if len(sys.argv) > 1 else 'fonts.c', 'w').write('\n'.join(out) + '\n')
    print('fonts.c :', len(blob), 'octets de pixels, compresses en', len(packed))


main()
