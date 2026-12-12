/* link.ld - noyau C lié en 1 Mo ; il est stocké compressé et décompressé par loader.asm.
 * Les fichiers ext_*.c (bibliothèques d'images, de son et de vidéo) et mod_*.c (Photos, Lecteur)
 * forment un module à part,
 * lié en 2,5 Mo, rangé ailleurs sur le disque et chargé par le noyau au démarrage (ext.c). */
ENTRY(_start)
SECTIONS
{
    . = 0x100000;
    .text : { *(.entry) *(EXCLUDE_FILE(*ext_*.o *mod_*.o) .text*) }
    .rodata : { *(EXCLUDE_FILE(*ext_*.o *mod_*.o) .rodata*) }
    .data : { *(EXCLUDE_FILE(*ext_*.o *mod_*.o) .data*) }
    .bss : { _bss_start = .; *(EXCLUDE_FILE(*ext_*.o *mod_*.o) .bss*) *(EXCLUDE_FILE(*ext_*.o *mod_*.o) COMMON) _bss_end = .; }
    _kernel_end = .;
    . = 0x280000;
    _ext_start = .;
    .ext : { *ext_*.o(.text* .rodata* .data*) *mod_*.o(.text* .rodata* .data*) }
    _ext_bss = .;
    .extbss (NOLOAD) : { *ext_*.o(.bss* COMMON) *mod_*.o(.bss* COMMON) }
    _ext_end = .;
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
