#!/usr/bin/env python3
"""farfapack.py - fabrique un paquet d'application FarfaOS (.fapp).

    python3 farfapack.py application.txt programme.elf sortie.fapp     (application en C)
    python3 farfapack.py programme.lua [sortie.fapp]                   (application en Lua)
    python3 farfapack.py application.txt programme.lua sortie.fapp

Un programme Lua porte son manifeste dans ses premières lignes, comme dans l'Atelier Lua :
    -- @nom: Mon application
    -- @id: monappli
    -- @version: 1.0
    -- @icone: icone.png      (facultatif ; sinon l'icône Lua par défaut)
    -- @ressources: dossier   (facultatif : fichiers rangés dans le paquet)

application.txt contient des lignes « cle = valeur » :
    id          = monappli          (minuscules, chiffres et tirets ; identifie l'application)
    nom         = Mon application   (nom affiché)
    version     = 1.0.0             (trois nombres : majeure.mineure.correctif)
    auteur      = Votre nom
    categorie   = bureautique       (bureautique, multimedia, internet, jeux ou systeme)
    description = Une phrase qui dit à quoi elle sert.
    icone       = icone.png         (facultatif : image PNG, carrée de préférence, 32x32 ou plus)
    extensions  = txt,md            (facultatif : fichiers que l'application sait ouvrir)
    api         = 3                 (facultatif : version de l'API demandée ; 3 kit jeux, 4 JSON)
    ressources  = ressources        (facultatif : dossier dont les fichiers sont rangés dans le paquet ;
                                     l'application les lit avec farfa->ressource("images/heros.png", &n))

Format du paquet : en-tête de 512 octets, puis l'icône (PNG) et le programme (ELF 32 bits
« position-independent », relogé par FarfaOS au chargement), puis les ressources éventuelles :
    "FRS1", nombre n, n entrées { début du nom, début des données, taille } (u32, depuis le
    début du bloc), noms UTF-8 terminés par 0, données alignées sur 4 octets.
Un paquet qui a des ressources demande l'API 2 (FarfaOS v02.039 ou plus récent) ; un programme Lua
qui emploie le kit jeux (clavier, sons, sprites, grand texte...) demande l'API 3 (v02.040).
"""
import os, struct, sys, zlib

API_VERSION = 1
PKG_MAX = 32 << 20
KIT_JEUX = [w.encode() for w in ('clavier.', 'son.charger', 'son.depuis_donnees', 'son.musique', 'son.arreter',
                                 'son.volume', 'son.en_cours', 'dessin.sprite', 'grand_texte', ':dessiner(')]
RES_MAX = 4096
CATEGORIES = ('bureautique', 'multimedia', 'internet', 'jeux', 'systeme')


def erreur(msg):
    sys.exit('farfapack : ' + msg)


def lire_manifeste(chemin):
    m = {}
    with open(chemin, encoding='utf-8') as f:
        for n, ligne in enumerate(f, 1):
            ligne = ligne.strip()
            if not ligne or ligne.startswith('#'):
                continue
            if '=' not in ligne:
                erreur(f'{chemin}:{n} : il manque « = »')
            k, v = ligne.split('=', 1)
            m[k.strip().lower()] = v.strip()
    for k in ('id', 'nom', 'version'):
        if not m.get(k):
            erreur(f'{chemin} : « {k} » est obligatoire')
    return m


def champ(texte, taille, nom):
    b = texte.encode('utf-8')
    if len(b) >= taille:
        erreur(f'« {nom} » est trop long ({len(b)} octets, {taille - 1} au plus)')
    return b.ljust(taille, b'\0')


def verifier_elf(code):
    """ELF 32 bits x86, position-independent, seulement des relocations R_386_RELATIVE."""
    if code[:4] != b'\x7fELF' or code[4] != 1 or code[5] != 1:
        erreur('le programme n\'est pas un ELF 32 bits')
    e_type, e_machine = struct.unpack_from('<HH', code, 16)
    if e_type != 3 or e_machine != 3:
        erreur('le programme doit être un ELF x86 « position-independent » (ld -pie)')
    phoff, = struct.unpack_from('<I', code, 28)
    phentsize, phnum = struct.unpack_from('<HH', code, 42)
    dyn = None
    for i in range(phnum):
        p_type, p_off, p_vaddr, _, p_filesz, _, _, _ = struct.unpack_from('<8I', code, phoff + i * phentsize)
        if p_type == 3:
            erreur('le programme demande un chargeur dynamique (lier avec --no-dynamic-linker)')
        if p_type == 2:
            dyn = (p_off, p_filesz)
    if dyn:
        rel = relsz = 0
        for j in range(0, dyn[1], 8):
            tag, val = struct.unpack_from('<iI', code, dyn[0] + j)
            if tag == 0:
                break
            if tag == 17: rel = val
            if tag == 18: relsz = val
            if tag == 7:
                erreur('relocations RELA non prises en charge')
            if tag == 23:
                erreur('le programme appelle des fonctions extérieures (PLT) : tout doit passer par farfa->...')
        # l'adresse DT_REL est virtuelle : retrouver le décalage dans le fichier
        for i in range(phnum):
            p_type, p_off, p_vaddr, _, p_filesz, _, _, _ = struct.unpack_from('<8I', code, phoff + i * phentsize)
            if p_type == 1 and p_vaddr <= rel < p_vaddr + p_filesz:
                o = rel - p_vaddr + p_off
                for k in range(0, relsz, 8):
                    _, info = struct.unpack_from('<II', code, o + k)
                    if info & 0xFF not in (0, 8):
                        erreur(f'relocation de type {info & 0xFF} non prise en charge '
                               '(une fonction ou une variable extérieure est utilisée ?)')


def lire_entete_lua(chemin):
    """manifeste d'un programme Lua : lignes « -- @cle: valeur » au début du fichier"""
    m = {}
    with open(chemin, encoding='utf-8-sig') as f:
        for ligne in f:
            t = ligne.strip()
            if not t:
                continue
            if not t.startswith('--'):
                break
            t = t[2:].strip()
            if t.startswith('@') and ':' in t:
                k, v = t[1:].split(':', 1)
                m[k.strip().lower()] = v.strip()
    for k in ('id', 'nom'):
        if not m.get(k):
            erreur(f'{chemin} : il manque la ligne « -- @{k}: ... » au début du programme')
    m.setdefault('version', '1.0')
    m.setdefault('icone', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'icone-lua.png'))
    return m


def bloc_ressources(dossier):
    """bloc de ressources : tous les fichiers du dossier (sous-dossiers compris), sauf les fichiers cachés"""
    if not os.path.isdir(dossier):
        erreur(f'dossier des ressources introuvable : {dossier}')
    fichiers = []
    for racine, dirs, noms in os.walk(dossier):
        dirs[:] = sorted(d for d in dirs if not d.startswith('.'))
        for n in sorted(noms):
            if n.startswith('.') or n.endswith('~'):
                continue
            chemin = os.path.join(racine, n)
            rel = os.path.relpath(chemin, dossier).replace(os.sep, '/')
            fichiers.append((rel, open(chemin, 'rb').read()))
    if not fichiers:
        return b'', 0
    if len(fichiers) > RES_MAX:
        erreur(f'trop de ressources ({len(fichiers)} fichiers, {RES_MAX} au plus)')
    noms = b''.join(n.encode('utf-8') + b'\0' for n, _ in fichiers)
    tete = 8 + 12 * len(fichiers)
    debut = (tete + len(noms) + 3) & ~3
    entrees, donnees, pn, pd = b'', b'', tete, debut
    for n, d in fichiers:
        entrees += struct.pack('<3I', pn, pd, len(d))
        pn += len(n.encode('utf-8')) + 1
        d = d + b'\0' * (-len(d) % 4)
        donnees += d
        pd += len(d)
    bloc = b'FRS1' + struct.pack('<I', len(fichiers)) + entrees + noms
    bloc += b'\0' * (debut - len(bloc)) + donnees
    return bloc, len(fichiers)


def numero(version):
    try:
        parts = [int(x) for x in version.split('.')]
        if not 1 <= len(parts) <= 3:
            raise ValueError
        a, b, c = parts + [0] * (3 - len(parts))
    except ValueError:
        erreur('« version » doit être de la forme 1.2.3 (ou 1.2)')
    if not (0 <= a < 1000 and 0 <= b < 100 and 0 <= c < 100):
        erreur('« version » : nombres trop grands')
    return a * 10000 + b * 100 + c


def main():
    lua = False
    if len(sys.argv) in (2, 3) and sys.argv[1].endswith('.lua'):
        elf = manif = sys.argv[1]
        m = lire_entete_lua(elf)
        sortie = sys.argv[2] if len(sys.argv) == 3 else os.path.join(os.path.dirname(elf), m['id'] + '.fapp')
        lua = True
    elif len(sys.argv) == 4:
        manif, elf, sortie = sys.argv[1:]
        m = lire_manifeste(manif)
        lua = elf.endswith('.lua')
    else:
        sys.exit(__doc__)
    ident = m['id']
    if not all(c.isdigit() or ('a' <= c <= 'z') or c == '-' for c in ident) or len(ident) > 31:
        erreur('« id » : minuscules sans accents, chiffres et tirets seulement (31 au plus)')
    cat = m.get('categorie', 'bureautique').lower()
    if cat not in CATEGORIES:
        erreur('« categorie » doit être : ' + ', '.join(CATEGORIES))
    code = open(elf, 'rb').read()
    if lua:
        if code.startswith(b'\xef\xbb\xbf'):
            code = code[3:]
        try:
            code.decode('utf-8')
        except UnicodeDecodeError:
            erreur('le programme Lua doit être enregistré en UTF-8')
        if code[:1] == b'\x1b':
            erreur('le code Lua précompilé n\'est pas accepté : donnez le texte du programme')
    else:
        verifier_elf(code)
    icone = b''
    if m.get('icone'):
        p = os.path.join(os.path.dirname(manif), m['icone'])
        icone = open(p, 'rb').read()
        if icone[:8] != b'\x89PNG\r\n\x1a\n' and icone[:3] != b'\xff\xd8\xff':
            erreur('l\'icône doit être une image PNG ou JPEG')
    ress, nress = b'', 0
    if m.get('ressources'):
        ress, nress = bloc_ressources(os.path.join(os.path.dirname(os.path.abspath(manif)), m['ressources']))
    corps = icone + code + ress
    if 512 + len(corps) > PKG_MAX:
        erreur(f'le paquet dépasse {PKG_MAX >> 20} Mo')
    h = bytearray(512)
    h[0:4] = b'FAPP'
    api = 2 if ress else API_VERSION
    if m.get('api'):                                 # application.txt : « api = 3 » (kit jeux)
        try:
            api = max(api, int(m['api']))
        except ValueError:
            erreur('« api » doit être un nombre (1 à 4)')
        if not 1 <= api <= 4:
            erreur('« api » : 1 à 4')
    if lua and any(w in code for w in KIT_JEUX):    # le kit jeux demande l'API 3 (FarfaOS v02.040)
        api = 3
    if lua and b'json.' in code:                    # JSON : API 4 (FarfaOS v02.041)
        api = 4
    struct.pack_into('<HHII', h, 4, 2 if lua else 1, 512, api, numero(m['version']))
    h[16:48] = champ(ident, 32, 'id')
    h[48:96] = champ(m['nom'], 48, 'nom')
    h[96:112] = champ(m['version'], 16, 'version')
    h[112:160] = champ(m.get('auteur', ''), 48, 'auteur')
    h[160:176] = champ(cat, 16, 'categorie')
    h[176:224] = champ(m.get('extensions', '').replace(' ', '').lower(), 48, 'extensions')
    h[224:480] = champ(m.get('description', ''), 256, 'description')
    struct.pack_into('<5I', h, 480, 512, len(icone), 512 + len(icone), len(code), zlib.crc32(corps))
    if ress:
        struct.pack_into('<2I', h, 500, 512 + len(icone) + len(code), len(ress))
    open(sortie, 'wb').write(bytes(h) + corps)
    extra = f', {nress} ressource{"s" if nress > 1 else ""}' if nress else ''
    print(f'{sortie} : {m["nom"]} {m["version"]} ({len(h) + len(corps)} octets{extra})')


main()
