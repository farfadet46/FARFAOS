#!/bin/sh
# Lance FarfaOS dans QEMU.
# Le script doit être dans le même dossier que farfaos.img.
# GDK_BACKEND=x11 : indispensable sous Wayland pour que la souris fonctionne.
# Mémoire : 512 Mo par défaut ; pour en changer : MEMOIRE=1024 ./lancer-farfaos.sh
# Un contrôleur USB 3 (xhci) est toujours présent : on peut y brancher des clés à chaud
#   depuis la console de QEMU (Ctrl+Alt+2) : voir FARFAOS.md.
# Clé USB branchée dès le départ : CLE=/chemin/vers/cle.img ./lancer-farfaos.sh
#   (une image disque FAT32, ou une vraie clé : CLE=/dev/sdX, avec sudo, en faisant très attention au nom)
# Réseau : carte Intel émulée, reliée à Internet par l'ordinateur hôte (automatique).
# Disque dur de test pour l'installation : DISQUE=/chemin/vers/disque.img ./lancer-farfaos.sh
#   (créé vide s'il n'existe pas : 8 Go, qui n'occupent de place qu'au fur et à mesure)

DOSSIER="$(cd "$(dirname "$0")" && pwd)"
IMAGE="$DOSSIER/farfaos.img"
MEMOIRE="${MEMOIRE:-512}"

if ! command -v qemu-system-x86_64 >/dev/null 2>&1; then
    echo "QEMU n'est pas installé. Installez-le avec : sudo apt install qemu-system-x86" >&2
    exit 1
fi

if [ ! -f "$IMAGE" ]; then
    echo "Image introuvable : $IMAGE" >&2
    exit 1
fi

if [ -n "$CLE" ]; then
    if [ ! -e "$CLE" ]; then
        echo "Clé introuvable : $CLE" >&2
        exit 1
    fi
    set -- -drive if=none,id=cle,file="$CLE",format=raw \
           -device usb-storage,bus=xhci.0,drive=cle "$@"
fi

if [ -n "$DISQUE" ]; then
    [ -e "$DISQUE" ] || truncate -s 8G "$DISQUE"
    set -- -drive if=none,id=disque,file="$DISQUE",format=raw -device ide-hd,drive=disque "$@"
fi

# Son : carte HD Audio émulée, reliée au son de l'ordinateur (PulseAudio ou PipeWire).
#   SON=alsa ./lancer-farfaos.sh pour passer par ALSA, SON=aucun pour s'en passer.
SON="${SON:-pa}"
if [ "$SON" != "aucun" ]; then
    set -- -audiodev "$SON",id=son -device intel-hda -device hda-duplex,audiodev=son "$@"
fi

# Accélération KVM si possible (sinon QEMU imite le processeur : beaucoup plus lent)
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    set -- -accel kvm -cpu host "$@"
else
    echo "KVM indisponible : FarfaOS sera lent dans QEMU (sudo usermod -aG kvm \$USER, puis reconnectez-vous)." >&2
fi

# Démarrage UEFI : UEFI=1 ./lancer-farfaos.sh (micrologiciel OVMF : sudo apt install ovmf)
if [ -n "$UEFI" ]; then
    for f in /usr/share/ovmf/OVMF.fd /usr/share/qemu/OVMF.fd /usr/share/OVMF/OVMF.fd /usr/share/edk2/ovmf/OVMF.fd; do
        [ -f "$f" ] && { OVMF="$f"; break; }
    done
    if [ -z "$OVMF" ]; then echo "OVMF introuvable : sudo apt install ovmf" >&2; exit 1; fi
    set -- -machine q35 -bios "$OVMF" "$@"
fi

GDK_BACKEND=x11 qemu-system-x86_64 \
    -drive format=raw,file="$IMAGE" \
    -m "$MEMOIRE" \
    -device qemu-xhci,id=xhci \
    -nic user,model=e1000 \
    "$@"
