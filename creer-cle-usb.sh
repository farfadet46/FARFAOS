#!/bin/sh
# creer-cle-usb.sh - écrit FarfaOS sur une clé USB pour démarrer un vrai PC (Linux).
#   ./creer-cle-usb.sh                  (farfaos.img du même dossier)
#   ./creer-cle-usb.sh /chemin/farfaos.img
# TOUT le contenu de la clé est effacé. Le script ne propose que les disques USB ou amovibles,
# refuse le disque du système, et demande de taper EFFACER avant d'écrire.
# Au premier démarrage, FarfaOS agrandit son disque à toute la clé (14 Go au plus).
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

echo
echo "ATTENTION : tout le contenu de $DISQUE ($((TAILLE / 1048576)) Mo) va être effacé."
printf "Tapez EFFACER (en majuscules) pour continuer : "
read ok
if [ "$ok" != "EFFACER" ]; then echo "Abandon : rien n'a été écrit."; exit 0; fi

# démontage des partitions de la clé
for p in $(lsblk -lnp -o NAME "$DISQUE"); do
    if lsblk -no MOUNTPOINT "$p" | grep -q .; then umount "$p" 2>/dev/null || umount -l "$p" || true; fi
done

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
command -v partprobe >/dev/null 2>&1 && partprobe "$DISQUE" 2>/dev/null || true
cat <<'FIN'

Vous pouvez retirer la clé. Pour démarrer FarfaOS :
  1. branchez la clé sur le PC éteint, puis allumez-le ;
  2. ouvrez le menu de démarrage (souvent F12, F11, F8, Échap ou F9 selon la marque)
     et choisissez la clé USB ;
  3. sur un PC récent (UEFI), désactivez « Secure Boot » dans le réglage du BIOS/UEFI
     si la clé n'apparaît pas ou refuse de démarrer.
Au premier démarrage, FarfaOS prépare son disque sur toute la clé (14 Go au plus).
FIN
