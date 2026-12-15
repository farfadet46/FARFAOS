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
| `exemples-lua/` | Six programmes Lua : Bonjour, Ardoise, Balles, Horloge, Devine le nombre, Mémo. |
| `icone-lua.png` | Icône des applications Lua qui n'en donnent pas. |

Il faut Linux (ou WSL) avec `gcc`, `binutils` et `python3`. Les applications du dossier
`applications/` (Calculatrice, Horloge, Démineur, 2048, Serpent) sont aussi des exemples complets.

Format d'un paquet : en-tête de 512 octets (« FAPP », version du format, version de l'API, numéro
de version, identifiant, nom, version, auteur, catégorie, extensions, description, positions de
l'icône PNG et du programme, CRC-32), puis l'icône et le programme : ELF 32 bits
« position-independent », relocations `R_386_RELATIVE` seulement (format 1), ou texte d'un
programme Lua 5.4 en UTF-8 (format 2, FarfaOS v02.035 et suivants ; l'icône peut aussi être un JPEG).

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
