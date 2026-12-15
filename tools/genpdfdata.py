#!/usr/bin/env python3
"""genpdfdata.py - range les polices de remplacement du Lecteur PDF (lib/fonts) dans le module,
compressées (zlib) : python3 tools/genpdfdata.py > mod_pdfdata.c"""
import os, zlib
D = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'lib', 'fonts')
NOMS = ['sans', 'sans-gras', 'serif', 'serif-gras', 'mono']   # ordre attendu par mod_pdffont.c
out = ['/* mod_pdfdata.c - produit par tools/genpdfdata.py (build.sh) : ne pas modifier */']
for k, n in enumerate(NOMS):
    z = zlib.compress(open(os.path.join(D, f'remplacement-{n}.ttf'), 'rb').read(), 9)
    out.append(f'static const unsigned char f{k}[{len(z)}] = {{')
    for i in range(0, len(z), 24):
        out.append('  ' + ','.join(str(b) for b in z[i:i + 24]) + ',')
    out.append('};')
out.append('const unsigned char *const pdf_subfont_z[] = {' + ', '.join(f'f{k}' for k in range(len(NOMS))) + '};')
out.append('const unsigned pdf_subfont_zlen[] = {' + ', '.join(f'sizeof f{k}' for k in range(len(NOMS))) + '};')
out.append(f'const int pdf_nsubfonts = {len(NOMS)};')
print('\n'.join(out))
