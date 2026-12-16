#!/usr/bin/env python3
"""gencatalog.py - écrit applications/catalogue.txt (catalogue en ligne) et vérifie les paquets.

    python3 tools/gencatalog.py [applications] [catalogue]

Le catalogue est lu par l'application « Applications » de FarfaOS (onglet Catalogue en ligne).
Il réunit deux sortes d'applications :

  - applications/<id>/ : applications intégrées, écrites en C dans les sources de FarfaOS.
    Leurs informations viennent de application.txt ; build.sh les compile et les range aussi
    dans le système.
  - catalogue/<id>.fapp : applications publiées en ligne seulement (C ou Lua, avec ou sans
    ressources). Ce dossier ne contient QUE des paquets .fapp : leurs informations (nom, version,
    auteur, catégorie, description, icône) sont lues dans l'en-tête du paquet. Elles ne sont pas
    rangées dans le système : FarfaOS les télécharge quand on clique sur Installer.

Publier ou mettre à jour une application du dossier catalogue/ : y déposer le paquet (nommé
<id>.fapp), lancer ce script (ou build.sh), envoyer sur GitHub. Voir CONTRIBUER.md.

Le script s'arrête avec un message d'erreur si un paquet est abîmé, mal nommé, en double, ou
si une valeur ne tient pas dans ce que FarfaOS sait lire.
"""
import os, re, struct, sys, zlib

ICI = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
# adresse des paquets du dossier catalogue/ (le catalogue lui-même est dans applications/)
BASE = os.environ.get('FARFA_CATALOGUE_URL', 'https://raw.githubusercontent.com/farfadet46/FARFAOS/main/catalogue/')
CATEGORIES = ('bureautique', 'multimedia', 'internet', 'jeux', 'systeme')
PKG_MAX = 32 << 20
CAT_MAX = 40          # entrées lues par FarfaOS (mod_apps.c, CAT_MAX)
FICHIER_MAX = 95      # longueur de « fichier » lue par FarfaOS (struct centry, file[96])
DESC_MAX = 199        # description lue par FarfaOS (struct centry, desc[200])

erreurs = []


def erreur(msg):
    erreurs.append(msg)


def api_systeme():
    m = re.search(r'#define\s+FARFA_API_VERSION\s+(\d+)', open(os.path.join(ICI, 'sdk', 'farfa.h'), encoding='utf-8').read())
    return int(m.group(1)) if m else 99


def manifeste(chemin):
    m = {}
    for ligne in open(chemin, encoding='utf-8'):
        ligne = ligne.strip()
        if ligne and not ligne.startswith('#') and '=' in ligne:
            k, v = ligne.split('=', 1)
            m[k.strip().lower()] = v.strip()
    return m


def texte(b):
    return b.split(b'\0', 1)[0].decode('utf-8', 'replace').strip()


def couper(s, octets):
    """coupe une chaîne UTF-8 à au plus « octets » octets, sans casser un caractère"""
    b = s.encode('utf-8')
    if len(b) <= octets:
        return s
    return b[:octets].decode('utf-8', 'ignore').rstrip()


def lire_paquet(chemin, api_max):
    """lit l'en-tête d'un .fapp et vérifie le paquet comme le fait FarfaOS ; None si refusé"""
    nom = os.path.basename(chemin)
    d = open(chemin, 'rb').read()
    if len(d) < 512 or d[:4] != b'FAPP':
        return erreur(f'catalogue/{nom} : ce fichier n\'est pas une application FarfaOS')
    fmt, hsize, api, vnum = struct.unpack_from('<HHII', d, 4)
    if fmt not in (1, 2) or hsize != 512:
        return erreur(f'catalogue/{nom} : format de paquet inconnu')
    if len(d) > PKG_MAX:
        return erreur(f'catalogue/{nom} : paquet trop gros (32 Mo au plus)')
    icon_off, icon_len, code_off, code_len, crc = struct.unpack_from('<5I', d, 480)
    if code_off < 512 or code_off + code_len > len(d) or icon_off + icon_len > len(d) or not code_len:
        return erreur(f'catalogue/{nom} : paquet incomplet ou abîmé')
    if zlib.crc32(d[512:]) & 0xffffffff != crc:
        return erreur(f'catalogue/{nom} : paquet abîmé (somme de contrôle incorrecte)')
    if api > api_max:
        return erreur(f'catalogue/{nom} : demande l\'API {api}, le système ne connaît que la {api_max}')
    a = {'id': texte(d[16:48]), 'nom': texte(d[48:96]), 'version': texte(d[96:112]),
         'auteur': texte(d[112:160]), 'categorie': texte(d[160:176]), 'description': texte(d[224:480]),
         'vnum': vnum, 'langage': 'Lua' if fmt == 2 else 'C', 'taille': len(d)}
    if not re.fullmatch(r'[a-z0-9][a-z0-9-]*', a['id']):
        return erreur(f'catalogue/{nom} : identifiant « {a["id"]} » incorrect (minuscules, chiffres et tirets)')
    if nom != a['id'] + '.fapp':
        return erreur(f'catalogue/{nom} : le fichier doit s\'appeler {a["id"]}.fapp (identifiant de l\'application)')
    if a['categorie'] not in CATEGORIES:
        return erreur(f'catalogue/{nom} : catégorie « {a["categorie"]} » inconnue ({", ".join(CATEGORIES)})')
    if not vnum or not a['version']:
        return erreur(f'catalogue/{nom} : version manquante')
    a['fichier'] = BASE + nom
    if len(a['fichier'].encode()) > FICHIER_MAX:
        return erreur(f'catalogue/{nom} : identifiant trop long pour le catalogue '
                      f'({FICHIER_MAX - len(BASE) - 5} caractères au plus)')
    return a


def main():
    racine = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ICI, 'applications')
    dossier_cat = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(os.path.abspath(racine)), 'catalogue')
    api_max = api_systeme()
    apps = []
    # 1. applications intégrées (sources dans applications/<id>/)
    for d in sorted(os.listdir(racine)):
        p = os.path.join(racine, d, 'application.txt')
        if not os.path.isfile(p):
            continue
        m = manifeste(p)
        apps.append({'id': m['id'], 'nom': m['nom'], 'version': m['version'], 'auteur': m.get('auteur', ''),
                     'categorie': m.get('categorie', ''), 'description': m.get('description', ''),
                     'fichier': m['id'] + '.fapp', 'integree': True})
    integrees = {a['id'] for a in apps}
    # 2. applications en ligne seulement (paquets dans catalogue/)
    if os.path.isdir(dossier_cat):
        for f in sorted(os.listdir(dossier_cat)):
            p = os.path.join(dossier_cat, f)
            if f.startswith('.') or f.lower() in ('lisezmoi.md', 'readme.md'):
                continue
            if not f.endswith('.fapp') or not os.path.isfile(p):
                erreur(f'catalogue/{f} : ce dossier ne doit contenir que des paquets .fapp')
                continue
            a = lire_paquet(p, api_max)
            if not a:
                continue
            if a['id'] in integrees:
                erreur(f'catalogue/{f} : « {a["id"]} » est déjà une application intégrée (applications/{a["id"]}/)')
                continue
            a['integree'] = False
            apps.append(a)
    if len(apps) > CAT_MAX:
        erreur(f'{len(apps)} applications : FarfaOS n\'en lit que {CAT_MAX} dans un catalogue')
    if erreurs:
        sys.exit('gencatalog : catalogue refusé\n  ' + '\n  '.join(erreurs))

    out = ['# Catalogue des applications FarfaOS (produit par tools/gencatalog.py : ne pas modifier à la main)',
           '# applications intégrées : applications/<id>/ ; applications en ligne : catalogue/<id>.fapp',
           '# [identifiant], puis nom, version, auteur, categorie, description et fichier (relatif à ce catalogue, ou adresse)', '']
    for a in apps:
        desc = couper(a['description'], DESC_MAX)
        out += [f'[{a["id"]}]', f'nom = {a["nom"]}', f'version = {a["version"]}', f'auteur = {a["auteur"]}',
                f'categorie = {a["categorie"]}', f'description = {desc}', f'fichier = {a["fichier"]}', '']
    open(os.path.join(racine, 'catalogue.txt'), 'w', encoding='utf-8').write('\n'.join(out))
    n = sum(1 for a in apps if not a['integree'])
    print(f'catalogue : {len(apps) - n} applications intégrées, {n} en ligne')


main()
