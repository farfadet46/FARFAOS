; efi/tramp.asm - passage du mode 64 bits (UEFI) au mode protégé 32 bits sans pagination.
; Copié dans une page sous 4 Go ; on y entre par « retfq » avec CS = 0x08 (code 32 bits) :
; le processeur est alors en mode compatibilité. ebx = adresse des informations de démarrage.
; Code indépendant de sa position (aucune adresse absolue).
[bits 32]
    mov eax, cr0
    and eax, 0x7FFFFFFF             ; plus de pagination : on quitte le mode long
    mov cr0, eax
    jmp short .flush
.flush:
    mov ecx, 0xC0000080             ; EFER : LME à zéro
    rdmsr
    and eax, ~0x100
    wrmsr
    mov eax, cr4
    and eax, ~(0x20 | 0x80)         ; PAE et PGE
    mov cr4, eax
    xor eax, eax
    mov cr3, eax
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, 0x400000
    mov eax, cr0                    ; coprocesseur : MP=1, EM=0, NE=1, cache actif
    and eax, ~((1 << 2) | (1 << 29) | (1 << 30))
    or eax, (1 << 1) | (1 << 5)
    mov cr0, eax
    fninit
    mov eax, 0x46415246             ; « FARF » : démarrage UEFI
    mov ecx, 0x100000
    jmp ecx
