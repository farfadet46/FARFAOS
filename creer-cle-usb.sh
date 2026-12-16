#!/bin/sh
# creer-cle-usb.sh - écrit FarfaOS sur une clé USB pour démarrer un vrai PC (Linux).
#   ./creer-cle-usb.sh                  (farfaos.img du même dossier)
#   ./creer-cle-usb.sh /chemin/farfaos.img
# Le script ne propose que les disques USB ou amovibles et refuse le disque du système.
# Clé neuve : tout son contenu est effacé (il faut taper EFFACER). Au premier démarrage, FarfaOS prend
# le quart de la clé (14 Go au plus) ; sur une clé de 2 Go et plus, le reste devient la partition
# « DONNEES » (FAT32), lisible aussi sous Windows, macOS et Linux.
# Clé qui contient déjà FarfaOS : le script propose de METTRE À JOUR le système seulement (tous vos
# fichiers sont gardés), de le réinstaller (DONNEES gardée), ou de tout effacer.
set -e

DOSSIER="$(cd "$(dirname "$0")" && pwd)"
IMAGE="${1:-$DOSSIER/farfaos.img}"

if [ ! -f "$IMAGE" ]; then
    echo "Image introuvable : $IMAGE" >&2
    exit 1
fi
if [ "$(uname -s)" != "Linux" ]; then
    echo "Ce script est fait pour Linux. Sous Windows ou macOS, voir CREER-UNE-CLE-USB.txt." >&2
    exit 1
fi
if [ "$(id -u)" -ne 0 ]; then
    echo "Il faut les droits d'administrateur : le script se relance avec sudo."
    exec sudo sh "$0" "$IMAGE"
fi
for outil in lsblk dd awk; do
    command -v "$outil" >/dev/null 2>&1 || { echo "Outil manquant : $outil" >&2; exit 1; }
done

TAILLE_IMAGE=$(wc -c < "$IMAGE")

# disques USB ou amovibles
LISTE=$(lsblk -dpnb -o NAME,TYPE,TRAN,RM,SIZE 2>/dev/null | awk '$2=="disk" && ($3=="usb" || $4=="1") {print $1}')
if [ -z "$LISTE" ]; then
    echo "Aucune clé USB trouvée. Branchez la clé, attendez quelques secondes et relancez le script."
    exit 1
fi

echo "Clés USB et disques amovibles :"
i=0
for d in $LISTE; do
    i=$((i + 1))
    taille=$(lsblk -dnb -o SIZE "$d")
    modele=$(lsblk -dn -o MODEL "$d" | sed 's/ *$//')
    vendeur=$(lsblk -dn -o VENDOR "$d" 2>/dev/null | sed 's/ *$//')
    printf "  %d) %s  %s Mo  %s %s\n" "$i" "$d" "$((taille / 1048576))" "$vendeur" "$modele"
done
printf "Numéro de la clé à utiliser (Entrée pour abandonner) : "
read choix
[ -n "$choix" ] || { echo "Abandon."; exit 0; }
DISQUE=$(echo "$LISTE" | awk -v n="$choix" 'NR==n')
if [ -z "$DISQUE" ]; then echo "Choix incorrect." >&2; exit 1; fi

# sécurités
if lsblk -no MOUNTPOINT "$DISQUE" | grep -qxE '/|/boot|/boot/efi|/home|/usr'; then
    echo "$DISQUE contient le système en cours d'utilisation : refusé." >&2
    exit 1
fi
TAILLE=$(lsblk -dnb -o SIZE "$DISQUE")
if [ "$TAILLE" -lt "$TAILLE_IMAGE" ]; then
    echo "Cette clé est trop petite ($((TAILLE / 1048576)) Mo ; il faut au moins $((TAILLE_IMAGE / 1048576)) Mo)." >&2
    exit 1
fi

# lit n octets au secteur s
lire() { dd if="$1" bs=512 skip="$2" count=1 2>/dev/null | head -c "$3"; }
# début (en secteurs) de la partition DONNEES de la clé (type 0C dans la table MBR), ou vide
donnees_debut() {
    dd if="$DISQUE" bs=512 count=1 2>/dev/null | od -An -tu1 -v | tr -s ' \n' ' ' | awk '{
        for (i = 0; i < 4; i++) { o = 446 + i * 16 + 1
            if ($(o + 4) == 12) { print $(o + 8) + $(o + 9) * 256 + $(o + 10) * 65536 + $(o + 11) * 16777216; exit } } }'
}

MODE=effacer
if [ "$(lire "$DISQUE" 1016 4)" = "FFS4" ]; then
    D0=$(donnees_debut)
    echo
    echo "Cette clé contient déjà FarfaOS$( [ -n "$D0" ] && echo ' (avec une partition DONNEES)')."
    echo "  1) Mettre à jour FarfaOS : seul le système est remplacé, TOUS vos fichiers sont gardés"
    echo "     (Documents, Bureau, réglages, applications installées, partition DONNEES)."
    echo "  2) Réinstaller FarfaOS : les fichiers de FarfaOS (Documents, Bureau...) sont effacés,"
    echo "     la partition DONNEES est gardée."
    echo "  3) Tout effacer, partition DONNEES comprise."
    printf "Votre choix (Entrée pour abandonner) : "
    read c
    case "$c" in
        1) MODE=maj ;;
        2) MODE=reinstaller ;;
        3) MODE=effacer ;;
        *) echo "Abandon : rien n'a été écrit."; exit 0 ;;
    esac
fi

echo
if [ "$MODE" = maj ]; then
    echo "Mise à jour du système de FarfaOS sur $DISQUE : vos fichiers ne sont pas touchés."
    printf "Tapez OUI pour continuer : "
    read ok
    if [ "$ok" != "OUI" ]; then echo "Abandon : rien n'a été écrit."; exit 0; fi
elif [ "$MODE" = reinstaller ]; then
    echo "ATTENTION : les fichiers de FarfaOS sur $DISQUE vont être effacés (la partition DONNEES est gardée)."
    printf "Tapez EFFACER (en majuscules) pour continuer : "
    read ok
    if [ "$ok" != "EFFACER" ]; then echo "Abandon : rien n'a été écrit."; exit 0; fi
else
    echo "ATTENTION : tout le contenu de $DISQUE ($((TAILLE / 1048576)) Mo) va être effacé."
    printf "Tapez EFFACER (en majuscules) pour continuer : "
    read ok
    if [ "$ok" != "EFFACER" ]; then echo "Abandon : rien n'a été écrit."; exit 0; fi
fi

# démontage des partitions de la clé
for p in $(lsblk -lnp -o NAME "$DISQUE"); do
    if lsblk -no MOUNTPOINT "$p" | grep -q .; then umount "$p" 2>/dev/null || umount -l "$p" || true; fi
done

# zones du système dans l'image (voir fs.c, ext.c) : secteur de démarrage (sans la table des
# partitions), système (1 à 1007), module (30208 à 34303), partition EFI (34816 à 100351).
# Les réglages (1008), FarfaFS (1016 et plus) et DONNEES ne sont pas dans ces zones.
copier() {   # copier premier_secteur nombre
    dd if="$IMAGE" of="$DISQUE" bs=512 skip="$1" seek="$1" count="$2" conv=notrunc,fsync 2>/dev/null
}
verifier() { # verifier premier_secteur nombre
    [ "$(dd if="$IMAGE" bs=512 skip="$1" count="$2" 2>/dev/null | cksum)" = "$(dd if="$DISQUE" bs=512 skip="$1" count="$2" 2>/dev/null | cksum)" ]
}
if [ "$MODE" = maj ]; then
    echo "Mise à jour du système..."
    dd if="$IMAGE" of="$DISQUE" bs=446 count=1 conv=notrunc,fsync 2>/dev/null    # code de démarrage seul
    copier 1 1007 && copier 30208 4096 && copier 34816 65536
    sync
    echo "Vérification..."
    if [ "$(dd if="$IMAGE" bs=446 count=1 2>/dev/null | cksum)" = "$(dd if="$DISQUE" bs=446 count=1 2>/dev/null | cksum)" ] \
       && verifier 1 1007 && verifier 30208 4096 && verifier 34816 65536; then
        echo "FarfaOS est à jour sur la clé ; vos fichiers sont gardés."
    else
        echo "La vérification a échoué : recommencez la mise à jour." >&2
        exit 1
    fi
else
    if [ "$MODE" = effacer ]; then                  # DONNEES aussi : son secteur de démarrage est effacé
        D0=$(donnees_debut)
        [ -n "$D0" ] && dd if=/dev/zero of="$DISQUE" bs=512 seek="$D0" count=64 conv=notrunc,fsync 2>/dev/null
    fi
    echo "Écriture de FarfaOS sur $DISQUE..."
    if dd --help 2>&1 | grep -q 'status='; then
        dd if="$IMAGE" of="$DISQUE" bs=4M conv=fsync status=progress
    else
        dd if="$IMAGE" of="$DISQUE" bs=4M conv=fsync
    fi
    sync
    echo "Vérification..."
    if command -v cmp >/dev/null 2>&1 && cmp -n "$TAILLE_IMAGE" "$IMAGE" "$DISQUE" >/dev/null 2>&1; then
        echo "La clé est prête."
    else
        echo "La vérification a échoué : recommencez, ou essayez une autre clé." >&2
        exit 1
    fi
fi
command -v partprobe >/dev/null 2>&1 && partprobe "$DISQUE" 2>/dev/null || true
cat <<'FIN'

Vous pouvez retirer la clé. Pour démarrer FarfaOS :
  1. branchez la clé sur le PC éteint, puis allumez-le ;
  2. ouvrez le menu de démarrage (souvent F12, F11, F8, Échap ou F9 selon la marque)
     et choisissez la clé USB ;
  3. sur un PC récent (UEFI), désactivez « Secure Boot » dans le réglage du BIOS/UEFI
     si la clé n'apparaît pas ou refuse de démarrer.
Au premier démarrage, FarfaOS prépare la clé : son disque prend le quart de la clé (14 Go au plus) ;
sur une clé de 2 Go et plus, le reste devient la partition DONNEES (FAT32), que l'on retrouve aussi
sous Windows, macOS et Linux. Gardez-y vos fichiers importants : une réinstallation ne l'efface pas.
Pour une prochaine version de FarfaOS, relancez ce script : il propose de mettre à jour sans rien perdre.
FIN
