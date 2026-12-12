# SDK des applications FarfaOS

Pour créer une application installable (fichier `.fapp`) sans recompiler FarfaOS.
Le tutoriel complet est dans `docs/Creer-une-application-FarfaOS.pdf`.

| Fichier | Rôle |
|---|---|
| `farfa.h` | L'API : types, constantes et table de fonctions `farfa` (tout est commenté). |
| `farfa_rt.c` | Point d'entrée et petites fonctions de chaînes (`memcpy`, `strlen`, `formater`…). |
| `construire.sh` | `./construire.sh dossier [sortie.fapp]` : compile et fabrique le paquet. |
| `farfapack.py` | Fabrique le `.fapp` (manifeste, icône, programme) et vérifie le programme. |
| `exemples/bonjour` | Premier exemple : une fenêtre et un bouton. |
| `exemples/pense-bete` | Zone de saisie, liste, fichier, menu du clic droit. |

Il faut Linux (ou WSL) avec `gcc`, `binutils` et `python3`. Les applications du dossier
`applications/` (Calculatrice, Horloge, Démineur, 2048, Serpent) sont aussi des exemples complets.

Format d'un paquet : en-tête de 512 octets (« FAPP », version du format, version de l'API, numéro
de version, identifiant, nom, version, auteur, catégorie, extensions, description, positions de
l'icône PNG et du programme, CRC-32), puis l'icône et le programme (ELF 32 bits
« position-independent », relocations `R_386_RELATIVE` seulement).
