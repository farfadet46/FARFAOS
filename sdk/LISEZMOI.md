# SDK des applications FarfaOS

Pour créer une application installable (fichier `.fapp`) sans recompiler FarfaOS.
Le tutoriel complet est dans `docs/Creer-une-application-FarfaOS.pdf`.

Deux façons d'écrire une application :

- **en Lua, dans FarfaOS** : l'Atelier Lua (menu Démarrer > Système) écrit, essaie et emballe
  l'application ; rien à installer sur un PC. Exemples : `exemples-lua/` (aussi dans le menu
  Exemples de l'Atelier). Sur un PC, `python3 farfapack.py programme.lua` fabrique le même paquet.
- **en C, sur un PC** (Linux ou WSL) : `farfa.h` et `construire.sh`, ci-dessous.

| Fichier | Rôle |
|---|---|
| `farfa.h` | L'API : types, constantes et table de fonctions `farfa` (tout est commenté). |
| `farfa_rt.c` | Point d'entrée et petites fonctions de chaînes (`memcpy`, `strlen`, `formater`…). |
| `construire.sh` | `./construire.sh dossier [sortie.fapp]` : compile et fabrique le paquet. |
| `farfapack.py` | Fabrique le `.fapp` (manifeste, icône, programme) et vérifie le programme. |
| `exemples/bonjour` | Premier exemple : une fenêtre et un bouton. |
| `exemples/pense-bete` | Zone de saisie, liste, fichier, menu du clic droit. |
| `exemples-lua/` | Sept programmes Lua : Bonjour, Ardoise, Balles, Horloge, Devine le nombre, Mémo, Carnet d'adresses (JSON). |
| `exemples-ressources/attrape-etoiles` | Un petit jeu Lua complet : ressources (images, sons, musique, niveaux) et kit jeux. |
| `icone-lua.png` | Icône des applications Lua qui n'en donnent pas. |

Il faut Linux (ou WSL) avec `gcc`, `binutils` et `python3`. Les applications du dossier
`applications/` (Calculatrice, Horloge, Démineur, 2048, Serpent) sont aussi des exemples complets.

Format d'un paquet : en-tête de 512 octets (« FAPP », version du format, version de l'API, numéro
de version, identifiant, nom, version, auteur, catégorie, extensions, description, positions de
l'icône PNG et du programme, CRC-32), puis l'icône et le programme : ELF 32 bits
« position-independent », relocations `R_386_RELATIVE` seulement (format 1), ou texte d'un
programme Lua 5.4 en UTF-8 (format 2, FarfaOS v02.035 et suivants ; l'icône peut aussi être un JPEG),
puis les ressources éventuelles (voir plus bas).

Un programme Lua commence par son manifeste :

```lua
-- @nom: Mon jeu
-- @id: mon-jeu
-- @version: 1.0
-- @auteur: Moi
-- @categorie: jeux
-- @description: Une phrase qui dit à quoi il sert.
-- @icone: icone.png
```

## Ressources : images, sons, niveaux dans le paquet

Une application peut emporter ses fichiers : images, sons, niveaux, textes… Ils sont rangés dans
le `.fapp` et l'application les retrouve par leur nom, où qu'elle soit installée.

- **Lua** : ligne `-- @ressources: dossier` (dossier à côté du programme). Dans l'Atelier Lua,
  Programme > *Dossier des ressources* crée le dossier, ajoute la ligne et l'ouvre : copiez-y vos
  fichiers. F5 et *Créer l'application* les prennent tels quels.
- **C** : ligne `ressources = dossier` dans `application.txt`.

Le nom d'une ressource est son chemin dans ce dossier, avec `/` : `images/heros.png`
(majuscules indifférentes). Les sous-dossiers sont gardés ; les fichiers cachés (`.xxx`) sont ignorés.

```lua
local heros = ressource.image("images/heros.png")      -- image (PNG, JPEG, GIF, BMP)
local niveaux = ressource.lire("niveaux.txt")          -- contenu (texte ou données)
if ressource.existe("musique.mp3") then ... end
for _, nom in ipairs(ressource.liste("images/")) do print(nom) end
```

```c
int n;
const char *texte = farfa->ressource("niveaux.txt", &n);   /* NULL si absente ; pas de copie */
Image *heros = farfa->ressource_image("images/heros.png");  /* à libérer avec image_liberer */
for (int i = 0; i < farfa->ressource_nombre(); i++) farfa->notification(farfa->ressource_nom(i));
```

Le pointeur rendu par `ressource()` reste valable tant que l'application est ouverte.
Un paquet de 32 Mo au plus, 4096 ressources au plus. Un paquet qui contient des ressources demande
l'API 2 : FarfaOS v02.039 ou plus récent (un FarfaOS plus ancien refuse de l'installer, avec un
message clair). Format du bloc : `FRS1`, nombre n, n entrées { début du nom, début des données,
taille } (entiers de 32 bits, depuis le début du bloc), noms UTF-8 terminés par 0, données alignées
sur 4 octets ; sa position et sa taille sont dans l'en-tête (octets 500 à 507).

## Kit jeux (API 3, FarfaOS v02.040)

| Lua | C (`farfa->...`) | Rôle |
|---|---|---|
| `clavier.enfoncee("gauche", "q")` | `touche_enfoncee(TOUCHE_GAUCHE)` | touche maintenue (à lire dans `animer`) ; aussi `' '`, lettres, `TOUCHE_MAJ/CTRL/ALT` |
| `son.charger("sons/saut.wav")`, `s:jouer(vol, boucle)` | `son_charger`, `son_jouer` | bruitages WAV ou MP3, 12 voix mélangées, volume 0 à 100 |
| `son.arreter([voix])`, `son.volume(voix, v)` | `son_arreter`, `son_volume`, `son_en_cours` | contrôle des voix |
| `son.musique("musique.mp3", boucle, vol)` | `musique_jouer`, `musique_arreter`, `musique_volume` | musique lue au fil de l'eau, en boucle |
| `dessin.sprite(img, x, y, { partie, echelle, angle, miroir, lisse, opacite })` | `sprite(im, sx, sy, sl, sh, cx, cy, l, h, angle, drapeaux, opacite)` | planche de sprites, zoom, rotation, miroir |
| `img:dessiner(function() ... end)` | `dessiner_dans(im)` ... `dessiner_dans_fin()` | dessiner dans une image (décor préparé une fois) |
| `dessin.grand_texte(x, y, t, taille, c, "serif gras")` | `grand_texte(x, y, c, t, taille, TEXTE_SERIF \| TEXTE_GRAS)` | texte TrueType de 6 à 200 pixels (accents compris) |

- Les sons et la musique s'arrêtent tout seuls quand l'application se ferme. Sans carte son, les
  fonctions marchent quand même (en silence) : le jeu n'a rien à prévoir.
- `touche_enfoncee` répond 0 quand la fenêtre de l'application n'est pas au premier plan.
- Pour un jeu fluide : `temps.rapide(true)` (`animation_rapide(1)` en C) et calculer les
  déplacements avec le temps écoulé (voir l'exemple).
- La musique du Lecteur multimédia et les sons d'un jeu ne se mélangent pas : évitez de les jouer
  en même temps.
- Un programme Lua qui emploie ces fonctions demande l'API 3 : l'Atelier et `farfapack.py` le
  détectent. En C, ajoutez `api = 3` dans `application.txt` : un FarfaOS trop ancien refuse alors
  proprement l'application au lieu de planter.

## JSON (API 4, FarfaOS v02.041)

```lua
local t, err = json.lire('{"nom": "Café", "notes": [12.5, 15, null]}')
print(t.nom, t.notes[1], t.notes[3] == json.nul)       --> Café  12.5  true
local texte = json.ecrire(t, 2)                         -- indenté de 2 espaces (rien : sur une ligne)
```

- Les objets deviennent des tables à clés, les tableaux des tables 1, 2, 3… ; `null` devient
  `json.nul` (la clé ou la place est gardée). Les tables lues gardent leur genre : un `[]` ou un `{}`
  vide se réécrit pareil. Pour une table que vous créez : `json.tableau({})`, `json.objet({})`.
- À l'écriture, les clés d'un objet sont triées (le même contenu donne toujours le même texte) ;
  une table qui se contient elle-même, une fonction ou un nombre infini donnent une erreur claire.
- Les entiers écrits sans point restent exacts sur 64 bits (identifiants) ; `\uXXXX` devient de l'UTF-8.
- Lecture stricte (RFC 8259) : pas de virgule finale, pas de commentaire ; l'erreur donne la ligne
  et la colonne.

En C, `farfa->json_lire(texte, -1, erreur, sizeof erreur)` donne un arbre `Json` (type, nombre,
texte, éléments, clés) ; `json_champ(objet, "nom")`, `json_ecrire(j, 2)` (texte à libérer),
`json_nouveau`, `json_nombre`, `json_entier`, `json_texte`, `json_ajouter`, `json_liberer`.
Ajoutez `api = 4` dans `application.txt`.

```c
char err[160];
Json *j = farfa->json_lire(texte, -1, err, sizeof err);
if (!j) { farfa->notification(err); return; }
Json *nom = farfa->json_champ(j, "nom");
if (nom && nom->type == JSON_TEXTE) farfa->notification(nom->texte);
farfa->json_liberer(j);
```

