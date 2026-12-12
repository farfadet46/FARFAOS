; boot.asm - secteur d'amorçage FarfaOS 1.0
; - se recopie en 0x8800:7C00 (linéaire 0x8FC00) pour libérer le bas de la mémoire
; - charge le système (KSECT secteurs à partir du LBA 1) en 0000:8000
; - lecture LBA (INT 13h AH=42h) si possible, sinon CHS secteur par secteur
; - table de partitions active (début au secteur 0, CHS valide)
[bits 16]
[org 0x7C00]

KSECT   equ 1000                    ; 500 Ko : stub 16/32 bits + noyau C
RSEG    equ 0x8800                  ; segment de recopie
KSEG0   equ 0x0800                  ; 0800:0000 = 0000:8000

    jmp short start
    nop
    times 0x3E - ($ - $$) db 0      ; place pour un BPB FAT12/16 (ignorée)

start:
    cli
    xor ax, ax
    mov ds, ax
    mov si, 0x7C00
    mov ax, RSEG
    mov es, ax
    mov di, 0x7C00
    mov cx, 256
    cld
    rep movsw
    jmp RSEG:reloc
reloc:
    mov ax, cs
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00
    sti
    mov [drive], dl
    mov si, msg_boot
    call print

    mov ah, 0x41                    ; extensions INT 13h ?
    mov bx, 0x55AA
    mov dl, [drive]
    int 0x13
    jc .geo
    cmp bx, 0xAA55
    jne .geo
    test cl, 1
    jz .geo
    mov byte [use_lba], 1
    jmp .go
.geo:
    mov ah, 0x08                    ; géométrie pour le CHS
    mov dl, [drive]
    xor di, di
    push es
    int 0x13
    pop es
    jc disk_err
    and cl, 0x3F
    mov [spt], cl
    inc dh
    mov [heads], dh
.go:
    mov word [lba], 1
    mov word [dseg], KSEG0
.next:
    call read_one
    jc disk_err
    add word [dseg], 0x20
    inc word [lba]
    cmp word [lba], KSECT + 1
    jb .next
    mov si, msg_ok
    call print
    mov dl, [drive]
    jmp 0x0000:0x8000

; lit le secteur [lba] en [dseg]:0000, 3 essais. CF=1 si échec
read_one:
    mov byte [tries], 3
.try:
    cmp byte [use_lba], 0
    je .chs
    mov ax, [lba]
    mov [dap_lba], ax
    mov ax, [dseg]
    mov [dap_seg], ax
    mov si, dap
    mov ah, 0x42
    mov dl, [drive]
    int 0x13
    jnc .ok
    jmp .retry
.chs:
    mov ax, [lba]
    xor dx, dx
    movzx cx, byte [spt]
    div cx                          ; ax = lba / spt, dx = reste
    inc dl
    mov cl, dl                      ; secteur
    xor dx, dx
    movzx bx, byte [heads]
    div bx                          ; ax = cylindre, dx = tête
    mov ch, al
    shl ah, 6
    or cl, ah
    mov dh, dl
    mov dl, [drive]
    push es
    mov ax, [dseg]
    mov es, ax
    xor bx, bx
    mov ax, 0x0201
    int 0x13
    pop es
    jnc .ok
.retry:
    xor ah, ah
    mov dl, [drive]
    int 0x13
    dec byte [tries]
    jnz .try
    stc
    ret
.ok:
    clc
    ret

disk_err:
    mov si, msg_err
    call print
.h: hlt
    jmp .h

print:
    lodsb
    test al, al
    jz .r
    mov ah, 0x0E
    mov bx, 0x0007
    int 0x10
    jmp print
.r: ret

drive:   db 0
use_lba: db 0
spt:     db 0
heads:   db 0
tries:   db 0
lba:     dw 0
dseg:    dw 0
msg_boot: db "FarfaOS 2 : chargement...", 0
msg_ok:   db " OK", 13, 10, 0
msg_err:  db " erreur disque", 13, 10, 0

align 4
dap:     db 0x10, 0
         dw 1
         dw 0
dap_seg: dw 0
dap_lba: dd 0, 0

%if ($ - $$) > 440
%error "secteur d'amorçage trop grand"
%endif
    times 440 - ($ - $$) db 0
    db "MNOS", 0, 0
    ; partition 1 : système EFI (FAT16, 32 Mo) : chargeur UEFI, noyau et module
    db 0x00, 0xFE, 0xFF, 0xFF, 0xEF, 0xFE, 0xFF, 0xFF
    dd 34816, 65536
    ; partition 2 : active, type 0x17 : système FarfaOS (secteurs 1 à 34815)
    db 0x80, 0x00, 0x02, 0x00, 0x17, 0xFE, 0xFF, 0xFF
    dd 1, 34815
    times 32 db 0
    dw 0xAA55
