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
# projets avec ressources (sdk/exemples-ressources/<projet>/) : le programme, son dossier de
# ressources, et le paquet .fapp déjà fabriqué (prêt à installer d'un double-clic)
import subprocess, tempfile
proj = os.path.join(ROOT, 'sdk', 'exemples-ressources')
titres = {'attrape-etoiles': 'Attrape les étoiles'}
for pr in sorted(os.listdir(proj)) if os.path.isdir(proj) else []:
    base = os.path.join(proj, pr)
    titre = titres.get(pr, pr)
    for d, dirs, fs in os.walk(base):
        dirs.sort()
        for f in sorted(fs):
            p = os.path.join(d, f)
            files.append(('Documents/Exemples/%s/%s' % (titre, os.path.relpath(p, base).replace(os.sep, '/')), p))
    lua_f = [f for f in os.listdir(base) if f.endswith('.lua')][0]
    tmp = os.path.join(tempfile.mkdtemp(), pr + '.fapp')
    subprocess.run([sys.executable, os.path.join(ROOT, 'sdk', 'farfapack.py'), os.path.join(base, lua_f), tmp], check=True, stdout=subprocess.DEVNULL)
    files.append(('Documents/Exemples/%s.fapp' % titre, tmp))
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
