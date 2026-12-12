; ============================================================
; stub.asm - socle 16/32 bits de FarfaOS 1.0 (chargé en 0000:8000)
;
;  - mode réel : A20, masques du PIC, passage en mode protégé 32 bits
;  - saut au noyau C (0x9000)
;  - bios_call : depuis le mode protégé, repasse un instant en mode réel
;    pour exécuter une interruption du BIOS (disque, vidéo...), puis revient.
;
; Adresses fixes (utilisées par le noyau C) :
;   0x8010  bios_call(int numero, struct regs16 *r)   (convention cdecl)
;   0x8020  octet  : disque de démarrage
;   0x8021  octets : masques du PIC en mode protégé (maître, esclave)
;   0x8024  dword  : mémoire étendue en Ko (INT 15h E801h)
; ============================================================
[bits 16]
[org 0x8000]

KERNEL      equ 0x9000              ; chargeur : décompresse le noyau C en 1 Mo
PM_STACK    equ 0x400000            ; pile du mode protégé (sous 4 Mo ; le tas commence en 4 Mo)

    jmp rm_entry
    times 0x10 - ($ - $$) db 0
bios_call_entry:                    ; 0x8010
[bits 32]
    jmp bios_call
[bits 16]
    times 0x20 - ($ - $$) db 0
boot_drive:  db 0                   ; 0x8020
pm_mask1:    db 0xFF                ; 0x8021
pm_mask2:    db 0xFF                ; 0x8022
             db 0
ext_kb:      dd 0                   ; 0x8024
bios_mask1:  db 0xB8
bios_mask2:  db 0x8F

; ---------- entrée en mode réel ----------
rm_entry:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00
    mov [boot_drive], dl
    in al, 0x21                     ; masques du PIC laissés par le BIOS
    mov [bios_mask1], al
    in al, 0xA1
    mov [bios_mask2], al
    sti
    mov ax, 0xE801                  ; mémoire étendue
    int 0x15
    jc .noe
    test ax, ax
    jnz .e1
    mov ax, cx
    mov bx, dx
.e1:
    movzx eax, ax                   ; Ko entre 1 et 16 Mo
    movzx ebx, bx                   ; blocs de 64 Ko au-dessus
    shl ebx, 6
    add eax, ebx
    mov [ext_kb], eax
.noe:
    mov ax, 0x2401                  ; A20 par le BIOS, puis par le port 92h
    int 0x15
    in al, 0x92
    test al, 2
    jnz .a20
    or al, 2
    and al, 0xFE
    out 0x92, al
.a20:
    mov ax, 0x0003                  ; écran texte propre (messages d'erreur éventuels)
    int 0x10
    cli
    lgdt [gdt_desc]
    mov eax, cr0
    or al, 1
    mov cr0, eax
    jmp dword 0x08:pm_entry

[bits 32]
pm_entry:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, PM_STACK
    mov eax, cr0                    ; coprocesseur : MP=1, EM=0, NE=1
    and eax, ~(1 << 2)
    or eax, (1 << 1) | (1 << 5)
    mov cr0, eax
    fninit
    jmp KERNEL

; ---------- appel du BIOS depuis le mode protégé ----------
; struct regs16 { eax, ebx, ecx, edx, esi, edi, ebp, eflags ; ds, es (mots) }
R_EAX       equ 0
R_EBX       equ 4
R_ECX       equ 8
R_EDX       equ 12
R_ESI       equ 16
R_EDI       equ 20
R_EBP       equ 24
R_FLAGS     equ 28
R_DS        equ 32
R_ES        equ 34
R_SIZE      equ 36

bios_call:
    pushad
    pushfd
    cli
    mov eax, cr0                    ; pagination (identité) coupée pendant l'appel
    mov [saved_cr0], eax
    and eax, 0x7FFFFFFF
    mov cr0, eax
    mov eax, [esp + 40]             ; numéro d'interruption
    mov [int_no], al
    mov esi, [esp + 44]             ; registres
    mov [regs_ptr], esi
    mov edi, rm_regs
    mov ecx, R_SIZE
    cld
    rep movsb
    mov [saved_esp], esp
    sidt [saved_idt]
    mov al, 0x08                    ; PIC : vecteurs et masques du BIOS
    mov ah, 0x70
    mov bl, [bios_mask1]
    mov bh, [bios_mask2]
    or bl, 0x02                     ; clavier (IRQ1) et souris (IRQ12) masqués pendant l'appel :
    or bh, 0x10                     ; le BIOS ne doit pas consommer leurs octets
    call pic_setup
    jmp 0x18:.pm16
[bits 16]
.pm16:
    mov ax, 0x20
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov eax, cr0
    and al, 0xFE
    mov cr0, eax
    jmp 0x0000:.rm
.rm:
    xor ax, ax
    mov ds, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax
    mov sp, 0x7C00
    lidt [rm_idt]
    mov es, [rm_regs + R_ES]
    mov eax, [rm_regs + R_EAX]
    mov ebx, [rm_regs + R_EBX]
    mov ecx, [rm_regs + R_ECX]
    mov edx, [rm_regs + R_EDX]
    mov esi, [rm_regs + R_ESI]
    mov edi, [rm_regs + R_EDI]
    mov ebp, [rm_regs + R_EBP]
    mov ds, [rm_regs + R_DS]
    sti
    db 0xCD                         ; INT n
int_no:
    db 0x00
    cli
    mov [cs:rm_regs + R_EAX], eax   ; CS = 0 : adresses linéaires
    mov [cs:rm_regs + R_EBX], ebx
    mov [cs:rm_regs + R_ECX], ecx
    mov [cs:rm_regs + R_EDX], edx
    mov [cs:rm_regs + R_ESI], esi
    mov [cs:rm_regs + R_EDI], edi
    mov [cs:rm_regs + R_EBP], ebp
    mov [cs:rm_regs + R_DS], ds
    mov [cs:rm_regs + R_ES], es
    pushfd
    pop dword [cs:rm_regs + R_FLAGS]
    xor ax, ax
    mov ds, ax
    lgdt [gdt_desc]
    mov eax, cr0
    or al, 1
    mov cr0, eax
    jmp dword 0x08:.back
[bits 32]
.back:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, [saved_esp]
    mov eax, [saved_cr0]
    mov cr0, eax
    lidt [saved_idt]
    mov al, 0x20                    ; PIC : vecteurs et masques du mode protégé
    mov ah, 0x28
    mov bl, [pm_mask1]
    mov bh, [pm_mask2]
    call pic_setup
    mov esi, rm_regs
    mov edi, [regs_ptr]
    mov ecx, R_SIZE
    cld
    rep movsb
    popfd
    popad
    ret

; AL = base maître, AH = base esclave, BL/BH = masques
pic_setup:
    push eax
    mov al, 0x11
    out 0x20, al
    out 0xA0, al
    pop eax
    out 0x21, al
    mov al, ah
    out 0xA1, al
    mov al, 4
    out 0x21, al
    mov al, 2
    out 0xA1, al
    mov al, 1
    out 0x21, al
    out 0xA1, al
    mov al, bl
    out 0x21, al
    mov al, bh
    out 0xA1, al
    ret

; ---------- données ----------
align 8
gdt:
    dq 0
    dq 0x00CF9A000000FFFF           ; 0x08 code 32 bits, 4 Go
    dq 0x00CF92000000FFFF           ; 0x10 données 32 bits, 4 Go
    dq 0x00009A000000FFFF           ; 0x18 code 16 bits, 64 Ko
    dq 0x000092000000FFFF           ; 0x20 données 16 bits, 64 Ko
gdt_end:
gdt_desc:
    dw gdt_end - gdt - 1
    dd gdt
rm_idt:
    dw 0x3FF
    dd 0
saved_idt:
    dw 0
    dd 0
saved_esp:  dd 0
saved_cr0:  dd 0
regs_ptr:   dd 0
rm_regs:    times R_SIZE db 0

%if ($ - $$) > 0x1000
%error "stub trop grand"
%endif
    times 0x1000 - ($ - $$) db 0
