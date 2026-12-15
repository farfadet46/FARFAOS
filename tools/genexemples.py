#!/usr/bin/env python3
"""genexemples.py - range les fichiers d'exemple dans un seul fichier pour la partition EFI
(samples.c les copie dans les dossiers personnels au premier démarrage) :
    python3 tools/genexemples.py obj/EXEMPLES.BIN
Contenu : exemples/ (chemins = dossiers de FarfaOS), le tutoriel PDF et les programmes Lua du SDK.
Format : « FXEX », nombre de fichiers, puis (longueur du chemin sur 2 octets, chemin Latin-1,
taille sur 4 octets, données)."""
import os, sys, struct
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
files = []
ex = os.path.join(ROOT, 'exemples')
for d, _, fs in os.walk(ex):
    for f in fs:
        p = os.path.join(d, f)
        files.append((os.path.relpath(p, ex).replace(os.sep, '/'), p))
files.append(('Documents/Exemples/Créer une application.pdf', os.path.join(ROOT, 'docs', 'Creer-une-application-FarfaOS.pdf')))
lua = os.path.join(ROOT, 'sdk', 'exemples-lua')
for f in os.listdir(lua):
    if f.endswith('.lua'):
        files.append(('Documents/Exemples/Programmes Lua/' + f.split('-', 1)[-1], os.path.join(lua, f)))
files.sort()
out = [b'FXEX', struct.pack('<I', len(files))]
for name, p in files:
    n = name.encode('latin-1')
    for part in n.split(b'/'):
        assert 0 < len(part) <= 39, name
    data = open(p, 'rb').read()
    out += [struct.pack('<H', len(n)), n, struct.pack('<I', len(data)), data]
blob = b''.join(out)
open(sys.argv[1], 'wb').write(blob)
print('exemples : %d fichiers, %d Ko' % (len(files), len(blob) // 1024))
