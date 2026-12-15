#!/usr/bin/env python3
"""subsetfonts.py - fabrique lib/fonts/*.ttf (polices de remplacement du Lecteur PDF) à partir des
polices Liberation 2 (SIL OFL 1.1) : caractères latins, ponctuation, grec, quelques symboles.
À lancer seulement pour changer de polices (les fichiers produits sont dans le dépôt) ;
il faut fontTools (pip install fonttools) et les polices Liberation 2."""
import subprocess, sys, os
SRC = sys.argv[1] if len(sys.argv) > 1 else '/usr/share/fonts/truetype/liberation'
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'lib', 'fonts')
U = ('U+0020-007E,U+00A0-017F,U+0192,U+0218-021B,U+02C6-02C7,U+02D8-02DD,U+0391-03A9,U+03B1-03C9,U+2010-2015,U+2018-201E,'
     'U+2020-2022,U+2026,U+2030,U+2032-2033,U+2039-203A,U+2044,U+20AC,U+2122,U+2190-2195,U+2202,U+2206,U+220F,U+2211-2212,'
     'U+2215,U+2219-221A,U+221E,U+222B,U+2248,U+2260,U+2264-2265,U+25A0-25A1,U+25AA-25AB,U+25CF,U+25E6,U+FB01-FB02')
# La licence (OFL) réserve le nom « Liberation » à la police d'origine : les sous-ensembles ne gardent
# que le copyright et la licence dans leur table « name », et portent un autre nom de fichier.
NOMS = {'Sans-Regular': 'sans', 'Sans-Bold': 'sans-gras', 'Serif-Regular': 'serif', 'Serif-Bold': 'serif-gras', 'Mono-Regular': 'mono'}
for f, nom in NOMS.items():
    subprocess.run(['pyftsubset', f'{SRC}/Liberation{f}.ttf', f'--unicodes={U}', '--no-hinting', '--desubroutinize',
                    '--drop-tables+=GPOS,GSUB,GDEF,kern,FFTM,DSIG', '--name-IDs=0,13,14',
                    f'--output-file={OUT}/remplacement-{nom}.ttf'], check=True)
