#!/bin/sh
# Compile FarfaOS et produit farfaos.img (64 Mo, presque vide : FarfaFS est créé au premier démarrage)
set -e
CFLAGS="-m32 -march=i686 -O2 -ffreestanding -fno-pic -fno-pie -fno-stack-protector \
 -fno-tree-loop-distribute-patterns -fno-math-errno -mno-sse -mno-sse2 -mno-mmx \
 -fno-asynchronous-unwind-tables -fno-delete-null-pointer-checks -nostdlib -Wall -Wno-unused-function -Wno-array-bounds -Wno-stringop-overflow"
mkdir -p obj
[ fonts.c -nt tools/genfont.py ] || python3 tools/genfont.py fonts.c
[ icons.c -nt tools/genicons.py ] || python3 tools/genicons.py icons.c
nasm -f bin boot.asm -o obj/boot.bin
nasm -f bin stub.asm -o obj/stub.bin
nasm -f bin loader.asm -o obj/loader.bin
nasm -f elf32 isr.asm -o obj/isr.o
OBJS="obj/isr.o"
# applications intégrées (applications/*/) : compilées avec le SDK comme n'importe quelle application,
# paquets rangés dans applications/ (catalogue en ligne) et dans le module (mod_apps_data.c)
for d in applications/*/; do [ -f "$d/application.txt" ] || continue; sdk/construire.sh "$d" "applications/$(basename "$d").fapp" >/dev/null; done
python3 tools/genapps.py --icone-lua sdk/icone-lua.png --exemples-lua sdk/exemples-lua applications/*.fapp > mod_apps_data.c
python3 tools/genpdfdata.py > mod_pdfdata.c
python3 tools/gencatalog.py applications
BUILD_ID=$(cat *.c *.h lib/*.h lib/lua/*.[ch] lib/lua/libc/*.h lib/lua/fhdr/*.h | sha256sum | cut -c1-8)
for f in *.c; do
    case "$f" in
    ext_lua.c) gcc $CFLAGS -nostdinc -isystem "$(gcc -print-file-name=include)" -Ilib/lua/libc -Iinc -w -DBUILD_ID=0x$BUILD_ID -c "$f" -o "obj/${f%.c}.o" ;;
    mod_lua*.c) gcc $CFLAGS -Ilib/lua/fhdr -DBUILD_ID=0x$BUILD_ID -c "$f" -o "obj/${f%.c}.o" ;;
    ext_*) gcc $CFLAGS -nostdinc -isystem "$(gcc -print-file-name=include)" -Iinc -w -DBUILD_ID=0x$BUILD_ID -c "$f" -o "obj/${f%.c}.o" ;;
    *) gcc $CFLAGS -DBUILD_ID=0x$BUILD_ID -c "$f" -o "obj/${f%.c}.o" ;;
    esac
    OBJS="$OBJS obj/${f%.c}.o"
done
ld -m elf_i386 -T link.ld -nostdlib --no-warn-rwx-segments -z noexecstack -o obj/kernel.elf $OBJS
objcopy -O binary -R .ext -R .extbss obj/kernel.elf obj/kernel.bin
objcopy -O binary -j .ext obj/kernel.elf obj/ext.bin
end=$(nm obj/kernel.elf | awk '$3=="_kernel_end"{print $1}')
xend=$(nm obj/kernel.elf | awk '$3=="_ext_end"{print $1}')
if [ $((0x$end)) -gt $((0x280000)) ]; then echo "noyau + variables depassent 0x280000 ($end)"; exit 1; fi
if [ $((0x$xend)) -gt $((0x3C0000)) ]; then echo "module complementaire depasse 0x3C0000 ($xend)"; exit 1; fi
python3 -c "
import sys; sys.path.insert(0, 'tools'); import lzpack, struct
k = open('obj/kernel.bin', 'rb').read()
open('obj/kernel.lz', 'wb').write(struct.pack('<I', len(k)) + lzpack.compress(k))"
size=$(stat -c %s obj/kernel.lz)
total=$((4096 + 256 + size))
if [ $total -gt 512000 ]; then echo "systeme trop grand : $total octets compresses (max 512000)"; exit 1; fi
rm -f farfaos.img; truncate -s 128M farfaos.img
cat obj/boot.bin obj/stub.bin obj/loader.bin obj/kernel.lz > obj/body.bin
dd if=obj/body.bin of=farfaos.img conv=notrunc 2>/dev/null
# module complémentaire : secteur 30208, en-tête « FXT1 », taille, taille compressée, somme, puis données LZ
python3 -c "
import sys, struct; sys.path.insert(0, 'tools'); import lzpack
x = open('obj/ext.bin', 'rb').read(); z = lzpack.compress(x)
h = 2166136261
for c in x: h = ((h ^ c) * 16777619) & 0xFFFFFFFF
blob = (b'FXT1' + struct.pack('<III', len(x), len(z), h)).ljust(512, b'\\0') + z
assert len(blob) <= 4095 * 512, 'module trop grand'   # (secteur 34303 : fichiers d'exemple)
f = open('farfaos.img', 'r+b'); f.seek(30208 * 512); f.write(blob); f.close()
open('obj/module.bin', 'wb').write(blob)
print('module complementaire : %d octets (%d compresses)' % (len(x), len(z)))"
echo "farfaos.img pret : systeme $total octets (noyau $(stat -c %s obj/kernel.bin) octets decompresse), fin en memoire 0x$end"
# partition système EFI (secteur 34816, 32 Mo) : chargeur UEFI, noyau et module
if command -v clang >/dev/null && command -v lld-link >/dev/null; then efi/build-efi.sh; fi
[ -f efi/BOOTX64.EFI ] || { echo "efi/BOOTX64.EFI manquant (clang et lld-link necessaires)"; exit 1; }
cp obj/kernel.lz obj/NOYAU.BIN; cp obj/module.bin obj/MODULE.BIN
python3 tools/genexemples.py obj/EXEMPLES.BIN
export SOURCE_DATE_EPOCH=1767225600
touch -d @$SOURCE_DATE_EPOCH efi/BOOTX64.EFI obj/NOYAU.BIN obj/MODULE.BIN obj/EXEMPLES.BIN
rm -f obj/esp.img
mkfs.fat --invariant -i 46415246 -F 16 -n FARFAOS-EFI -C obj/esp.img 32768 >/dev/null
mmd -i obj/esp.img ::/EFI ::/EFI/BOOT ::/FARFAOS
mcopy -m -i obj/esp.img efi/BOOTX64.EFI ::/EFI/BOOT/BOOTX64.EFI
mcopy -m -i obj/esp.img obj/NOYAU.BIN obj/MODULE.BIN obj/EXEMPLES.BIN ::/FARFAOS/
dd if=obj/esp.img of=farfaos.img bs=512 seek=34816 conv=notrunc 2>/dev/null
# fichiers d'exemple : position dans la partition EFI notée au secteur 34303 (samples.c)
python3 -c "
import struct
e = open('obj/esp.img', 'rb').read(); x = open('obj/EXEMPLES.BIN', 'rb').read()
o = e.find(x[:4096])
assert o >= 0 and o % 512 == 0 and e[o:o + len(x)] == x, 'EXEMPLES.BIN non contigu dans la partition EFI'
h = 2166136261
for c in x: h = ((h ^ c) * 16777619) & 0xFFFFFFFF
f = open('farfaos.img', 'r+b'); f.seek(34303 * 512)
f.write((b'FXEP' + struct.pack('<III', 34816 + o // 512, len(x), h)).ljust(512, b'\\0')); f.close()"
echo "partition EFI prete (demarrage UEFI et BIOS)"
