#!/usr/bin/env python3
"""gencatalog.py - écrit applications/catalogue.txt (catalogue en ligne) d'après les manifestes.
Le catalogue est lu par l'application « Applications » de FarfaOS : publier une nouvelle version
d'une application = changer sa version dans application.txt, reconstruire, pousser sur GitHub."""
import os, sys

def manifeste(chemin):
    m = {}
    for ligne in open(chemin, encoding='utf-8'):
        ligne = ligne.strip()
        if ligne and not ligne.startswith('#') and '=' in ligne:
            k, v = ligne.split('=', 1)
            m[k.strip().lower()] = v.strip()
    return m

racine = sys.argv[1] if len(sys.argv) > 1 else 'applications'
out = ['# Catalogue des applications FarfaOS (produit par tools/gencatalog.py)',
       '# [identifiant], puis nom, version, categorie, description et fichier (relatif à ce catalogue)', '']
for d in sorted(os.listdir(racine)):
    p = os.path.join(racine, d, 'application.txt')
    if not os.path.isfile(p):
        continue
    m = manifeste(p)
    out += [f'[{m["id"]}]', f'nom = {m["nom"]}', f'version = {m["version"]}', f'categorie = {m.get("categorie", "")}',
            f'description = {m.get("description", "")}', f'fichier = {m["id"]}.fapp', '']
open(os.path.join(racine, 'catalogue.txt'), 'w', encoding='utf-8').write('\n'.join(out))
