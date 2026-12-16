#!/bin/sh
# paquet.sh - range farfaos.img et ses scripts dans un zip prêt à distribuer
#   tools/paquet.sh [dossier_de_sortie]      -> FarfaOS2-vXX.YYY-image.zip (et le SDK en zip)
# Utilisé par la construction automatique sur GitHub (.github/workflows/farfaos.yml).
set -e
ICI=$(cd "$(dirname "$0")/.." && pwd)
SORTIE=$(mkdir -p "${1:-.}" && cd "${1:-.}" && pwd)
cd "$ICI"
[ -f farfaos.img ] || { echo "farfaos.img manquant : lancez d'abord ./build.sh" >&2; exit 1; }
VER=$(sed -n 's/^#define OS_SUB "\(.*\)"/\1/p' version.h).$(sed -n 's/^#define OS_BUILD "\(.*\)"/\1/p' version.h)
NOM=FarfaOS2-v$VER
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
mkdir "$TMP/$NOM"
cp farfaos.img lancer-farfaos.sh creer-cle-usb.sh docs/CREER-UNE-CLE-USB.txt "$TMP/$NOM/"
chmod +x "$TMP/$NOM/lancer-farfaos.sh" "$TMP/$NOM/creer-cle-usb.sh"
sed "s/{{VERSION}}/v$VER/" docs/LISEZMOI-image.txt > "$TMP/$NOM/LISEZMOI.txt"
rm -f "$SORTIE/$NOM-image.zip" "$SORTIE/FarfaOS-SDK.zip"
(cd "$TMP" && zip -qr -X "$SORTIE/$NOM-image.zip" "$NOM")
git archive HEAD sdk 2>/dev/null | tar -x -C "$TMP" 2>/dev/null || cp -r sdk "$TMP/"
(cd "$TMP" && zip -qr -X "$SORTIE/FarfaOS-SDK.zip" sdk)
echo "$SORTIE/$NOM-image.zip"
