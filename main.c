/* main.c - point d'entrée du noyau FarfaOS 2 */
#include "ui.h"
#include "version.h"
#include "usb.h"
#include "net.h"
void usb_prepare(void);
void usb_finish(int active);
int kbd_shift_held(void);
void pit_set(int fast);
extern u32 _bss_start, _bss_end;

/* journal sur le port série COM1 : sert aux tests automatiques (QEMU, GitHub) ; sans effet sans port série */
void serial_log(const char *s) {
    if (inb(0x3FD) == 0xFF) return;                 /* pas de port série */
    for (; *s; s++) {
        for (int k = 0; k < 10000 && !(inb(0x3FD) & 0x20); k++) ;
        outb(0x3F8, *s);
    }
}
void panic(const char *msg) {
    cli();
    serial_log("FARFAOS PANIQUE : "); serial_log(msg); serial_log("\n");
    if (bb && cur_vmode >= 0) {
        gfx_noclip();
        gfx_fill(0, 0, scr_w, scr_h, HEX(0x0067C0));
        gfx_text(&font_huge, 80, 80, HEX(0xFFFFFF), ":(");
        gfx_text(&font_big, 80, 150, HEX(0xFFFFFF), "FarfaOS a rencontr\xc3\xa9 un probl\xc3\xa8me et doit red\xc3\xa9marrer.");
        gfx_text(&font_ui, 80, 196, HEX(0xFFFFFF), "Code d'arr\xc3\xaat :");
        gfx_text(&font_uib, 180, 196, HEX(0xFFFFFF), msg);
        gfx_text(&font_ui, 80, 230, HEX(0xDDEEFF), "Appuyez sur le bouton d'alimentation pour red\xc3\xa9marrer.");
        video_present(0, 0, scr_w, scr_h);
    } else {
        volatile u16 *v = (u16 *)0xB8000;
        for (int i = 0; msg[i] && i < 80; i++) v[i] = 0x4F00 | (u8)msg[i];
    }
    for (;;) hlt();
}

/* ---------- types de fichiers ---------- */
int name_has_ext(const char *n, const char *ext) {
    int ln = strlen(n), le = strlen(ext);
    return ln > le && n[ln - le - 1] == '.' && !stricmp(n + ln - le, ext);
}
int file_icon(int e) {
    if (FE(e)->flags & FS_F_VOLUME) return bdisks[fatvols_disk(e)].writable_hint && !bdisks[fatvols_disk(e)].installed ? IC_USB : IC_DRIVE;
    if (FE(e)->flags & FS_F_DIR) { int k = user_dir_kind(e); return k >= 0 ? IC_F_DESK + k : IC_FOLDER; }
    if (is_image_name(FE(e)->name)) return IC_IMAGE;
    if (name_has_ext(FE(e)->name, "mpg") || name_has_ext(FE(e)->name, "mpeg")) return IC_VIDEO;
    if (is_media_name(FE(e)->name)) return IC_AUDIO;
    if (name_has_ext(FE(e)->name, "fapp")) return IC_APPS;
    if (name_has_ext(FE(e)->name, "lua")) return IC_LUA;
    if (name_has_ext(FE(e)->name, "pdf")) return IC_PDF;
    return IC_DOC;
}
const char *file_type(int e) {
    const char *n = FE(e)->name;
    if (FE(e)->flags & FS_F_VOLUME) {
        static char t[40];
        int dk = fatvols_disk(e);
        sprintf(t, "%s (FAT%d)%s", dk == 0 ? "Partition de FarfaOS" : bdisks[dk].writable_hint && !bdisks[dk].installed ? "Cl\xc3\xa9 USB" : "Disque", vfs_type(e),
                vfs_writable(e) ? "" : ", lecture seule");
        return t;
    }
    if (FE(e)->flags & FS_F_DIR) return "Dossier de fichiers";
    if (name_has_ext(n, "bmp")) return "Image BMP";
    if (name_has_ext(n, "jpg") || name_has_ext(n, "jpeg")) return "Image JPEG";
    if (name_has_ext(n, "png")) return "Image PNG";
    if (name_has_ext(n, "gif")) return "Image GIF";
    if (name_has_ext(n, "mp3")) return "Son MP3";
    if (name_has_ext(n, "wav")) return "Son WAV";
    if (name_has_ext(n, "mpg") || name_has_ext(n, "mpeg")) return "Vid\xc3\xa9o MPEG";
    if (name_has_ext(n, "txt")) return "Document texte";
    if (name_has_ext(n, "zip")) return "Dossier compress\xc3\xa9 (ZIP)";
    if (name_has_ext(n, "fapp")) return "Application FarfaOS";
    if (name_has_ext(n, "lua")) return "Programme Lua";
    if (name_has_ext(n, "pdf")) return "Document PDF";
    if (name_has_ext(n, "fdoc")) return "Document mis en forme";
    if (name_has_ext(n, "html") || name_has_ext(n, "htm")) return "Page web";
    return "Fichier";
}
int need_ext(void);
void shell_open(int e) {
    if (e < 0 || !FE(e)->name[0]) return;
    if (FE(e)->flags & FS_F_DIR) files_open(e);
    else if (is_image_name(FE(e)->name)) { if (need_ext()) photos_open(e); }
    else if (is_media_name(FE(e)->name)) { if (need_ext()) media_open(e); }
    else if (name_has_ext(FE(e)->name, "zip")) { if (need_ext()) zip_prompt(e); }
    else if (name_has_ext(FE(e)->name, "fapp")) { if (need_ext()) xapp_install_prompt(e); }   /* installer l'application */
    else if (name_has_ext(FE(e)->name, "lua")) { if (need_ext()) luaide_open(e); }            /* Atelier Lua */
    else if (name_has_ext(FE(e)->name, "pdf")) { if (need_ext()) pdfview_open(e); }          /* Lecteur PDF */
    else { int x = ext_ok ? xapp_for_file(e) : -1; if (x >= 0) xapp_run(x, e); else notepad_open(e); }
}
const char *file_opener(int e) {                 /* même aiguillage que shell_open() */
    if (e < 0 || !FE(e)->name[0]) return "";
    const char *n = FE(e)->name;
    if (FE(e)->flags & FS_F_DIR) return "Explorateur";
    if (is_image_name(n)) return "Photos";
    if (is_media_name(n)) return "Lecteur multim\xc3\xa9""dia";
    if (name_has_ext(n, "zip")) return "Explorateur (extraction)";
    if (name_has_ext(n, "fapp")) return "Applications (installation)";
    if (name_has_ext(n, "lua")) return "Atelier Lua";
    if (name_has_ext(n, "pdf")) return "Lecteur PDF";
    int x = ext_ok ? xapp_for_file(e) : -1;
    if (x >= 0 && xapp_label(x)) return xapp_label(x);
    return "Bloc-notes";
}
int is_image_name(const char *n) {
    return name_has_ext(n, "jpg") || name_has_ext(n, "jpeg") || name_has_ext(n, "png") || name_has_ext(n, "gif") || name_has_ext(n, "bmp");
}
int is_media_name(const char *n) {
    return name_has_ext(n, "mp3") || name_has_ext(n, "wav") || name_has_ext(n, "mpg") || name_has_ext(n, "mpeg");
}
int need_ext(void) {                     /* applications du module complémentaire */
    if (ext_ok) return 1;
    static char m[160];
    sprintf(m, "Cette application fait partie du module compl\xc3\xa9mentaire, qui n'a pas pu \xc3\xaatre charg\xc3\xa9 (%s).", ext_err);
    msgbox(NULL, "FarfaOS", m, MB_OK, NULL, NULL);
    return 0;
}

void app_launch(int app) {
    if (app >= APP_X0) { if (need_ext()) xapp_run(app - APP_X0, -1); return; }
    const char *m = app_moved(app);                 /* Calculatrice, Horloge, jeux : applications installables */
    if (m) {
        int x = need_ext() ? xapp_find(m) : -1;
        if (x >= 0) xapp_run(x, -1);
        else if (ext_ok) msgbox(NULL, "FarfaOS", "Cette application n'est pas install\xc3\xa9""e (voir l'application Applications).", MB_OK, NULL, NULL);
        return;
    }
    switch (app) {
    case APP_FILES: files_open(FS_ROOT); break;
    case APP_NOTEPAD: notepad_open(-1); break;
    case APP_TERM: term_open(); break;
    case APP_SETTINGS: settings_open(0); break;
    case APP_PAINT: paint_open(-1); break;
    case APP_TASKMGR: taskmgr_open(); break;
    case APP_CALENDAR: calendar_open(); break;
    case APP_WEB: if (need_ext()) web_open(NULL); break;
    case APP_MAIL: if (need_ext()) mail_open(); break;
    case APP_INSTALL: if (!bdisks[0].installed) install_open(); break;
    case APP_PHOTOS: if (need_ext()) photos_open(-1); break;
    case APP_MEDIA: if (need_ext()) media_open(-1); break;
    case APP_APPS: if (need_ext()) apps_open(); break;
    case APP_LUAIDE: if (need_ext()) luaide_open(-1); break;
    case APP_PDF: if (need_ext()) pdfview_open(-1); break;
    }
}

int uefi_detect(u32 magic, const void *info);
void uefi_memory(void);
void uefi_disks(void);
int video_init_gop(void);
void usb_poll(void);
static void boot_screen(const char *msg) {       /* UEFI : message pendant la recherche des disques */
    gfx_noclip();
    gfx_fill(0, 0, scr_w, scr_h, HEX(0x101826));
    int w = text_w(&font_title, msg);
    gfx_text(&font_title, (scr_w - w) / 2, scr_h / 2 - 12, HEX(0xFFFFFF), msg);
    video_present(0, 0, scr_w, scr_h);
}
static void kmain_uefi(void) {
    uefi_memory();
    paging_init();
    fonts_init();
    icons_init();
    if (!video_init_gop()) panic("Pas d'\xc3\xa9""cran graphique");
    kbd_init();
    sti();
    mouse_init();
    boot_screen(OS_REF " : recherche des disques...");
    uefi_disks();
    usb_prepare();
    usb_init();
    ahci_init();
    nvme_init();
    for (int i = 0; i < 100 && bdisks[0].gone; i++) { usb_poll(); mdelay(50); }   /* clé lente : 5 s au plus */
    usb_finish(usb_active);
    if (bdisks[0].gone) {
        boot_screen("Disque de d\xc3\xa9marrage introuvable (cl\xc3\xa9 USB, SATA ou NVMe).");
        extern char usb_logbuf[4096];               /* journal des pilotes, pour comprendre */
        const char *p = usb_logbuf; int y = scr_h / 2 + 30;
        char l[120];
        while (*p && y < scr_h - 20) {
            int n = 0;
            while (p[n] && p[n] != '\n' && n < 119) n++;
            memcpy(l, p, n); l[n] = 0;
            gfx_text(&font_sm, 40, y, HEX(0xA0B0C0), l);
            y += 16; p += n; if (*p == '\n') p++;
        }
        video_present(0, 0, scr_w, scr_h);
        for (;;) hlt();
    }
    cfg_load();
    if (!cfg_found) { cfg.w = scr_w; cfg.h = scr_h; }     /* premier démarrage : l'écran choisi par le chargeur */
    ext_load();
    fs_mount();
    net_init();
    audio_init();
    pit_set(1);
    vfs_mount_all();
    desktop_run();
}

void kmain(u32 magic, const void *info) {
    memset(&_bss_start, 0, (u32)&_bss_end - (u32)&_bss_start);
    int is_uefi = uefi_detect(magic, info);
    idt_init();
    if (is_uefi) { kmain_uefi(); return; }
    mem_detect();                       /* carte mémoire E820 (avant le tas) */
    heap_init();
    paging_init();
    fonts_init();
    icons_init();
    kbd_init();
    sti();
    mouse_init();
    disk_init();
    cfg_load();
    ext_load();                         /* bibliothèques d'images, de son et de vidéo */
    if (!video_init(cfg.w, cfg.h)) panic("Aucun mode VESA 16, 24 ou 32 bits disponible");
    cfg.w = scr_w; cfg.h = scr_h;
    fs_mount();
    /* Maj enfoncée au démarrage : pas de pilote USB (le BIOS garde la main, comme en 1.1) */
    int no_usb = (*(volatile u8 *)0x417 & 3) || kbd_shift_held();
    usb_prepare();                      /* repère la clé de démarrage avant de prendre l'USB au BIOS */
    if (no_usb) usb_log("pilote USB desactive (touche Maj au demarrage)");
    else usb_init();                    /* pilote USB : branchement à chaud */
    usb_finish(usb_active);
    net_init();                         /* cartes réseau (le DHCP démarre dans la boucle du bureau) */
    audio_init();                       /* carte son HD Audio */
    if (usb_active || net_present()) pit_set(1);   /* horloge à 182 Hz : USB et réseau plus réactifs */
    vfs_mount_all();                    /* volumes FAT des clés */
    desktop_run();
}
