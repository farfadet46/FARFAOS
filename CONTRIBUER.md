# Publier une application dans le catalogue de FarfaOS

Le **catalogue en ligne** est la liste des applications que FarfaOS propose dans
**Applications > Catalogue en ligne** (menu Démarrer > Système), avec les boutons **Installer**
et **Mettre à jour**. Elle est aussi affichée sur le
[site du projet](https://farfadet46.github.io/FARFAOS/#applications).

Pour y publier une application, il suffit d'ajouter son paquet **`.fapp`** au dossier
[`catalogue/`](catalogue) de ce dépôt. Rien d'autre : le nom, la version, l'auteur, la catégorie,
la description et l'icône sont déjà dans le paquet.

## 1. Fabriquer le paquet

- **En Lua, dans FarfaOS** : dans l'Atelier Lua, menu **Programme > Propriétés de l'application**
  (nom, identifiant, version, auteur, catégorie, description, icône), puis
  **Programme > Créer l'application** (Ctrl+B), qui demande où enregistrer le fichier `.fapp`.
  Enregistrez-le sur une clé USB (ou dans la partition DONNEES de la clé FarfaOS) pour le
  retrouver sur votre PC.
- **En Lua, sur un PC** : `python3 sdk/farfapack.py mon-programme.lua`
- **En C, sur un PC** (Linux ou WSL) : `sdk/construire.sh mon-dossier`

Le tutoriel `docs/Creer-une-application-FarfaOS.pdf` explique tout cela en détail.

Avant de publier, **installez votre paquet dans FarfaOS** (double-clic sur le fichier) et
essayez-le.

## 2. Les règles

| | |
|---|---|
| Nom du fichier | `<identifiant>.fapp`, par exemple `mon-jeu.fapp` pour l'identifiant `mon-jeu` |
| Identifiant | minuscules, chiffres et tirets ; 22 caractères au plus ; pas déjà pris par une autre application |
| Catégorie | `bureautique`, `multimedia`, `internet`, `jeux` ou `systeme` |
| Taille | 32 Mo au plus (avec les images et les sons) |
| Version | pour une mise à jour, la version doit augmenter (`1.0` puis `1.1`…), sinon FarfaOS ne la propose pas |
| Contenu | uniquement ce que vous avez le droit de partager : vos images, vos sons, ou ceux dont la licence le permet |
| Honnêteté | l'application fait ce que dit sa description, et rien d'autre |

**Important** : une application FarfaOS a accès à tout le système et à tous les fichiers de la
personne qui l'installe. Le paquet est un programme déjà fabriqué : personne ne peut relire ce
qu'il fait sans ses sources. Mettez donc un lien vers les **sources** de votre application
(un autre dépôt GitHub, par exemple) dans la description de votre pull request.

Le dossier `catalogue/` ne contient **que des paquets `.fapp`**. Les sources vont ailleurs.

## 3. Proposer l'application (pull request)

Sans installer git, depuis le site de GitHub :

1. Connectez-vous à GitHub, ouvrez <https://github.com/farfadet46/FARFAOS> et cliquez **Fork**
   (en haut à droite) : vous obtenez votre copie du dépôt.
2. Dans votre copie, ouvrez le dossier **catalogue**, puis **Add file > Upload files**.
   Déposez votre fichier `.fapp`.
3. En bas, choisissez **Create a new branch** et cliquez **Propose changes**, puis
   **Create pull request**.
4. Dans la description, dites en quelques mots ce que fait l'application et donnez le lien
   vers ses sources.

La construction automatique vérifie aussitôt le paquet (onglet **Checks** de la pull request) :

- **coche verte** : le paquet est correct ; il ne reste qu'à attendre la relecture ;
- **croix rouge** : ouvrez **Details** ; l'étape *Vérifier le catalogue* dit ce qui ne va pas
  (paquet abîmé, mauvais nom de fichier, identifiant déjà pris, catégorie inconnue…).
  Corrigez, puis déposez le nouveau fichier dans la même branche.

Une fois la pull request acceptée, l'application apparaît dans FarfaOS dans les minutes qui
suivent (bouton **Actualiser** du catalogue) et sur le site après la construction suivante.

**Mettre à jour** une application publiée : même chemin, avec le nouveau paquet du même nom
(GitHub propose de remplacer le fichier). La version doit être plus grande.

## Pour le responsable du dépôt

- **Avant d'accepter une pull request** : l'auteur est-il connu ? Les sources sont-elles
  disponibles et correspondent-elles à la description ? Essayez le paquet (onglet **Files changed**,
  bouton **⋯ > View file > Download**) dans FarfaOS ou dans QEMU avant d'accepter.
- **Publier votre propre application** : copiez le paquet dans `catalogue/`, puis

  ```
  python3 tools/gencatalog.py
  git add catalogue applications/catalogue.txt
  git commit -m "Catalogue : mon-jeu 1.0"
  git push
  ```

  `tools/gencatalog.py` vérifie les paquets et refait `applications/catalogue.txt` (le fichier
  que lit FarfaOS). `./build.sh` le fait aussi.
- Si un paquet arrive sans `catalogue.txt` refait (pull request, envoi par le site de GitHub),
  le robot de la construction automatique le refait lui-même sur `main` et l'enregistre
  (commit « Catalogue mis à jour »). Faites donc **`git pull`** avant de travailler sur votre PC.
- **Retirer une application** : supprimez son paquet de `catalogue/` (et refaites le catalogue).
  Elle disparaît du catalogue ; les personnes qui l'ont installée la gardent.
- Les applications **intégrées** au système (Calculatrice, Horloge, Démineur, 2048, Serpent)
  sont dans `applications/`, avec leurs sources en C : voir le README, section *Applications
  installables*.
