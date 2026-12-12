; loader.asm - décompresse le noyau en 1 Mo puis y saute (appelé par le stub en 0x9000)
; Le noyau compressé (format de tools/lzpack.py) suit ce chargeur :
;   0x9000 : ce code (256 octets au plus)
;   0x9100 : taille décompressée (32 bits), puis les données compressées
[bits 32]
[org 0x9000]
DEST    equ 0x100000

    mov esi, 0x9104
    mov edi, DEST
    mov ebx, [0x9100]
    add ebx, edi                    ; fin
    cld
.seq:
    cmp edi, ebx
    jae .done
    xor eax, eax
    lodsb                           ; jeton
    mov edx, eax                    ; garde la longueur de copie (4 bits faibles)
    mov ecx, eax
    shr ecx, 4                      ; littéraux
    cmp ecx, 15
    jne .lit
.lext:
    lodsb
    add ecx, eax
    cmp al, 255
    je .lext
.lit:
    rep movsb
    cmp edi, ebx
    jae .done
    xor eax, eax
    lodsw                           ; décalage
    mov ebp, eax
    mov ecx, edx
    and ecx, 15
    cmp ecx, 15
    jne .cpy
    xor eax, eax
.mext:
    lodsb
    add ecx, eax
    cmp al, 255
    je .mext
.cpy:
    add ecx, 4
    push esi
    mov esi, edi
    sub esi, ebp
    rep movsb                       ; octet par octet : recouvrement permis
    pop esi
    jmp .seq
.done:
    jmp DEST
    times 0x100 - ($ - $$) db 0
