#!/bin/sh
# Construit efi/BOOTX64.EFI (chargeur UEFI 64 bits) : nasm, clang et lld-link
set -e
cd "$(dirname "$0")"
nasm -f bin tramp.asm -o tramp.bin
python3 -c "
b = open('tramp.bin', 'rb').read()
print('/* tramp.h - généré depuis tramp.asm par build-efi.sh */')
print('static const unsigned char tramp_bin[%d] = {' % len(b))
print(','.join(str(x) for x in b))
print('};')" > tramp.h
clang -target x86_64-unknown-windows -ffreestanding -fno-stack-protector -fno-builtin -mno-red-zone \
      -fshort-wchar -mno-sse -mno-mmx -O2 -Wall -c loader.c -o loader.o
lld-link /Brepro /subsystem:efi_application /entry:efi_main /nodefaultlib /out:BOOTX64.EFI loader.o >/dev/null
rm -f loader.o tramp.bin
