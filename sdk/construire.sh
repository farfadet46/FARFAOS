#!/bin/sh
# construire.sh - compile une application FarfaOS et fabrique son paquet .fapp
#
#   ./construire.sh exemples/bonjour [sortie.fapp]
#
# Le dossier doit contenir application.txt et un ou plusieurs fichiers .c.
# Résultat : <dossier>/<id>.fapp, à copier sur FarfaOS (clé USB, téléchargement...)
# puis à ouvrir d'un double-clic pour l'installer.
# Il faut gcc, ld (binutils) et python3 : sous Debian/Ubuntu, « sudo apt install gcc binutils python3 ».
set -e
SDK=$(cd "$(dirname "$0")" && pwd)
APP=${1:?usage : construire.sh dossier_de_l_application}
APP=$(cd "$APP" && pwd)
[ -f "$APP/application.txt" ] || { echo "il manque $APP/application.txt" >&2; exit 1; }
ID=$(sed -n 's/^[[:space:]]*id[[:space:]]*=[[:space:]]*//p' "$APP/application.txt" | head -1 | tr -d '\r ')
API=$(sed -n 's/^[[:space:]]*api[[:space:]]*=[[:space:]]*//p' "$APP/application.txt" | head -1 | tr -d '\r ')
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT
CFLAGS="-m32 -march=i686 -O2 -ffreestanding -fPIE -fno-stack-protector -fno-asynchronous-unwind-tables \
 -fno-tree-loop-distribute-patterns -fno-math-errno -mno-sse -mno-sse2 -mno-mmx -nostdlib -Wall -I$SDK -DFARFA_API_MIN=${API:-1}"
OBJS=""
for f in "$APP"/*.c "$SDK/farfa_rt.c"; do
    o="$OUT/$(basename "${f%.c}")-$(echo "$f" | cksum | cut -d' ' -f1).o"
    gcc $CFLAGS -c "$f" -o "$o"
    OBJS="$OBJS $o"
done
ld -m elf_i386 -pie --no-dynamic-linker -nostdlib -e farfa_debut -z norelro -z noexecstack \
   -z noseparate-code --hash-style=sysv --build-id=none -s -o "$OUT/app.elf" $OBJS
DEST=${2:-$APP/$ID.fapp}
python3 "$SDK/farfapack.py" "$APP/application.txt" "$OUT/app.elf" "$DEST"
