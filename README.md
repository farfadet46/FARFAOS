# FarfaOS 2 — version FarfaOS2 v02.043 (16/12/2026)

Page du projet : **https://farfadet46.github.io/FARFAOS/** (téléchargement, captures, applications, tutoriel).

Un projet de **farfadet**.

FarfaOS est un petit système d'exploitation éducatif, écrit en C et en assembleur.
Depuis la version 1.0, FarfaOS tourne sur un noyau 32 bits en mode protégé.
La version 1.1 a ajouté la Corbeille, Paint, le Gestionnaire des tâches et le Calendrier.
La version 1.2 ajoute un vrai pilote USB (les clés, souris et claviers USB se branchent et se débranchent à tout moment), l'installation sur un disque dur, le signe € et **Internet** (câble Ethernet ou partage de connexion USB d'un téléphone, navigateur web, HTTPS).
La version 1.3 agrandit le disque système (**FarfaFS 4** : toute la clé, jusqu'à 14 Go, fichiers jusqu'à 256 Mo) rend l'affichage beaucoup plus fluide sur les vrais PC et ajoute un **économiseur d'écran**, un **mot de passe de session**, **Photos**, un **Lecteur multimédia** (avec le son) et trois **jeux**.
La version 2.0 démarre aussi sur les **PC UEFI** (sans le mode Legacy / CSM), avec ses propres pilotes de disques SATA (AHCI) et NVMe.
Les versions suivantes de FarfaOS 2 ont ajouté les barres de menus, la taille du canevas dans Paint, un navigateur avec images et formulaires, et le **Courrier**.
La série v02 apporte les **applications installables** : elles se créent avec le SDK (dossier `sdk`), s'installent et se mettent à jour sans recompiler le système, depuis un fichier `.fapp` ou depuis le catalogue en ligne.
La v02.035 ajoute l'**Atelier Lua** : on écrit une application en Lua directement dans FarfaOS, on l'essaie, et on en fait un fichier `.fapp` à partager.
La v02.036 ajoute le **Lecteur PDF**, des **fichiers d'exemple** (images, musique, documents), de nouveaux **sons d'interface** et un script pour **créer la clé USB** ; la v02.037, la fenêtre **Propriétés** des fichiers, dossiers et clés ; la v02.038 adapte la barre des tâches aux petits écrans ; la v02.039 permet de ranger des **ressources** (images, sons, niveaux) dans les applications ; la v02.040 ajoute le **kit jeux** (touches maintenues, sons et musique mélangés, sprites, grand texte) ; la v02.041, le **JSON** pour les applications ; la v02.042, la **construction automatique sur GitHub** et la **page web** du projet ; la v02.043, la partition **DONNEES** sur la clé et la mise à jour sans perte.

L'interface s'inspire de Windows 11 : couleurs 32 bits, coins arrondis, ombres et polices lissées.

## Créer la clé de démarrage

1. Branchez une clé USB. **Toutes ses données seront effacées.**
2. Écrivez l'image `farfaos.img` sur la clé avec **Rufus** (mode « Image DD ») ou **balenaEtcher**.
   Sous Linux, le plus simple est le script fourni : `./creer-cle-usb.sh farfaos.img`. Il ne propose que les clés USB et disques amovibles, refuse le disque du système, demande de taper `EFFACER`, écrit l'image puis la relit pour vérifier.
   À la main : `sudo dd if=farfaos.img of=/dev/sdX bs=4M conv=fsync`.
   Le guide pas à pas pour Linux, Windows et macOS est dans `docs/CREER-UNE-CLE-USB.txt`.
3. Dans les réglages du PC (UEFI ou BIOS), réglez **Secure Boot sur désactivé** : le chargeur de FarfaOS n'est pas signé par Microsoft.
   La même clé démarre **en UEFI** (PC récents) **et en Legacy / CSM** (PC anciens) : rien d'autre à choisir.
4. Au démarrage, ouvrez le menu de démarrage (selon le PC : F12, F11, F10, F9, F8 ou Échap) et choisissez la clé (parfois affichée « UEFI : nom de la clé »).

L'image fait 128 Mo, presque vides. Elle contient une petite partition EFI (32 Mo, FAT16) avec le chargeur UEFI `\EFI\BOOT\BOOTX64.EFI`. Au premier démarrage, FarfaOS crée son disque système (FarfaFS) : une clé de 256 Mo au moins est nécessaire.

- **Clé de 2 Go et plus** : FarfaFS prend le quart de la clé (14 Go au plus) et le reste devient la partition **DONNEES** (FAT32, 128 Go au plus). Elle apparaît dans Ce PC, et se lit aussi sous Windows, macOS et Linux : c'est l'endroit pour les fichiers de travail. Sur une clé de 16 Go : 4 Go pour FarfaOS, 12 Go pour DONNEES.
- **Plus petite clé** : FarfaFS prend toute la clé (14 Go au plus), sans partition DONNEES.
- **Mettre à jour sans rien perdre** : sous Linux, `./creer-cle-usb.sh` reconnaît une clé FarfaOS et propose *Mettre à jour* (seul le système est remplacé : documents, réglages, applications et DONNEES restent), *Réinstaller* (DONNEES gardée) ou *Tout effacer*. Avec Rufus, Etcher ou `dd`, l'image est réécrite en entier : les fichiers de FarfaOS sont perdus, mais FarfaOS retrouve au démarrage suivant la partition DONNEES intacte (même clé, même taille) et la garde.

**Venant d'une version 1.x ?** Le format du disque a changé : il faut réécrire l'image sur la clé (et réinstaller sur le disque dur). Copiez d'abord vos fichiers sur une autre clé (FAT32) depuis l'ancienne version.

### Démarrage UEFI : ce qui change

- L'écran est réglé par l'UEFI au démarrage : une nouvelle résolution (Paramètres > Affichage) s'applique **au prochain démarrage**.
- Les disques internes sont lus par les pilotes de FarfaOS : **SATA en mode AHCI** et **NVMe** (secteurs de 512 octets). Les disques en mode RAID / « Intel RST » ne sont pas vus : dans les réglages, mettez le SATA en AHCI.
- Les cartes dont l'UEFI place les registres au-delà de 4 Go restent utilisables (FarfaOS leur ouvre une fenêtre en mémoire).
- PC UEFI **32 bits** (certaines tablettes) : non pris en charge.
- Si FarfaOS affiche « Disque de démarrage introuvable », le journal des pilotes s'affiche dessous : envoyez-le.

## Installer FarfaOS sur le disque dur

Une fois FarfaOS démarré depuis la clé, ouvrez **Installer FarfaOS** (menu Démarrer).

1. Choisissez le disque. Chaque disque est décrit par sa taille et son contenu (par exemple « Partitions : NTFS » pour un disque Windows).
2. Le disque système de FarfaOS occupe alors le quart du disque (14 Go au plus). Laissez cochée la case **« DONNEES »** si vous voulez aussi une partition FAT32 sur le reste du disque (128 Go au plus) : elle apparaît dans Ce PC et se lit aussi sous Windows. Sans elle, FarfaOS prend tout le disque (14 Go au plus).
3. Cliquez sur **Installer**, confirmez, puis tapez **EFFACER**.

**Tout le contenu du disque est effacé**, Windows compris. FarfaOS copie le système, la partition EFI et vos fichiers (Bureau, Documents, Images, etc.), puis relit tout pour vérifier. Ensuite : retirez la clé et redémarrez. Le disque démarre en UEFI comme en Legacy. En UEFI, s'il ne démarre pas tout seul, choisissez-le dans le menu de démarrage. Sur le disque dur, FarfaOS n'affiche plus l'application Installer FarfaOS (elle reste sur la clé).

Le disque n'apparaît pas ? En démarrage UEFI, FarfaOS voit les disques SATA (AHCI) et NVMe. En démarrage Legacy, il les voit par le BIOS.

Pour tester sans clé, utilisez `lancer-farfaos.sh` (démarrage Legacy) ou `UEFI=1 ./lancer-farfaos.sh` (démarrage UEFI, avec le micrologiciel OVMF : `sudo apt install ovmf`). Sur un vrai PC, prévoyez 512 Mo de mémoire.

## L'USB

FarfaOS 1.2 a son propre pilote USB. Il gère les contrôleurs **xHCI** (USB 3, PC depuis 2012 environ) et **EHCI** (USB 2), ainsi que les concentrateurs (hubs).

- **Branchement à chaud** : une clé branchée pendant que FarfaOS tourne apparaît dans **Ce PC** au bout d'une seconde environ, avec le message « Clé USB « NOM » connectée ». Elle disparaît quand on la retire.
- **Souris et clavier USB** : reconnus eux aussi à chaud, molette comprise. Le clavier répète les touches maintenues.
- **Clé de démarrage** : FarfaOS la reprend avec son pilote dès le démarrage (`disks` dans le Terminal affiche « 0: USB »). Ne la retirez pas pendant que FarfaOS tourne : les enregistrements échoueraient jusqu'à ce qu'elle soit rebranchée.
- **En cas de problème** : maintenez la touche **Maj** pendant le démarrage. FarfaOS laisse alors l'USB au BIOS, comme en 1.1 (clés à brancher avant d'allumer, souris et clavier par l'émulation du BIOS).
- Le Terminal affiche les périphériques avec `usb`, et le journal du pilote avec `usb log`.

### Les clés

FarfaOS lit et écrit les clés USB formatées par Windows (FAT32, FAT16 ou FAT12, noms longs compris).

- Les clés apparaissent dans **Ce PC** (Explorateur), dans les boîtes « Ouvrir » et « Enregistrer sous », et dans le Terminal (`/NOM_DE_LA_CLE`).
- On peut ouvrir, enregistrer, copier, couper, coller, renommer et supprimer, dans les deux sens entre la clé et FarfaOS. Les fichiers texte enregistrés sur une clé ont des fins de ligne Windows.
- Supprimer un fichier d'une clé le supprime **définitivement** (pas de corbeille, comme sous Windows).
- **Formater** une clé (même une clé NTFS, exFAT ou vide, que FarfaOS ne sait pas lire) : Paramètres > Stockage > **Formater...**, clic droit sur la clé dans Ce PC, ou `format <numéro>` dans le Terminal (numéro donné par `disks`). La clé est formatée en FAT32 (FAT16 si elle fait moins de 64 Mo), lisible partout. Seules les clés USB et les disques amovibles peuvent être formatés.
- Avant de retirer la clé : clic droit sur la clé dans Ce PC, puis **Éjecter** (ou `eject NOM` dans le Terminal). Une clé retirée sans être éjectée est signalée ; les écritures sont faites tout de suite, donc le risque est limité à une copie en cours.
- **Sécurité** : un disque qui contient autre chose que du FAT (NTFS de Windows, partition EFI, Linux…) est ouvert en **lecture seule**. FarfaOS ne peut donc pas abîmer le disque dur de l'ordinateur.
- Limites : fichiers de 256 Mo au plus pour la copie (selon la mémoire libre) ; clés de 2 To au plus, à secteurs de 512 octets.

### Limites du pilote

- Pas d'USB 1 pur (contrôleurs UHCI/OHCI) : sur les PC d'avant 2010 environ, une souris ou un clavier USB branché directement sur un port passe par ce contrôleur ; FarfaOS le laisse au BIOS. Les clés (USB 2) fonctionnent.
- Le pilote interroge les périphériques (pas d'interruptions) : le processeur ne se repose pas complètement.
- Pas de lecteurs de cartes à plusieurs fentes, pas d'imprimantes, de webcams ni de disques USB à secteurs de 4 Ko.

### Dans QEMU

`lancer-farfaos.sh` ajoute un contrôleur USB 3. Pour brancher une clé à chaud, ouvrez la console de QEMU (Ctrl+Alt+2, puis Ctrl+Alt+1 pour revenir) et tapez :

```
drive_add 0 if=none,id=k1,file=cle.img,format=raw
device_add usb-storage,id=c1,drive=k1,bus=xhci.0
```

Pour la retirer : `device_del c1`. Une souris USB : `device_add usb-mouse,bus=xhci.0`.

## Internet

FarfaOS se connecte tout seul dès qu'il trouve un réseau (adresse obtenue par DHCP) et met l'horloge à l'heure (NTP). Un message « Connecté à Internet » s'affiche.

- **Câble Ethernet** : cartes Intel (PRO/1000, 82574, 82579, I217, I218, I219) et Realtek (RTL8139, RTL8111/8168, RTL8101).
- **Sans fil, par le téléphone** : FarfaOS n'a pas de pilote Wi-Fi (chaque puce Wi-Fi demande un pilote énorme et souvent un micrologiciel fermé). Branchez le téléphone en USB et activez le **partage de connexion USB** (Android : Paramètres > Point d'accès et partage de connexion > Partage via USB). FarfaOS gère les protocoles RNDIS (Android) et CDC Ethernet. Les iPhone utilisent un protocole à eux, non pris en charge.
- **Navigateur** (barre des tâches) :
  - HTTP et HTTPS, avec les **cookies** des sites (gardés jusqu'à l'arrêt ; menu Navigation > Effacer les cookies) ;
  - texte, titres, listes, liens, gras, code, tableaux simplifiés, et ancres (#section) ;
  - **images** JPEG, PNG, GIF et BMP. Elles se chargent une à une après le texte, et le menu Affichage permet de les couper. Il faut le module complémentaire, comme pour Photos ;
  - **formulaires** : champs de texte et de mot de passe, cases à cocher, boutons radio, listes (valeur choisie par la page), envoi GET ou POST. Tab passe au champ suivant, Entrée envoie ;
  - **recherche dans la page** (Ctrl+F, F3 : résultat suivant), surlignée en jaune ;
  - **favoris** (étoile de la barre d'outils, Ctrl+D, menu Favoris : 16 au plus) ;
  - **téléchargements** : un fichier qui ne s'affiche pas (zip, PDF…) est enregistré directement dans le dossier **Téléchargements** (avec un nom comme « fichier (2).zip » si le nom est déjà pris) ;
  - Fichier > Enregistrer le texte de la page ;
  - historique (Alt+Gauche, Alt+Droite), F5, Ctrl+L.

  Tapez une adresse, ou des mots à chercher (recherche DuckDuckGo). Le navigateur ne gère ni JavaScript ni la mise en page CSS : il cache seulement les éléments marqués `hidden` ou `display:none`. Les sites simples et Wikipédia (version mobile) s'affichent le mieux.
- **Courrier** (menu Démarrer, catégorie Internet) : lit et envoie vos e-mails.
  - Au premier lancement, indiquez votre nom, votre adresse et votre mot de passe. Les serveurs sont remplis tout seuls pour Gmail, Outlook/Hotmail, Yahoo, Orange, Free, SFR, La Poste, GMX et iCloud ; pour les autres, `imap.` et `smtp.` + le domaine, à vérifier auprès du fournisseur.
  - Gmail, Outlook et Yahoo refusent le mot de passe habituel du compte (« identifiants non valides ») : il faut un **mot de passe d'application**. Pour Gmail :
    1. activez la validation en deux étapes (myaccount.google.com/security) ;
    2. créez un mot de passe d'application sur myaccount.google.com/apppasswords ;
    3. tapez ses 16 lettres comme mot de passe dans le Courrier (les espaces sont ignorées pour Gmail).

    Avec un compte Gmail professionnel (Google Workspace), l'administrateur doit autoriser les mots de passe d'application. Le bouton « Afficher » permet de vérifier ce qui a été tapé (utile dans QEMU si le clavier est mal reconnu).
  - Le mot de passe n'est enregistré sur le disque que si vous cochez la case (il y est seulement codé en base64, pas chiffré) ; sinon il est demandé une fois par session.
  - Réception : IMAP sur TLS (port 993), boîte de réception, 100 derniers messages ; les messages non lus sont marqués d'une barre bleue. Envoi : SMTP sur TLS (port 465) ou STARTTLS (port 587).
  - Messages en texte, en HTML (affiché en texte), avec accents (UTF-8, ISO-8859-1/15, Windows-1252) ; pièces jointes à enregistrer d'un clic (proposées dans Téléchargements).
  - Répondre (Ctrl+R, avec citation), Transférer, Supprimer (Suppr), Nouveau (Ctrl+N), Relever (F5). Dans la fenêtre de rédaction : Tab change de champ, Ctrl+Entrée envoie. Les messages s'écrivent en texte brut, sans pièce jointe.
  - Comme pour le navigateur, le certificat des serveurs n'est **pas vérifié**.
- **HTTPS** : TLS 1.3 (X25519, AES-128-GCM). **Le certificat des sites n'est pas vérifié** : la connexion est chiffrée, mais l'identité du site n'est pas garantie. Ne tapez jamais de mot de passe ni de numéro de carte dans FarfaOS. Les sites qui n'acceptent que TLS 1.2 ne s'ouvrent pas.
- **Terminal** : `ip` (état du réseau, `ip log` pour le journal), `ping`, `nslookup`, `wget <adresse> [fichier]` (téléchargement, 256 Mo au plus, selon la mémoire), `ntp`.
- **Paramètres > Réseau** : carte, adresse, passerelle, DNS, mise à l'heure automatique.
- **Si le câble est indiqué « débranché »** alors qu'il est branché : tapez `ip log` dans le Terminal. Le journal donne le modèle exact de la carte et l'état de sa puce réseau (PHY), utile pour corriger le pilote.

Dans QEMU, le réseau est actif par défaut (carte Intel émulée, Internet de l'ordinateur hôte).

## Photos, musique et vidéo

Un double-clic sur un fichier dans l'Explorateur (ou sur le Bureau) l'ouvre dans la bonne application. Les fichiers peuvent être sur une clé USB.

- **Photos** : images JPEG, PNG (transparence comprise), GIF (animés aussi) et BMP. L'image est ajustée à la fenêtre ; molette ou + et - pour zoomer, glisser pour se déplacer, double-clic pour passer de « ajustée » à 100 %, 0 pour ajuster, R pour pivoter. ← et → passent à l'image précédente ou suivante du même dossier ; F5 lance un diaporama (une image toutes les 4 secondes).
- **Lecteur multimédia** : sons **MP3** et **WAV**, vidéos **MPEG-1** (fichiers `.mpg`, avec leur son). Barre de progression (cliquer ou glisser pour avancer), volume (curseur, molette ou ↑ ↓), Espace pour la pause, ← et → pour reculer ou avancer de 5 secondes. Le titre et l'artiste des MP3 sont affichés. À la fin d'un morceau, le suivant du dossier démarre ; les boutons ⏮ ⏭ (ou P et N) changent de morceau.
- **Vidéos des téléphones (MP4)** : FarfaOS ne sait pas lire le H.264 (trop lourd pour lui). Convertissez-les sur un autre ordinateur avec ffmpeg :
  `ffmpeg -i video.mp4 -c:v mpeg1video -q:v 4 -vf scale=640:-2 -c:a mp2 -b:a 192k video.mpg`
- **Le son** : FarfaOS gère les cartes son **HD Audio** (presque tous les PC depuis 2006). Il cherche les sorties du codec (haut-parleurs, casque, sortie ligne) et les active toutes. La commande `son` du Terminal indique la carte et ce qui a été trouvé. Sans carte son reconnue, la lecture se fait en silence.
- **Sons d’interface** : de petites notes de clochette synthétisées par FarfaOS (ouverture de fenêtre, notification, erreur, et un accord à l'ouverture de la session). Paramètres > Sons permet de les activer/désactiver et de choisir un style (« Clair » : clochette ; « Chaleureux » : une quarte plus grave, plus rond) ; le bouton Écouter fait entendre la notification. Ils restent nettement sous le volume de la musique. On peut associer séparément un WAV à l’ouverture d’une fenêtre, aux notifications et aux boîtes de dialogue. Choisir un fichier WAV ou supprimer l’association rétablit le son système. Les fichiers personnalisés doivent être en PCM 8 ou 16 bits, mono ou stéréo, à 4–96 kHz, et faire au plus 256 Ko (ils sont joués à un quart du volume). Les sons d’interface ne coupent pas une musique déjà en cours.
- Les fichiers sont chargés entièrement en mémoire : 256 Mo au plus.

## Le Lecteur PDF

Double-clic sur un fichier `.pdf` (ou menu Démarrer > Bureautique > **Lecteur PDF**). Les pages défilent à la suite.

- **Affichage** : « Largeur » (la page remplit la fenêtre), « Page entière », zoom avec + et - ou Ctrl + molette (10 à 500 %), « Tourner » (par quart de tour). Glisser avec la souris pour se déplacer.
- **Pages** : < et >, PgPréc / PgSuiv, Début / Fin, Ctrl+G pour aller à une page.
- **Texte** : Édition > Copier le texte de la page (Ctrl+C) ; Rechercher (Ctrl+F, puis F3 pour l'occurrence suivante), sans tenir compte des accents ni des majuscules.
- **Ce qui est lu** : texte (polices TrueType, OpenType/CFF, Type 1 et Type 3 incluses dans le fichier ; les polices non incluses sont remplacées par Liberation Sans, Serif ou Mono), tracés, dégradés, transparence des images, images JPEG et compressées, fichiers compressés (« object streams ») et documents **chiffrés sans mot de passe d'ouverture** (RC4, AES-128).
- **Ce qui n'est pas lu** : documents protégés par un mot de passe d'ouverture ou chiffrés en AES-256 (un message l'indique), formulaires et annotations, images JBIG2 et JPEG 2000 (un cadre gris les remplace), motifs répétés (remplis en gris). Le texte copié est limité aux caractères Latin-1.

## Les fichiers d'exemple

Au premier démarrage (quand FarfaOS crée son disque), il range quelques fichiers pour essayer les applications :
- **Images** : Fractale, Coucher de soleil, Hexagones (JPEG) ;
- **Musique** : Au clair de la lune (MP3, joué par un petit synthétiseur) ;
- **Documents/Exemples** : « Bienvenue dans FarfaOS.pdf », « Créer une application.pdf » (le tutoriel du SDK), une recette (texte), une page web, et les programmes de l'Atelier Lua (dossier « Programmes Lua »).

Le dossier Vidéos reste vide : mettez-y vos fichiers `.mpg`. Les exemples peuvent être supprimés ; ils ne reviennent pas (sauf si le disque est recréé). Pour changer les exemples d'une image que vous construisez, modifiez le dossier `exemples/` des sources (refait par `tools/fabrique-exemples.py`).

## Les applications installables

Une application installable est un fichier **`.fapp`** : un petit programme compilé à part avec le SDK, son icône et sa description. FarfaOS l'installe et la met à jour **sans recompiler le système**.

- **Installer** : double-clic sur un fichier `.fapp` (clé USB, Téléchargements…). Une fenêtre montre le nom, la version, l'auteur et la description, puis propose **Installer**, **Mettre à jour** (version plus récente), **Réinstaller** ou **Remplacer** (version plus ancienne). L'application apparaît aussitôt dans le menu Démarrer, dans sa catégorie.
- **Application « Applications »** (menu Démarrer > Système) :
  - **Installées** : toutes les applications avec leur version ; Ouvrir, Désinstaller, ou « Retirer la mise à jour » pour revenir à la version d'origine d'une application intégrée ; « Installer un fichier .fapp… ».
  - **Catalogue en ligne** : liste des applications publiées sur le dépôt GitHub de FarfaOS (`applications/catalogue.txt`), avec **Installer**, **Mettre à jour** et **Tout mettre à jour**. Un clic sur l'adresse permet d'utiliser un autre catalogue (le vôtre, ou un serveur local pour tester).
  - **Publier une application dans le catalogue** : déposer son paquet `<id>.fapp` dans le dossier `catalogue/` du dépôt (directement, ou par une *pull request* pour les autres auteurs). Voir [CONTRIBUER.md](CONTRIBUER.md).
- **Applications intégrées** : Calculatrice, Horloge, Démineur, 2048 et Serpent sont maintenant des applications installables comme les autres (dossier `applications/` des sources), livrées avec le système. Une version plus récente, installée depuis un fichier ou le catalogue, les remplace sans recompiler FarfaOS.
- Les paquets installés sont dans le dossier caché `/Applications` ; les données de chaque application (réglages, records, fichiers) dans `/Applications/Données/<identifiant>`.
- **Ressources** : une application peut emporter ses images, sons, niveaux et autres fichiers, rangés dans son paquet (32 Mo au plus). La fenêtre d'installation indique leur nombre. Une telle application demande FarfaOS v02.039 ou plus récent.
- **Sécurité** : une application a accès à tout le système et à vos fichiers (FarfaOS ne les isole pas les unes des autres). N'installez que des applications dont vous connaissez l'auteur. FarfaOS vérifie seulement que le paquet est complet (somme de contrôle) et bien formé.
- **Créer vos applications** : directement dans FarfaOS avec l'**Atelier Lua** (ci-dessous), ou en C sur un PC : voir le tutoriel PDF `Creer-une-application-FarfaOS.pdf` et le dossier `sdk` (en-tête `farfa.h`, exemples `bonjour` et `pense-bete`, script `construire.sh`). Le C demande un Linux (ou WSL sous Windows) avec `gcc`, `binutils` et Python 3.

## L'Atelier Lua

Menu Démarrer > Système > **Atelier Lua** (ou double-clic sur un fichier `.lua`). On y écrit une application dans le langage **Lua 5.4**, avec des noms de fonctions en français (`fenetre.ouvrir`, `dessin.texte`, `fichier.lire`…), sans rien installer sur un autre ordinateur.

- **Éditeur** : coloration du code, numéros de ligne, indentation automatique (Entrée après `then`, `do`, `function…` ; `end`, `else` et `until` reviennent d'un cran), Tab / Maj+Tab sur plusieurs lignes, Ctrl+K pour commenter, annuler et rétablir (40 étapes), rechercher (Ctrl+F, F3), aller à la ligne (Ctrl+G), presse-papiers.
- **Exécuter (F5)** : le programme tourne aussitôt, comme une vraie application (fenêtre, icône dans la barre des tâches), sans être installé. `print` écrit dans la **console** en bas. Une erreur arrête le programme : elle s'affiche en français dans la console (« Erreur ligne 8 : indexation impossible d'une valeur nil (variable locale 't') »), la ligne est marquée en rouge, et un clic sur l'erreur y ramène. Une boucle qui ne rend pas la main pendant 5 secondes est interrompue. **Arrêter** (Maj+F5) ferme le programme.
- **Propriétés** : nom, identifiant, version, auteur, description, catégorie du menu Démarrer, icône (PNG ou JPEG) et types de fichiers ouverts. Elles sont rangées au début du programme, en commentaires : `-- @nom: Mon jeu`, `-- @id: mon-jeu`, `-- @version: 1.0`… On peut aussi les écrire à la main.
- **Créer l'application** (Ctrl+B) : vérifie le programme, puis enregistre `identifiant.fapp` (Documents par défaut). Ce fichier se partage comme n'importe quel fichier (clé USB, courrier, site web) et **s'installe d'un double-clic sur n'importe quel FarfaOS v02.035 ou plus récent** ; l'Atelier propose aussi de l'installer tout de suite. Les versions plus anciennes de FarfaOS répondent « Format d'application inconnu ».
- **Ressources** (Programme > *Dossier des ressources*) : l'Atelier crée un dossier à côté du programme (ligne `-- @ressources: dossier`) et l'ouvre dans l'Explorateur ; tout ce qu'on y copie (images, sons, niveaux, sous-dossiers compris) est rangé dans l'application. Le programme les lit avec `ressource.image("images/heros.png")`, `ressource.lire("niveaux.txt")`, `ressource.existe`, `ressource.liste`. Exemple complet : **Documents > Exemples > Attrape les étoiles** (un petit jeu, son dossier de ressources et le `.fapp` prêt à installer).
- **Kit jeux** : `clavier.enfoncee("gauche")` (touche maintenue), `son.charger("sons/saut.wav")` puis `s:jouer()` (WAV ou MP3, 12 sons mélangés), `son.musique("musique.mp3")` (en boucle), `dessin.sprite(img, x, y, { angle, echelle, miroir, partie, lisse })`, `img:dessiner(function() ... end)` (dessin dans une image), `dessin.grand_texte(x, y, texte, 48, couleur, "serif gras")` (polices TrueType de 6 à 200 pixels). Le jeu d'exemple *Attrape les étoiles* les emploie tous. Les sons s'arrêtent à la fermeture de l'application ; la musique du Lecteur multimédia et les sons d'un jeu ne se mélangent pas.
- **JSON** : `json.lire(texte)` donne des tables Lua (`null` devient `json.nul`), `json.ecrire(t, 2)` le texte indenté ; lecture stricte avec ligne et colonne de l'erreur. Exemple : *Carnet d'adresses* (menu Exemples), enregistré en JSON. En C : `farfa->json_lire`, `json_ecrire`, `json_champ`…
- **Exemples** (menu Exemples) : Bonjour (champ de saisie et bouton), Ardoise (dessin à la souris), Balles rebondissantes (animation), Horloge à aiguilles, Devine le nombre (boîtes de dialogue, menus, record), Mémo (liste gardée dans un fichier), Carnet d'adresses (JSON). **Aide** (F1) : toutes les fonctions, sur une page.
- Ce que voit un programme Lua : `fenetre`, `dessin`, `champ`, `image`, `fichier`, `reglage`, `temps`, `son`, `presse_papiers`, `systeme`, `ressource`, `clavier`, `json`, `theme()`, `rvb()`, `message`, `saisie`, `choisir_fichier`, `notification`, et les bibliothèques standard de Lua `math`, `string`, `table`, `utf8`, `coroutine` (pas `io` ni `os` : les fichiers passent par `fichier`). Chaque programme a sa propre mémoire (64 Mo au plus).
- Les accents s'affichent ; les autres symboles (π, emoji…) deviennent « ? » (polices Latin-1).
- **Sécurité** : comme les applications en C, une application Lua a accès à vos fichiers. N'installez que celles dont vous connaissez l'auteur.

## Les jeux

- **Démineur** : trois niveaux (Débutant 9 x 9, Intermédiaire 16 x 16, Expert 30 x 16). Clic gauche : ouvrir ; clic droit : drapeau ; clic sur un chiffre entouré de ses drapeaux : ouvre les cases voisines. Le premier clic ne tombe jamais sur une mine. Meilleur temps gardé pour chaque niveau.
- **2048** : flèches (ou Z Q S D) pour pousser les tuiles ; deux tuiles égales fusionnent. N : nouvelle partie. Meilleur score gardé.
- **Serpent** : flèches pour diriger, Espace pour commencer ou faire une pause. Chaque pomme allonge le serpent et l'accélère. Meilleur score gardé.

## Le mot de passe de session

Paramètres > Personnalisation > **Mot de passe de session** > **Définir...** : tapez le mot de passe deux fois, puis un indice facultatif. FarfaOS le demande ensuite au démarrage, au verrouillage (menu Démarrer > bouton marche/arrêt > Verrouiller) et au retour de l'économiseur d'écran. **Modifier...** et **Supprimer...** demandent d'abord le mot de passe actuel.

- Les caractères tapés sont remplacés par des points. Échap efface le champ.
- Après 3 erreurs, l'indice s'affiche ; après 5 erreurs, il faut attendre 30 secondes.
- FarfaOS ne garde pas le mot de passe, seulement son empreinte (SHA-256 salée, répétée 20 000 fois), dans le secteur des réglages.
- **Ce mot de passe protège l'accès au bureau, pas les fichiers** : ils ne sont pas chiffrés. Quelqu'un qui emporte la clé (ou démarre le PC sur un autre système) peut les lire avec les bons outils. Ne comptez pas dessus pour des données vraiment sensibles.
- **Mot de passe oublié** : FarfaOS ne permet pas de le contourner. Depuis Linux, effacer le secteur des réglages le supprime, en remettant aussi les réglages par défaut (les fichiers sont gardés) : `sudo dd if=/dev/zero of=/dev/sdX bs=512 seek=1008 count=1 conv=notrunc` (attention au nom du disque).

## L'économiseur d'écran

Après 5 minutes sans clavier ni souris, FarfaOS lance un économiseur d'écran : **Lucioles** (des lucioles au-dessus des collines, la nuit des farfadets), **Étoiles** (voyage dans les étoiles), **Horloge** (l'heure et la date se déplacent lentement, pour ne pas marquer l'écran) ou **Écran noir**. Une touche, un clic ou un mouvement de souris le ferme ; ce premier clic n'est pas transmis aux fenêtres.

Réglages dans Paramètres > Personnalisation : le modèle, le délai (de 1 à 60 minutes, ou jamais), l'écran de verrouillage au retour, et un bouton **Aperçu**. L'économiseur ne démarre pas pendant une installation.

## L'affichage

FarfaOS garde l'image de chaque fenêtre en mémoire et ne redessine que la partie qui a changé : déplacer une fenêtre, ouvrir un menu ou fermer une application ne fait que recopier ces images. Chaque image d'écran est composée en mémoire, puis seuls les pixels qui ont changé sont envoyés à la carte graphique. La mémoire de la carte graphique est réglée en **écriture combinée** (par la table PAT du processeur, ou à défaut par un registre MTRR) : sans ce réglage, les PC récents l'écrivent pixel par pixel, très lentement, et l'on voit l'image se construire.

La commande `video` du Terminal affiche le mode d'écran, l'état de l'écriture combinée et la durée des affichages depuis la dernière fois (moyenne, calcul, envoi à l'écran, le plus long ; en microsecondes).

Dans QEMU, `lancer-farfaos.sh` utilise l'accélération KVM quand elle est disponible (Linux, `/dev/kvm`) : sans elle, QEMU imite le processeur et tout est plusieurs fois plus lent qu'un vrai PC. Si elle indique « non accélérée », l'affichage restera lent sur ce PC : choisissez une résolution plus petite dans Paramètres > Affichage.

## Ce qu'il y a dedans

| Élément | Détails |
|---|---|
| Noyau | 32 bits en mode protégé. Il revient en mode réel seulement pour les appels BIOS (disque, vidéo). Interruptions matérielles gérées par le PIC. |
| Écran | Modes VESA en 16 millions de couleurs, de 640x480 à 1920x1200 (selon la carte graphique). Le système choisit 1024x768 par défaut. |
| Souris | PS/2 ou USB, avec molette. Réglages de vitesse, de taille du pointeur et de double-clic. |
| Clavier | PS/2 ou USB. AZERTY français, avec AltGr (€ = AltGr+E) et les touches mortes ^ et ¨. Ctrl+flèches : mot par mot. |
| Disque | Système de fichiers FarfaFS 4 sur la clé de démarrage (ou le disque dur) : toute la place disponible jusqu'à 14 Go, blocs de 4 Ko, 4000 fichiers ou dossiers au plus, dossiers imbriqués, 256 Mo au plus par fichier. Seuls les secteurs modifiés sont réécrits. Autres clés : FAT12/16/32. |
| Réseau | Intel e1000/e1000e, Realtek 8139/8169, partage USB (RNDIS, CDC) ; ARP, IPv4, ICMP, UDP, DHCP, DNS, TCP, NTP, HTTP/1.1, TLS 1.3. |
| USB | Pilote xHCI (USB 3) et EHCI (USB 2), concentrateurs, stockage de masse, souris et claviers ; branchement à chaud. |
| Énergie | Arrêt par ACPI (ou APM). Redémarrage. |

## Le bureau

- **Écran de verrouillage** au démarrage : cliquez ou appuyez sur une touche pour l'ouvrir.
- **Barre des tâches** : bouton Démarrer, icônes épinglées, applications ouvertes, historique du presse-papiers (seulement s'il est activé), réglages rapides, heure et date. Les applications non épinglées n'y apparaissent que lorsqu'elles sont ouvertes. Un clic sur l'heure ouvre le Calendrier, un clic droit sur un endroit vide propose le Gestionnaire des tâches.
- **Épingler à la barre des tâches** : applications, mais aussi fichiers et dossiers (un clic les ouvre).
  - Pour épingler : clic droit sur une application ou un fichier récent du menu Démarrer, sur une application ouverte dans la barre, ou sur un fichier ou un dossier (bureau, Explorateur) > « Épingler à la barre des tâches ». On peut aussi tirer un fichier ou un dossier sur la barre.
  - Clic droit sur une icône de la barre : ouvrir (une nouvelle fenêtre pour une application), détacher, fermer les fenêtres de l'application ; pour un fichier, « Ouvrir l'emplacement ».
  - Tirer une icône le long de la barre la déplace ; la tirer vers le haut, hors de la barre, la détache.
  - **Win+1** à **Win+9** ouvrent les icônes de la barre dans l'ordre (touches de la rangée du haut).
  - **Petits écrans** (netbooks en 1024 x 600 ou 800 x 480, par exemple) : les icônes ne passent jamais sous l'horloge et les réglages rapides. Elles se décalent vers la gauche, puis se resserrent ; s'il en reste trop, les dernières passent dans un bouton **»** qui les liste (il est mis en valeur quand la fenêtre active s'y trouve).
  - Un fichier épinglé est retenu par son chemin : s'il est déplacé, renommé, supprimé ou sur une clé retirée, son icône devient pâle (« introuvable ») et un clic propose de le détacher.
  - Paramètres > Barre des tâches : alignement au centre ou à gauche (le menu Démarrer suit), liste des éléments épinglés à ranger ou détacher, « Rétablir les icônes par défaut ». La liste est enregistrée dans un fichier caché et retrouvée au démarrage ; 16 éléments au plus (moins sur un petit écran).
- **Menu Démarrer** : il s'ouvre avec la touche Windows ou avec Ctrl+Échap. À gauche, les catégories : Toutes (par ordre alphabétique), Bureautique, Multimédia, Internet, Jeux, Système et Récents (les derniers fichiers modifiés), avec leur nombre d'éléments. Passer la souris sur une catégorie l'affiche à droite ; les flèches ↑ et ↓ en changent aussi. Le bouton marche/arrêt propose Verrouiller, Redémarrer et Arrêter.
- **Fenêtres** : déplacement, redimensionnement par les bords, agrandissement par double-clic sur le titre (ou en tirant la fenêtre contre le haut de l'écran), réduction. Tirée contre le bord gauche ou droit, une fenêtre occupe la moitié de l'écran ; en la tirant de nouveau, elle reprend sa taille.
- **Bureau** : icônes « Ce PC » et « Corbeille », puis le contenu du dossier `/Bureau`. Le clic droit ouvre un menu (nouveau dossier, nouveau document, Terminal, personnalisation).
- **Corbeille** : un élément supprimé (Suppr, bouton Supprimer, clic droit, ou `rm` dans le Terminal) va d'abord dans la Corbeille. On peut l'ouvrir depuis le bureau ou depuis le volet de l'Explorateur, puis restaurer un élément à son emplacement d'origine, tout restaurer ou vider la corbeille. Maj+Suppr supprime définitivement, après confirmation.
- **Barres de menus** : chaque application a sa barre de menus sous le titre de la fenêtre :

  | Application | Menus |
  |---|---|
  | Explorateur | Fichier, Édition, Affichage, Aller à, Aide |
  | Bloc-notes | Fichier, Édition, Format, Aide |
  | Paint | Fichier, Édition, Image, Affichage |
  | Terminal | Fichier, Édition, Affichage, Aide |
  | Navigateur | Fichier, Édition, Affichage, Navigation, Favoris, Aide |
  | Courrier | Fichier, Édition, Message, Aide |
  | Photos, Lecteur multimédia | Fichier, Image ou Lecture, Affichage, Aide |
  | Calculatrice, Calendrier, Horloge, Gestionnaire des tâches | Édition ou Fichier, Affichage, plus un menu propre à l'application |
  | Démineur, 2048, Serpent | Partie (nouvelle partie, niveaux du Démineur), Aide |

  Les raccourcis sont écrits à droite des commandes ; une commande impossible sur le moment est grisée, une option active est cochée. Au clavier : **Alt + initiale** ouvre un menu (Alt+F : Fichier, Alt+E : Édition ; appuyez de nouveau sur la même touche pour passer au menu suivant qui commence par la même lettre), **F10** ouvre le premier menu, les flèches ←/→ passent d'un menu à l'autre, ↑/↓ choisissent une commande, Entrée la lance et Échap ferme le menu. Une fois un menu ouvert, il suffit de survoler les autres titres pour les ouvrir.
- **Presse-papiers commun** : un texte copié dans une application peut être collé dans une autre : Bloc-notes, zones de saisie (Ctrl+C, Ctrl+X, Ctrl+V), Calculatrice (copie du résultat, collage d'un nombre), Terminal (« Copier tout le texte », Ctrl+V) et Navigateur (« Copier l'adresse », « Copier le texte de la page »). Le Bloc-notes garde la mise en forme quand on colle dans le Bloc-notes lui-même. Les mots de passe ne peuvent pas être copiés.
- **Réglages rapides** : le bouton à côté de l'heure montre l'état du réseau, du son et de la luminosité. Un clic ouvre un panneau :
  - tuiles **Réseau** (le couper déconnecte FarfaOS, comme un mode avion), **Son** (couper le son), **Mode sombre**, **Éclairage nocturne** (couleurs plus chaudes le soir), **Ne pas déranger** (masque les notifications du système : connexion, clés USB…) et **Capture d'écran** ;
  - curseurs du **volume** et de la **luminosité** (de 20 à 100 %) ; la molette sur le bouton règle aussi le volume ;
  - en bas, l'état de la connexion et l'adresse IP (un clic ouvre Paramètres > Réseau), et l'engrenage ouvre les Paramètres.
  Ces réglages sont gardés au redémarrage. La luminosité et l'éclairage nocturne sont appliqués par FarfaOS à l'image (l'écran lui-même n'est pas réglé), ce qui marche aussi dans QEMU.
- **Capture d'écran** : la touche **Impr. écran** (ou la tuile des réglages rapides) enregistre l'écran en PNG dans Images > Captures d'écran.
- **Historique du presse-papiers** : l'icône à côté des réglages rapides (ou **Win+V**) ouvre la liste des derniers textes copiés, avec leur longueur et leur heure. Un clic sur un texte le colle dans la fenêtre active ; la croix l'efface, « Tout effacer » vide la liste. Réglages dans Paramètres > Presse-papiers : activer ou non l'historique, garder 10, 25 ou 50 textes, et le conserver après le redémarrage (il est alors enregistré **sans chiffrement** dans un fichier caché : à éviter pour des informations sensibles).
- **Glisser-déposer** : on tire un fichier ou un dossier depuis le bureau ou l'Explorateur, et une étiquette indique ce qui va se passer :
  - vers un dossier (icône du bureau, ligne ou volet de l'Explorateur, fond d'une fenêtre de l'Explorateur) : **déplacement** sur le même disque, **copie** vers un autre disque (une clé USB, par exemple) ou si Ctrl est enfoncé ;
  - vers la Corbeille : suppression (récupérable) ;
  - vers la barre des tâches : épinglage ;
  - vers le Bloc-notes, Paint, Photos ou le Lecteur multimédia : ouverture du fichier dans cette application.
  Échap annule. Si un élément du même nom existe déjà, la copie reçoit un nom comme « Bienvenue (2).txt » ; un déplacement est refusé.
- **Raccourcis** : Alt+F4 ferme une fenêtre, Alt+Tab passe d'une fenêtre à l'autre, Ctrl+Maj+Échap ouvre le Gestionnaire des tâches.
  Avec la touche Windows : **Win+E** ouvre l'Explorateur, **Win+D** montre le bureau (une seconde fois : les fenêtres reviennent), **Win+L** verrouille, **Win+V** ouvre l'historique du presse-papiers, **Win+←** / **Win+→** collent la fenêtre sur une moitié de l'écran, **Win+↑** l'agrandit, **Win+↓** la remet à sa taille ou la réduit. La touche Windows seule ouvre le menu Démarrer quand on la relâche.

## Les applications

- **Dossiers personnels** : Bureau, Documents, Images, Musique, Vidéos et Téléchargements, à la racine du disque, chacun avec son icône. Ils sont recréés au démarrage s'ils manquent. Les applications s'en servent : le Bloc-notes enregistre dans Documents, Paint et Photos ouvrent Images, le Lecteur multimédia ouvre Musique, le Navigateur et le Courrier enregistrent dans Téléchargements, les captures d'écran vont dans Images.
- **Explorateur** : volet de navigation (Ce PC, dossiers personnels, autres dossiers, clés USB, Corbeille ; menu « Aller à » aussi), chemin, recherche et colonnes Nom / Modifié le / Type / Taille. Il permet de couper, copier, coller, renommer et supprimer. Le clic droit ouvre un menu. Raccourcis : Ctrl+C, Ctrl+X, Ctrl+V, F2, Suppr et Retour arrière.
  - **Propriétés** (clic droit > Propriétés, Alt+Entrée, ou Fichier > Propriétés ; aussi sur les icônes du bureau) : type, application qui ouvre le fichier, emplacement, taille et **taille sur le disque** (arrondie aux blocs de 4 Ko de FarfaOS, ou aux clusters d'une clé), contenu d'un dossier (nombre de fichiers et de dossiers, sous-dossiers compris), **dates de création**, de modification et de suppression (Corbeille), attributs. La case **Caché** masque un fichier ou un dossier de FarfaOS (pas les dossiers personnels, ni les fichiers des clés) ; Affichage > **Éléments masqués** les fait réapparaître, en pâle. Pour une clé : système de fichiers, espace utilisé, libre et capacité.
  - La date de création est enregistrée depuis la v02.037 : les fichiers créés avant affichent « inconnue ». Sur les clés, c'est celle que Windows (ou l'appareil) a inscrite.
  - **Archives ZIP** : un double-clic sur un `.zip` propose de l'extraire dans un nouveau dossier du même nom (aussi : clic droit > Extraire tout…, ou Fichier). Clic droit > Compresser en dossier ZIP crée `nom.zip` à côté du fichier ou du dossier, sous-dossiers compris. Les archives sont compatibles avec Windows, macOS et Linux (noms accentués en UTF-8, compression « deflate »). Limites : archives de 96 Mo au plus, pas d'archives chiffrées ni ZIP64 ; les chemins dangereux (`..`, chemins absolus) sont refusés, et les noms trop longs pour FarfaOS (39 caractères) sont raccourcis.
- **Bloc-notes** : texte brut ou texte mis en forme, comme un petit traitement de texte.
  - Caractères : gras (Ctrl+G), italique (Ctrl+I), souligné (Ctrl+U), barré, quatre tailles (normale, grande, petite, code à chasse fixe), 8 couleurs et 7 couleurs de surlignage.
  - Paragraphes : aligné à gauche, centré ou à droite (Ctrl+L, Ctrl+E, Ctrl+R), listes à puces (Entrée sur une puce vide termine la liste).
  - Barre de mise en forme, menu Format et clic droit ; un triple clic sélectionne le paragraphe.
  - Annuler et rétablir sur 32 étapes (Ctrl+Z, Ctrl+Y), rechercher (Ctrl+F, F3), remplacer tout (Ctrl+H), heure et date (F5), nombre de mots dans la barre d'état.
  - Un texte sans mise en forme reste un simple fichier `.txt` en UTF-8, comme sous Windows 10/11 ; les anciens fichiers (ANSI) gardent leur codage. Un texte mis en forme est enregistré au format de FarfaOS (`.fdoc` par défaut) et peut être exporté en page web (Fichier > Exporter en page web), lisible par n'importe quel navigateur ou traitement de texte.
  - Les boîtes « Ouvrir » et « Enregistrer sous » (toutes les applications) affichent les fichiers, avec un volet pour aller à Ce PC ou à un dossier personnel en un clic. Si le document a été modifié, le Bloc-notes demande de l'enregistrer avant de fermer.
- **Terminal** : commandes `help`, `ls`, `cd`, `mkdir`, `rm` (corbeille ; `rm -f` : définitif), `disks`, `mount`, `eject`, `cat`, `write`, `cp`, `mv`, `df`, `mem`, `video`, `date`, `zip`, `unzip`, `edit`, `explorer`, `paint`, `cal`, `taskmgr`, `reboot`, `halt`… Il garde l'historique (flèches haut et bas), complète les noms avec Tab et colle le presse-papiers avec Ctrl+V.
- **Calculatrice** (application installable) : mode standard (pourcentage, 1/x, x², racine, ±), saisie au clavier, copier-coller (Ctrl+C, Ctrl+V) et historique des calculs (menu Affichage > Historique, ou quand la fenêtre est assez large).
- **Paramètres** :
  - Affichage : choix de la résolution, avec retour automatique au bout de 15 secondes si vous ne confirmez pas ;
  - Personnalisation : mode clair ou sombre, 6 couleurs d'accentuation, 4 fonds d'écran, écran de verrouillage ;
  - Souris ;
  - Date et heure ;
  - Stockage ;
  - Réseau ;
  - Presse-papiers : historique, nombre de textes gardés, conservation après le redémarrage ;
  - Barre des tâches : alignement, éléments épinglés ;
  - À propos : version, date de compilation et identifiant.
- **Horloge** : cadran analogique, heure numérique et chronomètre avec tours.
- **Paint** :
  - outils : crayon, pinceau, gomme, remplissage, pipette, texte, ligne, rectangle, ellipse ;
  - formes en contour ou remplies, 5 épaisseurs ;
  - 28 couleurs, plus 228 dans le panneau « + » (clic gauche : couleur du trait, clic droit : couleur du fond) ;
  - annulation et rétablissement (Ctrl+Z, Ctrl+Y, 10 niveaux) ;
  - zoom jusqu'à 800 % ;
  - **taille du canevas** jusqu'à 1920 x 1200 : tirez une des trois poignées (bord droit, bord bas ou coin) ; un cadre en pointillés et la barre d'état montrent la nouvelle taille, Échap annule. On peut aussi passer par Image > Taille du canevas (Ctrl+E). Le dessin reste en haut à gauche, et la partie ajoutée prend la couleur de fond ;
  - **redimensionner l'image** (Image > Redimensionner, Ctrl+R) : le dessin est étiré ou réduit à la nouvelle taille ;
  - miroirs et rotation ;
  - fichiers **BMP 256 couleurs compressés** : on peut les ouvrir plus tard sous Windows. Paint ouvre aussi les BMP 24 et 32 bits (jusqu'à 1920 x 1200).
- **Gestionnaire des tâches** :
  - Processus : applications ouvertes (état, fenêtres, mémoire) avec « Fin de tâche », et processus du système ;
  - Performances : courbes sur 60 secondes de l'utilisation du processeur (avec sa vitesse et le temps d'activité), de la mémoire et du disque.
- **Calendrier** : vue du mois avec numéros de semaine, jours fériés français (dont Pâques, l'Ascension et la Pentecôte), événements avec heure facultative (« 14h30 Dentiste »), liste des événements à venir. Les événements sont enregistrés dans un fichier caché de la clé.

## Compiler

Sous Linux, il faut `nasm`, `gcc` (avec le support 32 bits, `-m32`), `binutils` et Python 3 avec Pillow.
Pour régénérer les polices, il faut aussi les polices Inter et DejaVu.

```
./build.sh
```

`build.sh` crée `farfaos.img` (128 Mo, presque vide), puis y écrit le secteur de démarrage, le stub, le chargeur et le noyau compressé (`tools/lzpack.py`). Au démarrage BIOS, `loader.asm` décompresse le noyau à 1 Mo. FarfaFS est créé au premier démarrage.

Le chargeur UEFI (`efi/loader.c`, 64 bits) est compilé par **clang** et lié par **lld-link** (`efi/build-efi.sh`) ; s'ils manquent, `build.sh` reprend le `efi/BOOTX64.EFI` déjà fourni. La partition EFI est fabriquée avec `mkfs.fat` et les **mtools**. Le chargeur lit `\FARFAOS\NOYAU.BIN` et `\FARFAOS\MODULE.BIN`, choisit le mode d'écran, quitte les services de l'UEFI, repasse en mode protégé 32 bits (`efi/tramp.asm`) et saute au noyau, qui reconnaît ce démarrage (`uefi.c`).

Disposition du disque :

| Secteurs | Contenu |
|---|---|
| 0 | secteur de démarrage BIOS et table des partitions |
| 1 à 1007 | système (stub, chargeur, noyau compressé) |
| 1008, 1016, 1017 | réglages, superbloc et état de FarfaFS |
| 1024 à 30207 | répertoire et table d'allocation de FarfaFS |
| 30208 à 34303 | module complémentaire |
| 34816 à 100351 | partition système EFI (FAT16) |
| 100352 et plus | données de FarfaFS (14 Go au plus) |

Le **module complémentaire** (bibliothèques d'images, de son et de vidéo, applications Photos, Lecteur multimédia, Navigateur et Courrier : fichiers `ext_*.c` et `mod_*.c`) est lié à part, en 2,5 Mo, et rangé au secteur 30208 de l'image (2 Mo réservés entre la table d'allocation de FarfaFS et ses données). Le noyau le charge au démarrage (`ext.c`) ; l'installation sur disque dur le copie aussi. Les fichiers `inc/` remplacent la bibliothèque C standard pour ces bibliothèques.

### Applications installables

`build.sh` compile chaque dossier de `applications/` avec le SDK (`sdk/construire.sh`), comme le ferait n'importe quel développeur : les paquets `applications/*.fapp` sont rangés dans le module (`mod_apps_data.c`, produit par `tools/genapps.py`) et `tools/gencatalog.py` écrit `applications/catalogue.txt`. Publier une mise à jour : changer la version dans `application.txt`, reconstruire, pousser `applications/` sur GitHub ; FarfaOS la propose dans « Applications ».

Le dossier **`catalogue/`** contient les applications publiées **en ligne seulement** : uniquement des paquets `<id>.fapp` (C ou Lua, avec ou sans ressources), qui ne sont pas rangés dans le système (pas de limite de place). `tools/gencatalog.py` lit leur en-tête (nom, version, auteur, catégorie, description), vérifie chaque paquet comme le fait FarfaOS (format, somme de contrôle, version d'API, nom de fichier = identifiant, pas de doublon) et les ajoute au catalogue avec leur adresse `https://raw.githubusercontent.com/farfadet46/FARFAOS/main/catalogue/<id>.fapp`. Un paquet refusé arrête la construction (croix rouge sur GitHub). Guide des auteurs : [CONTRIBUER.md](CONTRIBUER.md). `mod_apps.c` lit les paquets, charge le programme (ELF 32 bits « position-independent », relocations `R_386_RELATIVE`) et lui donne l'API de `sdk/farfa.h`.

Les paquets de **format 2** contiennent un programme Lua (texte UTF-8) au lieu du programme ELF : `mod_lua.c` le compile et l'exécute avec l'interpréteur de `ext_lua.c` (Lua 5.4.7, sources d'origine dans `lib/lua/`, petite bibliothèque C dans `lib/lua/libc/` : printf et strtod, fonctions mathématiques x87, setjmp/longjmp, allocateur par programme). Les fonctions Lua passent par la même API que les applications en C. Un paquet Lua se fabrique aussi sur un PC : `python3 sdk/farfapack.py programme.lua` (le manifeste est lu dans les lignes `-- @cle: valeur`). Les exemples de l'Atelier sont dans `sdk/exemples-lua/` ; `build.sh` les range dans le module avec l'icône par défaut `sdk/icone-lua.png`.

## Construction automatique sur GitHub

À chaque envoi sur GitHub, `.github/workflows/farfaos.yml` construit l'image sur une machine Ubuntu, la démarre dans QEMU en BIOS puis en UEFI (`tools/test-qemu.py` attend que FarfaOS écrive « FARFAOS PRET … module=1 » sur le port série) et garde l'image, le SDK et deux captures d'écran dans l'onglet **Actions** (artefact « FarfaOS », 30 jours). Une croix rouge signale un envoi qui ne construit plus ou ne démarre plus.

- **Branche main** : la page web est refaite (`tools/gensite.py` : `site/`, version, catalogue d'applications avec leurs icônes, tutoriel, image et SDK à télécharger) et publiée sur GitHub Pages. À faire une fois : *Settings > Pages > Source : GitHub Actions*.
- **Publier une version** : `git tag v02.042 && git push origin v02.042` crée une version dans l'onglet **Releases**, avec l'image, le SDK et le tutoriel.
- En local : `python3 tools/test-qemu.py bios` (ou `uefi`) fait le même test ; `tools/paquet.sh dossier` fabrique les zips.

## Organisation des sources

| Fichier | Rôle |
|---|---|
| `boot.asm` | Secteur de démarrage : il charge le système en mémoire. |
| `stub.asm` | Passage en mode protégé, et passerelle pour appeler le BIOS depuis le mode protégé. |
| `isr.asm`, `idt.c` | Interruptions. |
| `kbd.c`, `mouse.c`, `hw.c` | Pilotes : clavier, souris, horloge, disque, énergie. |
| `video.c`, `gfx.c` | Modes VESA et dessin (transparence, coins arrondis, ombres, flou, texte). |
| `fonts.c`, `icons.c` | Polices et icônes, générées par `tools/genfont.py` et `tools/genicons.py`, et compressées (`tools/lzpack.py`). |
| `wm.c`, `widgets.c`, `theme.c`, `dialogs.c` | Bureau, fenêtres, composants, thèmes et boîtes de dialogue. |
| `session.c` | Mot de passe de session (empreinte salée). |
| `saver.c` | Économiseur d'écran (Lucioles, Étoiles, Horloge, Écran noir). |
| `fs.c` | Système de fichiers FarfaFS (et aiguillage vers les clés). |
| `fat.c`, `vfs.c` | Pilote FAT12/16/32 et présentation des clés USB au reste du système. |
| `pci.c`, `usb.c` | Bus PCI ; cœur de la pile USB (énumération, branchements, minuterie, mémoire DMA). |
| `xhci.c`, `ehci.c` | Contrôleurs USB 3 et USB 2. |
| `usbhub.c`, `usbmsc.c`, `usbhid.c`, `usbnet.c` | Concentrateurs, clés (stockage de masse), souris/claviers, partage de connexion. |
| `net.c`, `tcp.c`, `http.c` | Pile réseau (ARP, IP, ICMP, UDP, DHCP, DNS, NTP), TCP, HTTP. |
| `e1000.c`, `rtl.c` | Cartes Ethernet Intel et Realtek. |
| `crypto.c`, `tls.c` | SHA-256, HKDF, X25519, AES-GCM ; client TLS 1.3. |
| `loader.asm` | Décompression du noyau au démarrage. |
| `app_*.c` | Applications du système (`app_install.c` : installation sur un disque dur). |
| `mod_apps.c` | Applications installables : paquets `.fapp`, chargement, API, fenêtre d'installation, application « Applications » et catalogue en ligne. |
| `mod_lua.c`, `lua_host.h` | Programmes Lua : fonctions FarfaOS en français, rappels des fenêtres, erreurs (traduites), boucles bloquées. |
| `mod_luaide.c` | Atelier Lua : éditeur, console, propriétés, aide, création des paquets `.fapp`. |
| `ext_lua.c`, `lib/lua/` | Interpréteur Lua 5.4.7 (Lua.org, PUC-Rio, licence MIT) et la bibliothèque C minimale qu'il lui faut. |
| `sdk/` | SDK : `farfa.h` (API), `farfa_rt.c`, `construire.sh`, `farfapack.py`, exemples en C, exemples Lua (`exemples-lua/`), jeu d'exemple avec ressources (`exemples-ressources/`, images dessinées par `tools/fabrique-jeu-exemple.py`). |
| `applications/` | Applications intégrées (Calculatrice, Horloge, Démineur, 2048, Serpent) écrites avec le SDK, leurs paquets et le catalogue en ligne (`catalogue.txt`). |
| `catalogue/` | Applications publiées en ligne seulement : paquets `.fapp` (Attrape les étoiles, Carnet d'adresses…). Voir `CONTRIBUER.md`. |
| `hda.c` | Carte son HD Audio ; sons d'interface (petit synthétiseur). |
| `mod_json.c` | JSON des applications : lecture stricte (RFC 8259) en arbre, écriture compacte ou indentée. |
| `mod_jeu.c`, `jeu.h` | Kit jeux des applications : mélangeur de sons (12 voix + musique MP3/WAV), sprites, dessin dans une image, grand texte TrueType. |
| `mod_pdf.c` | Lecteur PDF : fenêtre, défilement, zoom, recherche, copie du texte. |
| `mod_pdfdoc.c`, `mod_pdffont.c`, `mod_pdfrender.c`, `pdf.h` | Lecture des PDF (objets, tables xref, filtres, chiffrement), polices (TrueType, CFF, Type 1, Type 3, encodages, ToUnicode) et dessin des pages (tracés lissés, couleurs, dégradés, images, texte). |
| `mod_pdftab.c`, `ext_stbtt.c`, `lib/fonts/` | Tables d'encodage (`tools/genpdftables.py`), contours des glyphes (stb_truetype), polices de remplacement Liberation (`tools/subsetfonts.py`, rangées par `tools/genpdfdata.py`). |
| `samples.c`, `exemples/` | Copie des fichiers d'exemple au premier démarrage (`tools/genexemples.py` les range dans la partition EFI ; `tools/fabrique-exemples.py` les fabrique). |
| `creer-cle-usb.sh`, `docs/CREER-UNE-CLE-USB.txt` | Script Linux et guide pour écrire l'image sur une clé USB. |
| `ext.c`, `ext_*.c`, `mod_*.c` | Module complémentaire : chargement ; décodeurs ; Photos (`mod_photos.c`), Lecteur multimédia (`mod_media.c`), Navigateur (`mod_web.c`) et Courrier (`mod_mail.c`) ; archives ZIP (`mod_zip.c`). |
| `clipboard.c` | Historique du presse-papiers. |
| `pins.c` | Éléments épinglés à la barre des tâches. |
| `props.c` | Fenêtre Propriétés (fichiers, dossiers, disques). |
| `lib/` | Bibliothèques d'autres auteurs : stb_image (Sean Barrett, domaine public ou MIT), minimp3 (lieff, CC0), pl_mpeg (Dominic Szablewski, MIT), Lua 5.4.7 (Lua.org, PUC-Rio, MIT), stb_truetype (Sean Barrett, domaine public ou MIT), polices Liberation 2.1.5 (Red Hat, SIL OFL, `lib/fonts/LICENSE-liberation.txt`). |
| `main.c` | Point d'entrée du noyau (et journal du port série, pour les tests automatiques). |
| `site/`, `tools/gensite.py` | Page web du projet (GitHub Pages). |
| `.github/workflows/farfaos.yml`, `tools/test-qemu.py`, `tools/paquet.sh` | Construction, test dans QEMU et publication automatiques. |
| `efi/loader.c`, `efi/tramp.asm` | Chargeur UEFI (BOOTX64.EFI) et passage du mode 64 bits au mode 32 bits. |
| `uefi.c`, `bootinfo.h` | Démarrage UEFI côté noyau : mémoire, APIC, disque de démarrage. |
| `paging.c` | Pagination PAE : écriture combinée pour l'écran, registres des cartes au-delà de 4 Go. |
| `ahci.c`, `nvme.c` | Disques SATA (AHCI) et NVMe (démarrage UEFI). |

Polices : Inter (SIL Open Font License) et DejaVu Sans Mono (licence libre Bitstream Vera).
