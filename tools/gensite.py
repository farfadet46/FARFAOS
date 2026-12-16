#!/usr/bin/env python3
"""gensite.py - fabrique la page web du projet (GitHub Pages) dans un dossier.

    python3 tools/gensite.py sortie/ [dossier_des_paquets]

Prend site/ (index.html, style.css, captures/), y met la version (version.h), le catalogue
d'applications (applications/catalogue.txt, avec les icônes tirées des paquets .fapp de
applications/ et catalogue/), le tutoriel
PDF et les téléchargements : l'image et le SDK fabriqués par tools/paquet.sh (dossier_des_paquets),
et les paquets des applications. Utilisé par .github/workflows/farfaos.yml.
"""
import datetime, html, os, re, shutil, struct, sys

ICI = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
if len(sys.argv) < 2:
    sys.exit(__doc__)
SORTIE = sys.argv[1]
PAQUETS = sys.argv[2] if len(sys.argv) > 2 else None

ver = open(os.path.join(ICI, 'version.h'), encoding='utf-8').read()
version = 'v%s.%s' % (re.search(r'OS_SUB "(\d+)"', ver).group(1), re.search(r'OS_BUILD "(\d+)"', ver).group(1))

if os.path.isdir(SORTIE):
    shutil.rmtree(SORTIE)
shutil.copytree(os.path.join(ICI, 'site'), SORTIE)
tele = os.path.join(SORTIE, 'telechargements')
icones = os.path.join(SORTIE, 'icones')
os.makedirs(tele); os.makedirs(icones)
shutil.copy(os.path.join(ICI, 'docs', 'Creer-une-application-FarfaOS.pdf'), tele)

# image et SDK (tools/paquet.sh)
image_zip, image_taille = 'FarfaOS2-%s-image.zip' % version, '?'
if PAQUETS:
    for f in os.listdir(PAQUETS):
        if f.endswith('.zip'):
            shutil.copy(os.path.join(PAQUETS, f), tele)
    p = os.path.join(tele, image_zip)
    if os.path.isfile(p):
        image_taille = '%.1f Mo' % (os.path.getsize(p) / 1e6)
        shutil.move(p, os.path.join(tele, 'FarfaOS2-image.zip'))     # adresse fixe : toujours la dernière

# catalogue
CATS = {'bureautique': 'Bureautique', 'multimedia': 'Multimédia', 'internet': 'Internet', 'jeux': 'Jeux', 'systeme': 'Système'}
apps, cur = [], None
for ligne in open(os.path.join(ICI, 'applications', 'catalogue.txt'), encoding='utf-8'):
    ligne = ligne.strip()
    if ligne.startswith('['):
        cur = {'id': ligne[1:-1]}; apps.append(cur)
    elif cur is not None and '=' in ligne and not ligne.startswith('#'):
        k, v = ligne.split('=', 1); cur[k.strip()] = v.strip()
cartes = []
for a in apps:
    fichier = os.path.basename(a.get('fichier', ''))
    # applications intégrées : applications/<id>.fapp ; applications en ligne : catalogue/<id>.fapp
    fapp = os.path.join(ICI, 'catalogue' if '://' in a.get('fichier', '') else 'applications', fichier)
    icone = ''
    if os.path.isfile(fapp):
        shutil.copy(fapp, tele)
        d = open(fapp, 'rb').read()
        off, ln = struct.unpack_from('<II', d, 480)
        if ln and d[off:off + 8] == b'\x89PNG\r\n\x1a\n':
            open(os.path.join(icones, a['id'] + '.png'), 'wb').write(d[off:off + ln])
            icone = '<img src="icones/%s.png" alt="">' % html.escape(a['id'])
    cartes.append('    <div class="appli">%s<div><h3>%s</h3><div class="meta">%s · version %s</div><p>%s</p>'
                  '<a href="telechargements/%s">Télécharger le paquet</a></div></div>'
                  % (icone, html.escape(a.get('nom', a['id'])),
                     CATS.get(a.get('categorie', ''), a.get('categorie', '')) + (' · par ' + html.escape(a['auteur']) if a.get('auteur') else ''),
                     html.escape(a.get('version', '')), html.escape(a.get('description', '')), html.escape(fichier)))

page = open(os.path.join(SORTIE, 'index.html'), encoding='utf-8').read()
quand = datetime.datetime.fromtimestamp(int(os.environ.get('SOURCE_DATE_EPOCH', datetime.datetime.now().timestamp())))
page = (page.replace('{{VERSION}}', version).replace('{{CATALOGUE}}', '\n'.join(cartes))
        .replace('{{IMAGE_ZIP}}', 'FarfaOS2-image.zip' if image_taille != '?' else image_zip)
        .replace('{{IMAGE_TAILLE}}', image_taille).replace('{{DATE}}', 'dernière construction le ' + quand.strftime('%d/%m/%Y')))
open(os.path.join(SORTIE, 'index.html'), 'w', encoding='utf-8').write(page)
open(os.path.join(SORTIE, '.nojekyll'), 'w').close()
print('site prêt dans %s (%s, %d applications, image %s)' % (SORTIE, version, len(apps), image_taille))
