; isr.asm - point d'entrée du noyau et routines d'interruption (32 bits)
[bits 32]
section .entry
global _start
extern kmain
_start:
    cli
    push ebx                        ; démarrage UEFI : eax = « FARF », ebx = informations du chargeur
    push eax
    call kmain
.h: hlt
    jmp .h

section .text
extern isr_dispatch
%macro ISR_NOERR 1
isr%1:
    push dword 0
    push dword %1
    jmp isr_common
%endmacro
%macro ISR_ERR 1
isr%1:
    push dword %1
    jmp isr_common
%endmacro

%assign i 0
%rep 48
%if i = 8 || (i >= 10 && i <= 14) || i = 17
    ISR_ERR i
%else
    ISR_NOERR i
%endif
%assign i i + 1
%endrep

isr_common:
    pushad
    push ds
    push es
    push fs
    push gs
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    cld
    push esp
    call isr_dispatch
    add esp, 4
    pop gs
    pop fs
    pop es
    pop ds
    popad
    add esp, 8
    iretd

section .rodata
global isr_table
isr_table:
%assign i 0
%rep 48
    dd isr %+ i
%assign i i + 1
%endrep
