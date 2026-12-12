/* app_mail.c - Courrier : lecture des messages (IMAP sur TLS) et envoi (SMTP sur TLS ou STARTTLS)
 *
 * Un compte, la boîte de réception (les 100 derniers messages). Les messages sont décodés
 * (MIME, quoted-printable, base64, UTF-8 et Latin-1, en-têtes =?...?=) ; un message seulement en HTML
 * est affiché en texte. Les pièces jointes peuvent être enregistrées. On écrit en texte brut (UTF-8).
 * Le texte est gardé en code interne (Latin-1, 0x80 = €), comme dans le reste de FarfaOS.
 * Attention : comme pour le navigateur, les certificats TLS des serveurs ne sont pas vérifiés. */
#include "ui.h"
#include "version.h"
#include "net.h"

#define CFGFILE "courrier.cfg"
#define MAXMSG 100
#define LIST_W 360
#define TOOL_H 48
#define STAT_H 26
#define ROW_H 58
#define MAXRAW (24 * 1024 * 1024)   /* taille d'un message, pièces jointes comprises */
#define MAXATT 16

/* ---------- compte ---------- */
static struct acct {
    char name[64], addr[96], user[96], pass[96];
    char imap[64], smtp[64];
    int iport, sport, save_pw;
} A;
static int acct_ok;                 /* compte configuré */
static char sess_pass[96];          /* mot de passe tapé pendant la session (non enregistré) */

/* ---------- messages ---------- */
struct msg { u32 uid, size; u8 seen; char from[64], subj[120], date[24]; };
struct att { char name[80]; u32 off, len; u8 b64, qp; };
static struct {
    struct window *win;
    struct msg *m; int nm, sel, top, hover, total;
    int busy, view;                 /* view : 0 boîte de réception, 1 réglages du compte */
    char status[160];
    /* message affiché */
    u8 *raw; u32 rawlen;
    char *text; u32 tlen;
    char h_from[160], h_to[200], h_date[64], h_subj[200], h_msgid[160], h_reply[120];
    struct att att[MAXATT]; int natt;
    u32 *lines; int nlines, lw, rscroll;   /* lignes du texte (début), pour une largeur */
    int hbtn, press, hatt;
    /* réglages */
    struct ledit f[7]; int ffocus, fsave, fhover;
} M;

/* ---------- utilitaires ---------- */
static int atoi(const char *s) { int v = 0; while (*s == ' ') s++; while (*s >= '0' && *s <= '9') v = v * 10 + *s++ - '0'; return v; }
static int snprintf(char *o, int max, const char *fmt, ...) {      /* tronqué à max - 1 caractères */
    static char t[4096];
    __builtin_va_list ap; __builtin_va_start(ap, fmt);
    int n = vsprintf(t, fmt, ap);
    __builtin_va_end(ap);
    strlcpy(o, t, max);
    return MIN(n, max - 1);
}
static int ieq(const char *a, const char *b, int n) {               /* comparaison sans casse sur n caractères */
    for (int i = 0; i < n; i++) { if (to_lower(a[i]) != to_lower(b[i])) return 0; if (!a[i]) return 1; }
    return 1;
}
static const char *ifind(const char *h, const char *n) {            /* recherche sans casse */
    int l = strlen(n);
    for (; *h; h++) if (ieq(h, n, l)) return h;
    return NULL;
}
static u32 to_cp(u32 u) {                                          /* Unicode -> code interne */
    if (u < 0x80 || (u >= 0xA0 && u < 0x100)) return u;
    if (u == 0x20AC) return 0x80;
    if (u == 0x2026) return 0x85;
    if (u == 0x2018 || u == 0x2019 || u == 0x201A) return '\'';
    if (u == 0x201C || u == 0x201D || u == 0x201E) return '"';
    if (u == 0x2013 || u == 0x2014 || u == 0x2212 || u == 0x2010) return '-';
    if (u == 0x2022) return 0xB7;
    if (u == 0x202F || u == 0x2009) return ' ';
    if (u == 0x0153) return 'o';
    if (u >= 0x100 && u < 0x180) return (u8)"AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs"[u - 0x100];
    if (u == 0x200B || u == 0xFEFF || u == 0x200D || u == 0x200C || u >= 0x1F000 || (u >= 0xFE00 && u <= 0xFE0F)) return 0;
    return '?';
}
static u32 utf8_cp(const u8 **s, const u8 *end) {
    const u8 *p = *s; u32 c = *p;
    if (c < 0x80 || p + 1 >= end) { *s += 1; return c; }
    if ((c & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) { *s += 2; return ((c & 0x1F) << 6) | (p[1] & 0x3F); }
    if ((c & 0xF0) == 0xE0 && p + 2 < end && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) { *s += 3; return ((c & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); }
    if ((c & 0xF8) == 0xF0 && p + 3 < end && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) { *s += 4; return 0x1F600; }
    *s += 1; return c;
}
/* octets dans un jeu de caractères -> code interne ; renvoie la longueur écrite */
enum { CS_UTF8, CS_L1, CS_L9, CS_1252, CS_OTHER };
static int charset_of(const char *cs) {
    if (!cs[0] || ieq(cs, "utf-8", 5) || ieq(cs, "utf8", 4) || ieq(cs, "us-ascii", 8)) return CS_UTF8;
    if (ieq(cs, "iso-8859-15", 11) || ieq(cs, "latin9", 6)) return CS_L9;
    if (ieq(cs, "iso-8859-1", 10) || ieq(cs, "latin1", 6) || ieq(cs, "iso8859-1", 9)) return CS_L1;
    if (ieq(cs, "windows-1252", 12) || ieq(cs, "cp1252", 6)) return CS_1252;
    return CS_UTF8;
}
static int conv(const u8 *s, int n, int cs, char *o, int max) {
    int k = 0;
    const u8 *p = s, *end = s + n;
    while (p < end && k < max - 3) {
        u32 u;
        if (cs == CS_UTF8) u = utf8_cp(&p, end);
        else { u = *p++; if (cs == CS_L9 && u == 0xA4) u = 0x20AC; if (cs == CS_1252 && u >= 0x80 && u < 0xA0) u = u == 0x80 ? 0x20AC : u == 0x85 ? 0x2026 : u == 0x92 || u == 0x91 ? 0x2019 : u == 0x93 || u == 0x94 ? 0x201C : u == 0x96 || u == 0x97 ? 0x2013 : u == 0x9C ? 0x153 : '?'; }
        if (u == 0x153) { o[k++] = 'o'; o[k++] = 'e'; continue; }
        if (u == '\r') continue;
        u32 c = to_cp(u);
        if (c) o[k++] = c;
    }
    o[k] = 0;
    return k;
}
static int b64v(u8 c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}
static int b64_dec(const u8 *s, int n, u8 *o) {
    u32 acc = 0; int bits = 0, k = 0;
    for (int i = 0; i < n; i++) {
        if (s[i] == '=') break;
        int v = b64v(s[i]); if (v < 0) continue;
        acc = acc << 6 | v; bits += 6;
        if (bits >= 8) { bits -= 8; o[k++] = acc >> bits; }
    }
    return k;
}
static int b64_enc(const u8 *s, int n, char *o) {
    static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int k = 0;
    for (int i = 0; i < n; i += 3) {
        u32 v = s[i] << 16 | (i + 1 < n ? s[i + 1] << 8 : 0) | (i + 2 < n ? s[i + 2] : 0);
        o[k++] = t[v >> 18]; o[k++] = t[(v >> 12) & 63];
        o[k++] = i + 1 < n ? t[(v >> 6) & 63] : '='; o[k++] = i + 2 < n ? t[v & 63] : '=';
    }
    o[k] = 0;
    return k;
}
static int hexv(u8 c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }
static int qp_dec(const u8 *s, int n, u8 *o, int hdr) {           /* hdr : « _ » vaut une espace (en-têtes) */
    int k = 0;
    for (int i = 0; i < n; i++) {
        if (s[i] == '=' && i + 2 < n && hexv(s[i + 1]) >= 0 && hexv(s[i + 2]) >= 0) { o[k++] = hexv(s[i + 1]) * 16 + hexv(s[i + 2]); i += 2; }
        else if (s[i] == '=' && i + 1 < n && (s[i + 1] == '\r' || s[i + 1] == '\n')) { i++; if (s[i] == '\r' && i + 1 < n && s[i + 1] == '\n') i++; }   /* coupure douce */
        else if (hdr && s[i] == '_') o[k++] = ' ';
        else o[k++] = s[i];
    }
    return k;
}
/* en-tête avec mots codés =?charset?B|Q?...?= -> code interne */
static void hdr_decode(const char *s, char *o, int max) {
    int k = 0, last_enc = 0;
    while (*s && k < max - 2) {
        if (s[0] == '=' && s[1] == '?') {
            const char *cs = s + 2, *q1 = cs; while (*q1 && *q1 != '?') q1++;
            if (*q1 && (q1[1] == 'B' || q1[1] == 'b' || q1[1] == 'Q' || q1[1] == 'q') && q1[2] == '?') {
                const char *d = q1 + 3, *e = d; while (*e && !(e[0] == '?' && e[1] == '=')) e++;
                if (*e) {
                    char csn[24]; int cl = MIN(q1 - cs, 23); memcpy(csn, cs, cl); csn[cl] = 0;
                    for (char *p = csn; *p; p++) if (*p == '*') *p = 0;   /* charset*lang */
                    u8 tmp[600]; int tl = MIN(e - d, 590);
                    int n = (q1[1] | 32) == 'b' ? b64_dec((const u8 *)d, tl, tmp) : qp_dec((const u8 *)d, tl, tmp, 1);
                    k += conv(tmp, n, charset_of(csn), o + k, max - k);
                    s = e + 2; last_enc = 1;
                    continue;
                }
            }
        }
        if (last_enc && (*s == ' ' || *s == '\t')) {                /* espaces entre deux mots codés : ignorées */
            const char *t = s; while (*t == ' ' || *t == '\t') t++;
            if (t[0] == '=' && t[1] == '?') { s = t; continue; }
        }
        last_enc = 0;
        const u8 *p = (const u8 *)s;
        if (*p >= 0x80) { const u8 *q = p; u32 u = utf8_cp(&q, p + 4); u32 c = to_cp(u); if (c) o[k++] = c; s = (const char *)q; continue; }
        o[k++] = *s++;
    }
    o[k] = 0;
}
/* « Nom <adresse> » -> nom (ou adresse) */
static void short_from(const char *f, char *o, int max) {
    char t[160]; int n = 0;
    const char *lt = f; while (*lt && *lt != '<') lt++;
    if (*lt && lt > f) { for (const char *p = f; p < lt && n < 159; p++) if (*p != '"') t[n++] = *p; }
    else if (*lt) { for (const char *p = lt + 1; *p && *p != '>' && n < 159; p++) t[n++] = *p; }
    else for (const char *p = f; *p && n < 159; p++) t[n++] = *p;
    t[n] = 0;
    while (n && t[n - 1] == ' ') t[--n] = 0;
    const char *b = t; while (*b == ' ') b++;
    strlcpy(o, b[0] ? b : f, max);
}
static void email_of(const char *f, char *o, int max) {               /* adresse seule */
    const char *lt = f; while (*lt && *lt != '<') lt++;
    if (*lt) { int n = 0; for (const char *p = lt + 1; *p && *p != '>' && n < max - 1; p++) o[n++] = *p; o[n] = 0; }
    else { while (*f == ' ') f++; strlcpy(o, f, max); }
}
static const char *mois[12] = { "janv.", "f\xe9v.", "mars", "avr.", "mai", "juin", "juil.", "ao\xfbt", "sept.", "oct.", "nov.", "d\xe9""c." };
static void short_date(const char *d, char *o) {                    /* « Sat, 12 Dec 2026 11:43:00 +0100 » */
    static const char *en[12] = { "jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec" };
    const char *p = d; while (*p && !(*p >= '0' && *p <= '9')) p++;
    int day = 0; while (*p >= '0' && *p <= '9') day = day * 10 + *p++ - '0';
    while (*p == ' ') p++;
    int mo = -1; for (int i = 0; i < 12; i++) if (ieq(p, en[i], 3)) mo = i;
    while (*p && *p != ' ') p++;
    while (*p == ' ') p++;
    int y = 0; while (*p >= '0' && *p <= '9') y = y * 10 + *p++ - '0';
    while (*p == ' ') p++;
    int h = 0, mi = 0; while (*p >= '0' && *p <= '9') h = h * 10 + *p++ - '0';
    if (*p == ':') { p++; while (*p >= '0' && *p <= '9') mi = mi * 10 + *p++ - '0'; }
    if (mo < 0 || !day) { strlcpy(o, d, 24); return; }
    struct datetime t; rtc_read(&t);
    if (t.year == y && t.month == mo + 1 && t.day == day) sprintf(o, "%02d:%02d", h, mi);
    else if (t.year == y) sprintf(o, "%d %s", day, mois[mo]);
    else sprintf(o, "%02d/%02d/%04d", day, mo + 1, y);
}

/* ---------- configuration du compte (fichier caché) ---------- */
static void cfg_load_acct(void) {
    memset(&A, 0, sizeof A); acct_ok = 0;
    int e = fs_find(FS_ROOT, CFGFILE);
    if (e < 0) return;
    char *buf = kalloc_try(4096);
    if (!buf) return;
    int n = fs_read(e, (u8 *)buf, 4000); if (n < 0) n = 0; buf[n] = 0;
    for (char *p = buf; *p; ) {
        char *q = p; while (*q && *q != '\n') q++;
        char c = *q; *q = 0;
        char *eq = p; while (*eq && *eq != '=') eq++;
        if (*eq) {
            *eq = 0; const char *v = eq + 1;
            if (!strcmp(p, "nom")) strlcpy(A.name, v, sizeof A.name);
            else if (!strcmp(p, "adresse")) strlcpy(A.addr, v, sizeof A.addr);
            else if (!strcmp(p, "utilisateur")) strlcpy(A.user, v, sizeof A.user);
            else if (!strcmp(p, "motdepasse")) { int k = b64_dec((const u8 *)v, strlen(v), (u8 *)A.pass); A.pass[MIN(k, 95)] = 0; A.save_pw = 1; }
            else if (!strcmp(p, "imap")) strlcpy(A.imap, v, sizeof A.imap);
            else if (!strcmp(p, "smtp")) strlcpy(A.smtp, v, sizeof A.smtp);
            else if (!strcmp(p, "port_imap")) A.iport = atoi(v);
            else if (!strcmp(p, "port_smtp")) A.sport = atoi(v);
        }
        *q = c; p = *q ? q + 1 : q;
    }
    kfree(buf);
    acct_ok = A.addr[0] && A.imap[0] && A.smtp[0];
}
static int cfg_save_acct(void) {
    char buf[1024], pw[140] = "";
    if (A.save_pw && A.pass[0]) b64_enc((const u8 *)A.pass, strlen(A.pass), pw);   /* base64 : pas lisible d'un coup d'œil, mais pas chiffré */
    int n = sprintf(buf, "nom=%s\nadresse=%s\nutilisateur=%s\nimap=%s\nport_imap=%d\nsmtp=%s\nport_smtp=%d\n",
                    A.name, A.addr, A.user, A.imap, A.iport, A.smtp, A.sport);
    if (pw[0]) n += sprintf(buf + n, "motdepasse=%s\n", pw);
    int e = fs_write(FS_ROOT, CFGFILE, (u8 *)buf, n);
    if (e < 0) { msgbox(M.win, "Courrier", fs_errmsg(fs_err), MB_OK, NULL, NULL); return 0; }
    if (!(fs_dir[e].flags & FS_F_HIDDEN)) fs_set_hidden(e, 1);
    return 1;
}
/* serveurs connus d'après le domaine de l'adresse */
static const struct { const char *dom, *imap, *smtp; int sport; } presets[] = {
    { "gmail.com", "imap.gmail.com", "smtp.gmail.com", 465 },
    { "googlemail.com", "imap.gmail.com", "smtp.gmail.com", 465 },
    { "outlook.com", "outlook.office365.com", "smtp-mail.outlook.com", 587 },
    { "outlook.fr", "outlook.office365.com", "smtp-mail.outlook.com", 587 },
    { "hotmail.com", "outlook.office365.com", "smtp-mail.outlook.com", 587 },
    { "hotmail.fr", "outlook.office365.com", "smtp-mail.outlook.com", 587 },
    { "live.fr", "outlook.office365.com", "smtp-mail.outlook.com", 587 },
    { "live.com", "outlook.office365.com", "smtp-mail.outlook.com", 587 },
    { "yahoo.com", "imap.mail.yahoo.com", "smtp.mail.yahoo.com", 465 },
    { "yahoo.fr", "imap.mail.yahoo.com", "smtp.mail.yahoo.com", 465 },
    { "orange.fr", "imap.orange.fr", "smtp.orange.fr", 465 },
    { "wanadoo.fr", "imap.orange.fr", "smtp.orange.fr", 465 },
    { "free.fr", "imap.free.fr", "smtp.free.fr", 465 },
    { "sfr.fr", "imap.sfr.fr", "smtp.sfr.fr", 465 },
    { "neuf.fr", "imap.sfr.fr", "smtp.sfr.fr", 465 },
    { "laposte.net", "imap.laposte.net", "smtp.laposte.net", 465 },
    { "gmx.fr", "imap.gmx.net", "mail.gmx.net", 465 },
    { "gmx.com", "imap.gmx.net", "mail.gmx.net", 465 },
    { "icloud.com", "imap.mail.me.com", "smtp.mail.me.com", 587 },
    { "proton.me", "127.0.0.1", "127.0.0.1", 1025 },
};
static void guess_servers(void) {
    const char *at = M.f[1].buf; while (*at && *at != '@') at++;
    if (!*at || !at[1]) return;
    const char *dom = at + 1;
    for (unsigned i = 0; i < sizeof presets / sizeof presets[0]; i++)
        if (!stricmp(dom, presets[i].dom)) {
            ledit_set(&M.f[3], presets[i].imap); ledit_set(&M.f[4], "993");
            ledit_set(&M.f[5], presets[i].smtp); char p[8]; sprintf(p, "%d", presets[i].sport); ledit_set(&M.f[6], p);
            return;
        }
    char h[80];
    if (!M.f[3].len) { sprintf(h, "imap.%.60s", dom); ledit_set(&M.f[3], h); ledit_set(&M.f[4], "993"); }
    if (!M.f[5].len) { sprintf(h, "smtp.%.60s", dom); ledit_set(&M.f[5], h); ledit_set(&M.f[6], "465"); }
}

/* ---------- connexion ---------- */
static struct stream is = { -1, NULL };      /* IMAP, gardée ouverte */
static int itag;
static struct { u8 buf[4096]; int pos, len; } rb;
static void status(const char *s) { strlcpy(M.status, s, sizeof M.status); if (M.win) { win_invalidate(M.win); wm_flush(); } }
static int rd_byte(struct stream *s) {
    if (rb.pos >= rb.len) {
        int n = stream_recv(s, rb.buf, sizeof rb.buf, 30000);
        if (n <= 0) return -1;
        rb.pos = 0; rb.len = n;
    }
    return rb.buf[rb.pos++];
}
static int rd_line(struct stream *s, char *l, int max) {           /* ligne sans CRLF ; -1 si coupé */
    int n = 0, c;
    while ((c = rd_byte(s)) >= 0 && c != '\n') if (c != '\r' && n < max - 1) l[n++] = c;
    l[n] = 0;
    return c < 0 ? -1 : n;
}
static int open_conn(struct stream *s, const char *host, int port, int starttls, char *err) {
    s->tcp = -1; s->tls = NULL; rb.pos = rb.len = 0;
    if (!net_ready()) { strcpy(err, "Pas de connexion r\xc3\xa9seau."); return -1; }
    u32 ip;
    if (dns_resolve(host, &ip) < 0) { sprintf(err, "Serveur \xc2\xab %.50s \xc2\xbb introuvable.", host); return -1; }
    int c = tcp_connect(ip, port, 15000);
    if (c < 0) { sprintf(err, "Le serveur %.50s ne r\xc3\xa9pond pas (port %d).", host, port); return -1; }
    s->tcp = c;
    if (!starttls) {
        s->tls = tls_open(c, host, err, 96);
        if (!s->tls) { tcp_close(c); s->tcp = -1; return -1; }
    }
    return 0;
}

/* --- IMAP --- */
/* commande IMAP ; cb reçoit chaque réponse « * ... » (texte sans littéral) et son littéral éventuel */
static char *lit; static u32 lit_len, lit_cap;
static int imap_cmd(const char *cmd, void (*cb)(const char *line, const u8 *lit, u32 n), char *err) {
    char tag[8]; sprintf(tag, "F%03d", ++itag % 1000);
    static char req[600];
    int rl = sprintf(req, "%s %s\r\n", tag, cmd);
    if (stream_send(&is, req, rl) < 0) { strcpy(err, "Connexion au serveur perdue."); return -1; }
    static char line[2048], full[4096];
    for (;;) {
        int fl = 0; lit_len = 0; full[0] = 0;
        int have_lit = 0;
        for (;;) {
            int n = rd_line(&is, line, sizeof line);
            if (n < 0) { strcpy(err, "Connexion au serveur perdue."); return -1; }
            int l = strlen(line);
            u32 ln = 0;
            if (l > 2 && line[l - 1] == '}') {                       /* littéral {n} */
                int k = l - 2; while (k > 0 && line[k] >= '0' && line[k] <= '9') k--;
                if (line[k] == '{') { for (int j = k + 1; j < l - 1; j++) ln = ln * 10 + line[j] - '0'; line[k] = 0; l = k; }
            }
            if (fl + l < (int)sizeof full - 1) { memcpy(full + fl, line, l); fl += l; full[fl] = 0; }
            if (!ln) break;
            /* lit le littéral (le premier est gardé) */
            u8 *dst = NULL;
            if (!have_lit) {
                if (ln > MAXRAW) { strcpy(err, "Message trop grand."); return -1; }
                if (ln + 1 > lit_cap) { kfree(lit); lit_cap = ln + 4096; lit = kalloc_try(lit_cap); if (!lit) { lit_cap = 0; strcpy(err, "M\xc3\xa9moire insuffisante."); return -1; } }
                dst = (u8 *)lit; have_lit = 1;
            }
            for (u32 i = 0; i < ln; i++) {
                int c = rd_byte(&is);
                if (c < 0) { strcpy(err, "Connexion au serveur perdue."); return -1; }
                if (dst) dst[i] = c;
                if (dst && (i & 0xFFFF) == 0 && ln > 200000) { char s[80]; sprintf(s, "T\xc3\xa9l\xc3\xa9""chargement... %u Ko sur %u", i / 1024, ln / 1024); status(s); }
            }
            if (dst) { lit_len = ln; lit[ln] = 0; }
        }
        if (!strncmp(full, tag, strlen(tag))) {
            const char *r = full + strlen(tag) + 1;
            if (!strncmp(r, "OK", 2)) return 0;
            strlcpy(err, r[0] && r[1] && r[2] ? r + 3 : r, 96);
            if (!err[0]) strcpy(err, "Refus\xc3\xa9 par le serveur.");
            return -1;
        }
        if (full[0] == '*' && cb) cb(full, (const u8 *)lit, lit_len);
    }
}
static void imap_close(void) { if (is.tcp >= 0 || is.tls) stream_close(&is); is.tcp = -1; is.tls = NULL; }
static void q_append(char *o, const char *s) {                      /* chaîne IMAP entre guillemets */
    int n = strlen(o); o[n++] = '"';
    for (; *s && n < 280; s++) { if (*s == '"' || *s == '\\') o[n++] = '\\'; o[n++] = *s; }
    o[n++] = '"'; o[n] = 0;
}
static int is_google(void) { return ifind(A.imap, "gmail") || ifind(A.imap, "google"); }
static void strip_spaces(char *p) {                                 /* mots de passe d'application Google : « abcd efgh ijkl mnop » */
    char *o = p; for (; *p; p++) if (*p != ' ') *o++ = *p; *o = 0;
}
static int auth_failed;
static const char *password(void) { return A.pass[0] ? A.pass : sess_pass; }
static int exists_n;
static void on_select(const char *l, const u8 *lt, u32 n) {
    (void)lt; (void)n;
    const char *p = l + 2; int v = 0;
    while (*p >= '0' && *p <= '9') v = v * 10 + *p++ - '0';
    if (!strncmp(p, " EXISTS", 7)) exists_n = v;
}
static int imap_connect(char *err) {
    if (is.tcp >= 0) return 0;
    status("Connexion au serveur de courrier...");
    if (open_conn(&is, A.imap, A.iport, 0, err) < 0) return -1;
    char l[512];
    if (rd_line(&is, l, sizeof l) < 0 || strncmp(l, "* OK", 4)) { imap_close(); strcpy(err, "R\xc3\xa9ponse inattendue du serveur IMAP."); return -1; }
    status("Identification...");
    char c[600] = "LOGIN ";
    q_append(c, A.user[0] ? A.user : A.addr); strlcat(c, " ", sizeof c); q_append(c, password());
    if (imap_cmd(c, NULL, err) < 0) {
        imap_close();
        char e2[96]; strlcpy(e2, err, sizeof e2);
        sprintf(err, "Identification refus\xc3\xa9""e : %.70s", e2);
        auth_failed = 1;
        if (!A.save_pw) sess_pass[0] = 0;
        return -1;
    }
    exists_n = 0;
    if (imap_cmd("SELECT INBOX", on_select, err) < 0) { imap_close(); return -1; }
    return 0;
}
/* « * 12 FETCH (UID 345 FLAGS (\Seen) RFC822.SIZE 99 BODY[HEADER.FIELDS (...)] » + en-têtes */
static void hdr_field(const char *h, u32 n, const char *name, char *o, int max) {   /* champ d'en-tête (déplié) */
    o[0] = 0;
    int nl = strlen(name);
    for (u32 i = 0; i < n; i++) {
        if ((i == 0 || h[i - 1] == '\n') && i + nl < n && ieq(h + i, name, nl) && h[i + nl] == ':') {
            u32 j = i + nl + 1; int k = 0;
            while (j < n && (h[j] == ' ' || h[j] == '\t')) j++;
            while (j < n && k < max - 1) {
                if (h[j] == '\r') { j++; continue; }
                if (h[j] == '\n') { if (j + 1 < n && (h[j + 1] == ' ' || h[j + 1] == '\t')) { j++; while (j < n && (h[j] == ' ' || h[j] == '\t')) j++; o[k++] = ' '; continue; } break; }
                o[k++] = h[j++];
            }
            o[k] = 0;
            return;
        }
        if (h[i] == '\n' && i + 2 < n && (h[i + 1] == '\n' || (h[i + 1] == '\r' && h[i + 2] == '\n'))) return;   /* fin des en-têtes */
    }
}
static int num_after(const char *l, const char *key) {
    const char *p = strstr(l, key);
    if (!p) return -1;
    p += strlen(key); u32 v = 0;
    while (*p >= '0' && *p <= '9') v = v * 10 + *p++ - '0';
    return v;
}
static void on_fetch_list(const char *l, const u8 *lt, u32 n) {
    if (!strstr(l, "FETCH") || M.nm >= MAXMSG) return;
    struct msg *m = &M.m[M.nm];
    memset(m, 0, sizeof *m);
    int uid = num_after(l, "UID ");
    if (uid < 0) return;
    m->uid = uid;
    int sz = num_after(l, "RFC822.SIZE "); m->size = sz < 0 ? 0 : sz;
    const char *fl = strstr(l, "FLAGS (");
    m->seen = fl && strstr(fl, "\\Seen") && (!strstr(fl, ")") || strstr(fl, "\\Seen") < strstr(fl, ")"));
    char t[400], d[400];
    hdr_field((const char *)lt, n, "From", t, sizeof t); hdr_decode(t, d, sizeof d); short_from(d, m->from, sizeof m->from);
    hdr_field((const char *)lt, n, "Subject", t, sizeof t); hdr_decode(t, m->subj, sizeof m->subj);
    if (!m->subj[0]) strcpy(m->subj, "(sans objet)");
    hdr_field((const char *)lt, n, "Date", t, sizeof t); short_date(t, m->date);
    M.nm++;
}
static void free_view(void) {
    kfree(M.raw); M.raw = NULL; M.rawlen = 0;
    kfree(M.text); M.text = NULL; M.tlen = 0;
    kfree(M.lines); M.lines = NULL; M.nlines = 0; M.lw = 0; M.rscroll = 0;
    M.natt = 0; M.h_from[0] = M.h_to[0] = M.h_date[0] = M.h_subj[0] = M.h_msgid[0] = M.h_reply[0] = 0;
}
static void ask_password(void (*then)(void));
static void refresh_now(void);
static void refresh(void) {
    if (M.busy) return;
    if (!acct_ok) { M.view = 1; win_invalidate(M.win); return; }
    if (!password()[0]) { ask_password(refresh_now); return; }
    refresh_now();
}
static void settings_show(void);
static void refresh_now(void) {
    char err[100];
    M.busy = 1; auth_failed = 0;
    for (int tries = 0; tries < 2; tries++) {
        if (imap_connect(err) < 0) break;
        exists_n = -1;
        if (imap_cmd("NOOP", on_select, err) < 0) { imap_close(); continue; }   /* connexion encore vivante ? */
        if (exists_n < 0) { if (imap_cmd("SELECT INBOX", on_select, err) < 0) { imap_close(); continue; } }
        status("Lecture de la liste des messages...");
        u32 keep = M.sel >= 0 && M.sel < M.nm ? M.m[M.sel].uid : 0;
        M.nm = 0;
        if (exists_n > 0) {
            char c[160];
            sprintf(c, "FETCH %d:%d (UID FLAGS RFC822.SIZE BODY.PEEK[HEADER.FIELDS (FROM SUBJECT DATE)])", MAX(1, exists_n - MAXMSG + 1), exists_n);
            if (imap_cmd(c, on_fetch_list, err) < 0) { imap_close(); continue; }
        }
        /* plus récent en haut */
        for (int i = 0; i < M.nm / 2; i++) { struct msg t = M.m[i]; M.m[i] = M.m[M.nm - 1 - i]; M.m[M.nm - 1 - i] = t; }
        M.total = exists_n;
        M.sel = -1;
        for (int i = 0; i < M.nm; i++) if (M.m[i].uid == keep) M.sel = i;
        int unread = 0; for (int i = 0; i < M.nm; i++) if (!M.m[i].seen) unread++;
        if (!M.nm) strcpy(M.status, "Aucun message dans la bo\xc3\xaete de r\xc3\xa9""ception");
        else sprintf(M.status, "%d message%s, %d non lu%s", M.total, M.total > 1 ? "s" : "", unread, unread > 1 ? "s" : "");
        M.busy = 0;
        if (M.win) win_invalidate(M.win);
        return;
    }
    M.busy = 0;
    status(err);
    if (auth_failed && is_google())
        msgbox(M.win, "Gmail refuse l'identification",
               "Gmail refuse le mot de passe habituel : il faut un mot de passe d'application.\n"
               "1. Activez la validation en deux \xc3\xa9tapes (myaccount.google.com/security).\n"
               "2. Cr\xc3\xa9""ez un mot de passe d'application : myaccount.google.com/apppasswords\n"
               "3. Tapez ses 16 lettres ici comme mot de passe.", MB_OK, NULL, NULL);
    else msgbox(M.win, "Courrier", err, MB_OK, NULL, NULL);
    if (auth_failed) settings_show();
}

/* ---------- lecture d'un message (MIME) ---------- */
static u32 tcap;
static void out_text(const char *s, int n) {
    if (M.tlen + n + 2 > tcap) {
        u32 nc = MAX(tcap * 2, M.tlen + n + 4096);
        char *t = kalloc_try(nc); if (!t) return;
        if (M.text) { memcpy(t, M.text, M.tlen); kfree(M.text); }
        M.text = t; tcap = nc;
    }
    memcpy(M.text + M.tlen, s, n); M.tlen += n; M.text[M.tlen] = 0;
}
static void param(const char *h, const char *name, char *o, int max) {   /* charset=..., boundary="..." */
    o[0] = 0;
    const char *p = h; int nl = strlen(name);
    while ((p = ifind(p, name))) {
        if ((p == h || p[-1] == ';' || p[-1] == ' ' || p[-1] == '\t') && p[nl] == '=') {
            p += nl + 1; int k = 0;
            if (*p == '"') { p++; while (*p && *p != '"' && k < max - 1) o[k++] = *p++; }
            else while (*p && *p != ';' && *p != ' ' && k < max - 1) o[k++] = *p++;
            o[k] = 0; return;
        }
        p += nl;
    }
}
/* HTML -> texte (pour les messages sans partie texte) */
static void html_text(const u8 *s, u32 n, int cs) {
    char *o = kalloc_try(n + 16); if (!o) return;
    u32 k = 0; int skip = 0, sp = 0;
    for (u32 i = 0; i < n; ) {
        if (s[i] == '<') {
            u32 j = i + 1; int cl = s[j] == '/'; if (cl) j++;
            char t[12]; int tl = 0;
            while (j < n && tl < 11 && ((s[j] | 32) >= 'a' && (s[j] | 32) <= 'z')) t[tl++] = s[j++] | 32;
            t[tl] = 0;
            while (j < n && s[j] != '>') j++;
            if (!strcmp(t, "style") || !strcmp(t, "script") || !strcmp(t, "head") || !strcmp(t, "title")) skip = !cl;
            else if (!strcmp(t, "br") || !strcmp(t, "p") || !strcmp(t, "div") || !strcmp(t, "tr") || !strcmp(t, "li") || !strcmp(t, "table") ||
                     (t[0] == 'h' && t[1] >= '1' && t[1] <= '6' && !t[2])) {
                if (k && o[k - 1] != '\n') o[k++] = '\n';
                if (!strcmp(t, "p") && cl) o[k++] = '\n';
                if (!strcmp(t, "li") && !cl) { o[k++] = '-'; o[k++] = ' '; }
                sp = 0;
            }
            i = j + 1; continue;
        }
        if (skip) { i++; continue; }
        if (s[i] == '&') {
            u32 j = i + 1; char e[10]; int el = 0;
            while (j < n && el < 9 && s[j] != ';' && s[j] != ' ' && s[j] != '<') e[el++] = s[j++];
            e[el] = 0;
            u32 u = 0;
            if (j < n && s[j] == ';') {
                if (e[0] == '#') { const char *p = e + 1; int hx = *p == 'x' || *p == 'X'; if (hx) p++; for (; *p; p++) u = hx ? u * 16 + hexv(*p) : u * 10 + *p - '0'; }
                else if (!strcmp(e, "amp")) u = '&'; else if (!strcmp(e, "lt")) u = '<'; else if (!strcmp(e, "gt")) u = '>';
                else if (!strcmp(e, "nbsp")) u = ' '; else if (!strcmp(e, "quot")) u = '"'; else if (!strcmp(e, "eacute")) u = 0xE9;
                else if (!strcmp(e, "egrave")) u = 0xE8; else if (!strcmp(e, "agrave")) u = 0xE0; else if (!strcmp(e, "ccedil")) u = 0xE7;
                else if (!strcmp(e, "euro")) u = 0x20AC; else if (!strcmp(e, "rsquo")) u = '\''; else if (!strcmp(e, "hellip")) u = 0x2026;
            }
            if (u) { u32 c = to_cp(u); if (c) { if (c == ' ') { if (!sp && k && o[k - 1] != '\n') { o[k++] = ' '; sp = 1; } } else { o[k++] = c; sp = 0; } } i = j + 1; continue; }
        }
        u8 c = s[i];
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') { if (!sp && k && o[k - 1] != '\n') { o[k++] = ' '; sp = 1; } i++; continue; }
        sp = 0;
        if (c >= 0x80 && cs == CS_UTF8) { const u8 *p = s + i; u32 u = utf8_cp(&p, s + n); i = p - s; u32 cc = to_cp(u); if (cc) o[k++] = cc; continue; }
        if (c >= 0x80 && cs == CS_L9 && c == 0xA4) c = 0x80;
        o[k++] = c; i++;
    }
    /* au plus deux lignes vides de suite */
    u32 w = 0; int nlc = 0;
    for (u32 i = 0; i < k; i++) { if (o[i] == '\n') { if (++nlc > 2) continue; } else if (o[i] != ' ' || nlc == 0) nlc = 0; o[w++] = o[i]; }
    out_text(o, w);
    kfree(o);
}
/* une partie : texte (gardée si pas encore de texte), ou pièce jointe */
static int got_text, got_html_part;
static u32 html_off, html_len; static u8 html_enc, html_cs;
static void part(u32 off, u32 len, int depth);
static void body_part(const char *ctype, const char *cte, const char *disp, u32 boff, u32 blen, int depth) {
    char cs[40], bnd[90], fname[100];
    param(ctype, "charset", cs, sizeof cs);
    int enc = ieq(cte, "base64", 6) ? 1 : ieq(cte, "quoted-printable", 16) ? 2 : 0;
    if (ieq(ctype, "multipart/", 10)) {
        param(ctype, "boundary", bnd, sizeof bnd);
        if (!bnd[0] || depth > 6) return;
        char dl[96]; sprintf(dl, "--%s", bnd); int dll = strlen(dl);
        const u8 *r = M.raw; u32 p = boff, end = boff + blen, start = 0; int in = 0;
        while (p < end) {
            u32 q = p; while (q < end && r[q] != '\n') q++;
            if (q - p >= (u32)dll && !memcmp(r + p, dl, dll)) {
                if (in) { u32 e = p; if (e > start && r[e - 1] == '\n') e--; if (e > start && r[e - 1] == '\r') e--; part(start, e - start, depth + 1); }
                if (q - p >= (u32)dll + 2 && r[p + dll] == '-' && r[p + dll + 1] == '-') return;
                in = 1; start = q + 1;
            }
            p = q + 1;
        }
        if (in && start < end) part(start, end - start, depth + 1);
        return;
    }
    param(disp, "filename", fname, sizeof fname);
    if (!fname[0]) param(ctype, "name", fname, sizeof fname);
    if (!fname[0]) { char t[100]; param(disp, "filename*", t, sizeof t); if (t[0]) { const char *a = t; for (const char *p = t; *p; p++) if (*p == '\'') a = p + 1; u8 d[100]; int n = qp_dec((const u8 *)a, strlen(a), d, 0); (void)n; strlcpy(fname, a, sizeof fname); } }
    int is_text = (!ctype[0] || ieq(ctype, "text/plain", 10)) && !ieq(disp, "attachment", 10);
    int is_html = ieq(ctype, "text/html", 9) && !ieq(disp, "attachment", 10);
    if (is_text && !got_text) {
        got_text = 1;
        u8 *d = kalloc_try(blen + 4); if (!d) return;
        u32 n = enc == 1 ? (u32)b64_dec(M.raw + boff, blen, d) : enc == 2 ? (u32)qp_dec(M.raw + boff, blen, d, 0) : (memcpy(d, M.raw + boff, blen), blen);
        char *o = kalloc_try(n * 2 + 8); if (!o) { kfree(d); return; }
        int k = conv(d, n, charset_of(cs), o, n * 2 + 8);
        out_text(o, k);
        kfree(o); kfree(d);
        return;
    }
    if (is_html && !got_html_part) { got_html_part = 1; html_off = boff; html_len = blen; html_enc = enc; html_cs = charset_of(cs); return; }
    if ((fname[0] || ieq(disp, "attachment", 10)) && M.natt < MAXATT) {
        struct att *a = &M.att[M.natt++];
        char nm[100]; hdr_decode(fname[0] ? fname : "piece-jointe", nm, sizeof nm);
        strlcpy(a->name, nm, sizeof a->name);
        a->off = boff; a->len = blen; a->b64 = enc == 1; a->qp = enc == 2;
    }
}
static void part(u32 off, u32 len, int depth) {
    const u8 *r = M.raw;
    u32 he = off; int found = 0;                                     /* fin des en-têtes */
    for (u32 i = off; i + 1 < off + len; i++) {
        if (r[i] == '\n' && (r[i + 1] == '\n' || (r[i + 1] == '\r' && i + 2 < off + len && r[i + 2] == '\n'))) { he = i + 1; found = 1; break; }
    }
    if (!found) { if (len > 0 && r[off] == '\n') he = off; else return; }
    u32 bs = he; if (r[bs] == '\r') bs++; if (r[bs] == '\n') bs++;
    char ct[300], cte[40], disp[300];
    hdr_field((const char *)r + off, he - off, "Content-Type", ct, sizeof ct);
    hdr_field((const char *)r + off, he - off, "Content-Transfer-Encoding", cte, sizeof cte);
    hdr_field((const char *)r + off, he - off, "Content-Disposition", disp, sizeof disp);
    body_part(ct, cte, disp, bs, off + len - bs, depth);
}
static void parse_message(void) {
    M.tlen = 0; tcap = 0; M.text = NULL; got_text = 0; got_html_part = 0; M.natt = 0;
    char t[400];
    u32 he = M.rawlen;
    for (u32 i = 0; i + 1 < M.rawlen; i++) if (M.raw[i] == '\n' && (M.raw[i + 1] == '\n' || (M.raw[i + 1] == '\r' && i + 2 < M.rawlen && M.raw[i + 2] == '\n'))) { he = i + 1; break; }
    hdr_field((const char *)M.raw, he, "From", t, sizeof t); hdr_decode(t, M.h_from, sizeof M.h_from);
    hdr_field((const char *)M.raw, he, "To", t, sizeof t); hdr_decode(t, M.h_to, sizeof M.h_to);
    hdr_field((const char *)M.raw, he, "Date", t, sizeof t); strlcpy(M.h_date, t, sizeof M.h_date);
    hdr_field((const char *)M.raw, he, "Subject", t, sizeof t); hdr_decode(t, M.h_subj, sizeof M.h_subj);
    hdr_field((const char *)M.raw, he, "Message-ID", t, sizeof t); strlcpy(M.h_msgid, t, sizeof M.h_msgid);
    hdr_field((const char *)M.raw, he, "Reply-To", t, sizeof t); strlcpy(M.h_reply, t, sizeof M.h_reply);
    part(0, M.rawlen, 0);
    if (!got_text && got_html_part) {
        u8 *d = kalloc_try(html_len + 4);
        if (d) {
            u32 n = html_enc == 1 ? (u32)b64_dec(M.raw + html_off, html_len, d) : html_enc == 2 ? (u32)qp_dec(M.raw + html_off, html_len, d, 0) : (memcpy(d, M.raw + html_off, html_len), html_len);
            html_text(d, n, html_cs);
            kfree(d);
        }
    }
    if (!M.text) out_text("", 0);
}
static void on_fetch_body(const char *l, const u8 *lt, u32 n) {
    if (!strstr(l, "FETCH") || !n || M.raw) return;
    M.raw = kalloc_try(n + 1);
    if (!M.raw) return;
    memcpy(M.raw, lt, n); M.raw[n] = 0; M.rawlen = n;
}
static void open_msg(int i) {
    if (M.busy || i < 0 || i >= M.nm) return;
    M.sel = i;
    free_view();
    char err[100], c[80];
    M.busy = 1;
    status("Ouverture du message...");
    for (int tries = 0; tries < 2; tries++) {
        if (imap_connect(err) < 0) break;
        sprintf(c, "UID FETCH %u (BODY[])", M.m[i].uid);
        if (imap_cmd(c, on_fetch_body, err) < 0) { imap_close(); continue; }
        M.busy = 0;
        if (!M.raw) { status("Message introuvable (supprim\xc3\xa9 ailleurs ?)"); return; }
        M.m[i].seen = 1;
        parse_message();
        int unread = 0; for (int k = 0; k < M.nm; k++) if (!M.m[k].seen) unread++;
        sprintf(M.status, "%d message%s, %d non lu%s", M.total, M.total > 1 ? "s" : "", unread, unread > 1 ? "s" : "");
        win_invalidate(M.win);
        return;
    }
    M.busy = 0;
    status(err);
}
static void delete_cb(int r, void *ctx) {
    (void)ctx;
    if (r != R_YES || M.sel < 0 || M.sel >= M.nm || M.busy) return;
    char err[100], c[80];
    M.busy = 1;
    status("Suppression...");
    if (imap_connect(err) < 0) { M.busy = 0; status(err); return; }
    sprintf(c, "UID STORE %u +FLAGS.SILENT (\\Deleted)", M.m[M.sel].uid);
    if (imap_cmd(c, NULL, err) < 0 || imap_cmd("EXPUNGE", NULL, err) < 0) { imap_close(); M.busy = 0; status(err); return; }
    M.busy = 0;
    free_view();
    M.sel = -1;
    refresh_now();
    show_toast("Message supprim\xc3\xa9");
}

/* ---------- envoi (SMTP) ---------- */
static int smtp_resp(struct stream *s, int want, char *err) {        /* code de la réponse (lignes « 250-... » comprises) */
    char l[512];
    for (;;) {
        if (rd_line(s, l, sizeof l) < 0) { strcpy(err, "Connexion au serveur d'envoi perdue."); return -1; }
        if (strlen(l) < 3) continue;
        if (l[3] == '-') continue;
        int code = (l[0] - '0') * 100 + (l[1] - '0') * 10 + (l[2] - '0');
        if (want && code / 100 != want / 100) { sprintf(err, "Serveur d'envoi : %.80s", l); return -1; }
        return code;
    }
}
static int smtp_cmd(struct stream *s, const char *c, int want, char *err) {
    if (stream_send(s, c, strlen(c)) < 0) { strcpy(err, "Connexion au serveur d'envoi perdue."); return -1; }
    return smtp_resp(s, want, err);
}
/* texte interne -> UTF-8 */
static int l1_utf8(const char *s, int n, char *o) {
    int k = 0;
    for (int i = 0; i < n; i++) {
        u8 c = s[i];
        if (c < 0x80) o[k++] = c;
        else if (c == 0x80) { o[k++] = 0xE2; o[k++] = 0x82; o[k++] = 0xAC; }
        else if (c == 0x85) { o[k++] = 0xE2; o[k++] = 0x80; o[k++] = 0xA6; }
        else { o[k++] = 0xC0 | (c >> 6); o[k++] = 0x80 | (c & 0x3F); }
    }
    o[k] = 0;
    return k;
}
static void hdr_encode(const char *s, char *o, int max) {           /* en-tête : ASCII tel quel, sinon =?UTF-8?B?...?= */
    int ascii = 1; for (const u8 *p = (const u8 *)s; *p; p++) if (*p >= 0x80) ascii = 0;
    if (ascii) { strlcpy(o, s, max); return; }
    char u[400]; int n = l1_utf8(s, MIN((int)strlen(s), 120), u);
    char b[560]; b64_enc((const u8 *)u, n, b);
    snprintf(o, max, "=?UTF-8?B?%s?=", b);
}
static int last_sunday(int y, int m) {                              /* jour du dernier dimanche du mois */
    int d = days_in_month(m, y);
    int yy = m < 3 ? y - 1 : y, mm = m < 3 ? m + 12 : m;
    int w = (d + 13 * (mm + 1) / 5 + yy + yy / 4 - yy / 100 + yy / 400) % 7;   /* 0 samedi, 1 dimanche... */
    return d - ((w + 6) % 7);
}
static void rfc_date(char *o) {
    static const char *wd[7] = { "Sat", "Sun", "Mon", "Tue", "Wed", "Thu", "Fri" }, *mn[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    struct datetime t; rtc_read(&t);
    int yy = t.month < 3 ? t.year - 1 : t.year, mm = t.month < 3 ? t.month + 12 : t.month;
    int w = (t.day + 13 * (mm + 1) / 5 + yy + yy / 4 - yy / 100 + yy / 400) % 7;
    int ete = (t.month > 3 && t.month < 10) || (t.month == 3 && t.day >= last_sunday(t.year, 3)) || (t.month == 10 && t.day < last_sunday(t.year, 10));
    sprintf(o, "%s, %d %s %d %02d:%02d:%02d %s", wd[w], t.day, mn[t.month - 1], t.year, t.hour, t.min, t.sec, ete ? "+0200" : "+0100");
}
/* quoted-printable d'un texte UTF-8, lignes en CRLF, au plus 76 caractères */
static u32 qp_enc(const u8 *s, u32 n, char *o) {
    u32 k = 0; int col = 0;
    for (u32 i = 0; i < n; i++) {
        u8 c = s[i];
        if (c == '\n') { if (k && (o[k - 1] == ' ' || o[k - 1] == '\t')) { u8 sp = o[--k]; k += sprintf(o + k, "=%02X", sp); } o[k++] = '\r'; o[k++] = '\n'; col = 0; continue; }
        if (c == '\r') continue;
        int need = (c < 32 && c != '\t') || c >= 127 || c == '=' || (c == '.' && col == 0) ? 3 : 1;
        if (col + need > 75) { o[k++] = '='; o[k++] = '\r'; o[k++] = '\n'; col = 0; }
        if (need == 3) { k += sprintf(o + k, "=%02X", c); col += 3; }
        else { o[k++] = c; col++; }
    }
    o[k++] = '\r'; o[k++] = '\n';
    return k;
}
struct compose;
static int smtp_send(const char *to, const char *subj, const char *body, u32 blen, const char *in_reply, char *err) {
    /* destinataires : « a@b, c@d » ou « Nom <a@b> ; ... » */
    char rcpt[8][100]; int nr = 0;
    for (const char *p = to; *p && nr < 8; ) {
        while (*p == ' ' || *p == ',' || *p == ';') p++;
        if (!*p) break;
        char one[160]; int k = 0;
        while (*p && *p != ',' && *p != ';' && k < 159) one[k++] = *p++;
        one[k] = 0;
        email_of(one, rcpt[nr], 100);
        int at = 0; for (char *q = rcpt[nr]; *q; q++) if (*q == '@') at = 1;
        if (at) nr++;
    }
    if (!nr) { strcpy(err, "Indiquez au moins une adresse de destinataire valide."); return -1; }
    struct stream s;
    int starttls = A.sport % 1000 != 465;                           /* 465 : TLS direct ; 587, 25... : STARTTLS */
    status("Connexion au serveur d'envoi...");
    if (open_conn(&s, A.smtp, A.sport, starttls, err) < 0) return -1;
    char c[700];
    if (smtp_resp(&s, 220, err) < 0) goto fail;
    if (smtp_cmd(&s, "EHLO farfaos\r\n", 250, err) < 0) goto fail;
    if (starttls) {
        if (smtp_cmd(&s, "STARTTLS\r\n", 220, err) < 0) goto fail;
        rb.pos = rb.len = 0;
        s.tls = tls_open(s.tcp, A.smtp, err, 96);
        if (!s.tls) goto fail;
        if (smtp_cmd(&s, "EHLO farfaos\r\n", 250, err) < 0) goto fail;
    }
    status("Identification...");
    {
        const char *u = A.user[0] ? A.user : A.addr, *pw = password();
        u8 cred[200]; int n = 0;
        cred[n++] = 0; int ul = MIN((int)strlen(u), 95); memcpy(cred + n, u, ul); n += ul;
        cred[n++] = 0; int pl = MIN((int)strlen(pw), 95); memcpy(cred + n, pw, pl); n += pl;
        char b[300]; b64_enc(cred, n, b);
        sprintf(c, "AUTH PLAIN %s\r\n", b);
        if (smtp_cmd(&s, c, 235, err) < 0) {
            char e2[96]; strlcpy(e2, err, sizeof e2);
            sprintf(err, "Identification refus\xc3\xa9""e par le serveur d'envoi (%.60s)", e2 + (strncmp(e2, "Serveur d'envoi : ", 18) ? 0 : 18));
            goto fail;
        }
    }
    status("Envoi du message...");
    sprintf(c, "MAIL FROM:<%s>\r\n", A.addr);
    if (smtp_cmd(&s, c, 250, err) < 0) goto fail;
    for (int i = 0; i < nr; i++) { sprintf(c, "RCPT TO:<%s>\r\n", rcpt[i]); if (smtp_cmd(&s, c, 250, err) < 0) goto fail; }
    if (smtp_cmd(&s, "DATA\r\n", 354, err) < 0) goto fail;
    {
        char date[64], from[200], sub[600], name[160], toh[400];
        rfc_date(date);
        hdr_encode(A.name, name, sizeof name);
        if (A.name[0]) sprintf(from, "%s <%s>", name, A.addr); else strlcpy(from, A.addr, sizeof from);
        hdr_encode(subj, sub, sizeof sub);
        hdr_encode(to, toh, sizeof toh);
        const char *dom = A.addr; while (*dom && *dom != '@') dom++; if (*dom) dom++; else dom = "farfaos";
        int n = sprintf(c, "From: %s\r\nTo: %s\r\nSubject: %s\r\nDate: %s\r\nMessage-ID: <%08x%08x@%s>\r\n", from, toh, sub, date, net_rand32(), net_rand32(), dom);
        if (stream_send(&s, c, n) < 0) goto lost;
        if (in_reply && in_reply[0]) { n = snprintf(c, sizeof c, "In-Reply-To: %s\r\nReferences: %s\r\n", in_reply, in_reply); if (stream_send(&s, c, n) < 0) goto lost; }
        n = sprintf(c, "MIME-Version: 1.0\r\nContent-Type: text/plain; charset=UTF-8\r\nContent-Transfer-Encoding: quoted-printable\r\nUser-Agent: Courrier " OS_REF "\r\n\r\n");
        if (stream_send(&s, c, n) < 0) goto lost;
        char *u = kalloc_try(blen * 3 + 8), *q = u ? kalloc_try(blen * 9 + 64) : NULL;
        if (!q) { kfree(u); strcpy(err, "M\xc3\xa9moire insuffisante."); goto fail; }
        int un = l1_utf8(body, blen, u);
        u32 qn = qp_enc((const u8 *)u, un, q);
        int r = stream_send(&s, q, qn);
        kfree(u); kfree(q);
        if (r < 0) goto lost;
        if (smtp_cmd(&s, ".\r\n", 250, err) < 0) goto fail;
    }
    smtp_cmd(&s, "QUIT\r\n", 0, err);
    stream_close(&s);
    return 0;
lost:
    strcpy(err, "Connexion au serveur d'envoi perdue.");
fail:
    stream_close(&s);
    return -1;
}

/* ---------- fenêtre de rédaction ---------- */
#define BODY_MAX 65536
static struct compose {
    struct window *win;
    struct ledit to, subj; int focus;              /* 0 À, 1 Objet, 2 texte */
    char *body; u32 len, caret; int scroll;
    u32 *ln; int nln, lnw;
    char in_reply[160];
    int hbtn, press;
    struct menubar mb;
} C;
static void c_layout(int width) {                                     /* coupe le texte en lignes */
    if (!C.ln) C.ln = kalloc_try(8192 * 4);
    if (!C.ln) return;
    C.nln = 0; C.lnw = width;
    u32 p = 0;
    while (C.nln < 8191) {
        C.ln[C.nln++] = p;
        if (p >= C.len) break;
        u32 q = p, brk = 0; int w = 0;
        while (q < C.len && C.body[q] != '\n') {
            int cw = text_w_l1(&font_ui, C.body + q, 1);
            if (w + cw > width && q > p) break;
            w += cw;
            if (C.body[q] == ' ') brk = q + 1;
            q++;
        }
        if (q < C.len && C.body[q] == '\n') p = q + 1;
        else if (q >= C.len) { if (C.nln < 8191 && 0) {} break; }
        else p = brk > p ? brk : q;
    }
}
static int c_line_of(u32 pos) { int l = 0; for (int i = 0; i < C.nln; i++) if (C.ln[i] <= pos) l = i; return l; }
static u32 c_line_end(int l) {
    u32 e = l + 1 < C.nln ? C.ln[l + 1] : C.len;
    if (e > C.ln[l] && e <= C.len && (C.body[e - 1] == '\n' || (l + 1 < C.nln && C.body[e - 1] == ' '))) e--;
    return e;
}
static u32 c_pos_at(int l, int x) {                                   /* position la plus proche de x sur la ligne */
    if (l < 0) return 0;
    if (l >= C.nln) return C.len;
    u32 p = C.ln[l], e = c_line_end(l); int w = 0;
    while (p < e) { int cw = text_w_l1(&font_ui, C.body + p, 1); if (w + cw / 2 >= x) break; w += cw; p++; }
    return p;
}
static int c_x_of(u32 pos) { int l = c_line_of(pos); return text_w_l1(&font_ui, C.body + C.ln[l], pos - C.ln[l]); }
static void c_insert(const char *s, u32 n) {
    if (C.len + n >= BODY_MAX) n = BODY_MAX - 1 - C.len;
    memmove(C.body + C.caret + n, C.body + C.caret, C.len - C.caret);
    memcpy(C.body + C.caret, s, n); C.len += n; C.caret += n; C.lnw = 0;
}
#define C_TOP 136
static void c_geom(struct window *w, int *bx, int *by, int *bw, int *bh) {
    *bx = CX(w) + 16; *by = CY(w) + C_TOP; *bw = CW(w) - 32; *bh = CH(w) - C_TOP - 16;
}
static void c_draw(struct window *w) {
    int x = CX(w), y = CY(w), W_ = CW(w), H = CH(w);
    gfx_round_ex(x, y, W_, H, w->max ? 0 : 8, T.win, 12);
    ui_button(x + 16, y + 10, 110, 32, "Envoyer", UI_ACCENT | (C.hbtn == 0 ? UI_HOVER : 0));
    ui_button(x + 134, y + 10, 100, 32, "Annuler", C.hbtn == 1 ? UI_HOVER : 0);
    gfx_text(&font_sm, x + 250, y + 19, T.text3, "Ctrl+Entr\xc3\xa9""e : envoyer    Tab : champ suivant");
    gfx_text(&font_ui, x + 16, y + 59, T.text2, "\xc3\x80 :");
    ui_ledit(x + 80, y + 52, W_ - 96, 32, &C.to, C.focus == 0);
    if (!C.to.len && C.focus != 0) gfx_text(&font_ui, x + 90, y + 59, T.text3, "adresse@exemple.fr (plusieurs : s\xc3\xa9par\xc3\xa9""es par des virgules)");
    gfx_text(&font_ui, x + 16, y + 99, T.text2, "Objet :");
    ui_ledit(x + 80, y + 92, W_ - 96, 32, &C.subj, C.focus == 1);
    int bx, by, bw, bh; c_geom(w, &bx, &by, &bw, &bh);
    gfx_round(bx, by, bw, bh, 6, T.field);
    gfx_round_border(bx, by, bw, bh, 6, C.focus == 2 ? T.accent : T.ctl_border);
    if (C.lnw != bw - 24) c_layout(bw - 24);
    struct rect old = gfx_get_clip(), cr = { bx + 2, by + 2, bw - 4, bh - 4 };
    if (rect_intersect(&cr, old)) {
        gfx_clip_rect(cr);
        int lh = font_ui.height + 6, vis = MAX(1, (bh - 16) / lh);
        int cl = c_line_of(C.caret);
        if (cl < C.scroll) C.scroll = cl;
        if (cl >= C.scroll + vis) C.scroll = cl - vis + 1;
        for (int i = C.scroll; i < C.nln && i < C.scroll + vis + 1; i++) {
            u32 a = C.ln[i], e = c_line_end(i);
            gfx_text_l1(&font_ui, bx + 12, by + 8 + (i - C.scroll) * lh, C.body[a] == '>' ? T.text3 : T.text, C.body + a, e - a);
        }
        if (C.focus == 2 && ((now_ms / 530) & 1) == 0)
            gfx_fill(bx + 12 + c_x_of(C.caret), by + 8 + (cl - C.scroll) * lh, 1, font_ui.height, T.text);
        if (!C.len && C.focus != 2) gfx_text(&font_ui, bx + 12, by + 8, T.text3, "\xc3\x89""crivez votre message ici.");
        gfx_clip_rect(old);
    }
}
static int c_send(void);
static void c_close_now(void) { if (C.win) { struct window *w = C.win; C.body[0] = 0; C.len = 0; win_close(w); } }
static void c_cancel_cb(int r, void *ctx) { (void)ctx; if (r == R_YES) { C.len = 0; c_close_now(); } }
static int c_mouse(struct window *w, int ev, int mx, int my, int arg) {
    int hb = my >= 10 && my < 42 ? (mx >= 16 && mx < 126 ? 0 : mx >= 134 && mx < 234 ? 1 : -1) : -1;
    int bx, by, bw, bh; c_geom(w, &bx, &by, &bw, &bh); bx -= CX(w); by -= CY(w);
    if (ev == EV_WHEEL) { C.scroll = MAX(0, MIN(C.scroll + arg * 3, C.nln - 1)); return 1; }
    if (ev == EV_DOWN) {
        C.press = hb;
        if (my >= 52 && my < 84 && mx >= 80) { C.focus = 0; return 1; }
        if (my >= 92 && my < 124 && mx >= 80) { C.focus = 1; return 1; }
        if (mx >= bx && mx < bx + bw && my >= by && my < by + bh) {
            C.focus = 2;
            int lh = font_ui.height + 6;
            int l = C.scroll + (my - by - 8) / lh;
            C.caret = c_pos_at(MIN(l, C.nln - 1), mx - bx - 12);
            return 1;
        }
        return 1;
    }
    if (ev == EV_UP) {
        if (C.press >= 0 && C.press == hb) { C.press = -1; if (hb == 0) c_send(); else if (C.len) msgbox(w, "Courrier", "Abandonner ce message ?", MB_YESNO, c_cancel_cb, NULL); else c_close_now(); return 1; }
        C.press = -1; return 1;
    }
    if (hb != C.hbtn) { C.hbtn = hb; return 1; }
    return 0;
}
static void c_key(struct window *w, struct key_event *k) {
    if (CTRL_ONLY(k) && k->code == K_ENTER) { c_send(); return; }
    if (k->code == K_TAB) { C.focus = (C.focus + ((k->mods & MOD_SHIFT) ? 2 : 1)) % 3; win_invalidate(w); return; }
    if (C.focus < 2) {
        struct ledit *e = C.focus == 0 ? &C.to : &C.subj;
        if (k->code == K_ENTER) { C.focus++; win_invalidate(w); return; }
        if (ledit_key(e, k)) win_invalidate(w);
        return;
    }
    if (C.lnw == 0) { int bx, by, bw, bh; c_geom(w, &bx, &by, &bw, &bh); c_layout(bw - 24); }
    int l = c_line_of(C.caret);
    if (CTRL_ONLY(k) && k->ch == 'v') { int n; const char *s = clip_get(&n); c_insert(s, n); }
    else if (CTRL_ONLY(k) && k->ch == 'a') { C.caret = C.len; }
    else if (k->mods & MOD_CTRL) return;
    else switch (k->code) {
    case K_LEFT: if (C.caret) C.caret--; break;
    case K_RIGHT: if (C.caret < C.len) C.caret++; break;
    case K_UP: if (l > 0) C.caret = c_pos_at(l - 1, c_x_of(C.caret)); else C.caret = 0; break;
    case K_DOWN: if (l + 1 < C.nln) C.caret = c_pos_at(l + 1, c_x_of(C.caret)); else C.caret = C.len; break;
    case K_HOME: C.caret = C.ln[l]; break;
    case K_END: C.caret = c_line_end(l); break;
    case K_PGUP: C.caret = c_pos_at(MAX(0, l - 15), c_x_of(C.caret)); break;
    case K_PGDN: C.caret = c_pos_at(MIN(C.nln - 1, l + 15), c_x_of(C.caret)); break;
    case K_BACK: if (C.caret) { memmove(C.body + C.caret - 1, C.body + C.caret, C.len - C.caret); C.caret--; C.len--; C.lnw = 0; } break;
    case K_DEL: if (C.caret < C.len) { memmove(C.body + C.caret, C.body + C.caret + 1, C.len - C.caret - 1); C.len--; C.lnw = 0; } break;
    case K_ENTER: c_insert("\n", 1); break;
    case K_ESC: if (C.len) msgbox(w, "Courrier", "Abandonner ce message ?", MB_YESNO, c_cancel_cb, NULL); else c_close_now(); return;
    default: if (k->ch >= 32 && k->ch != 127) { char c = k->ch; c_insert(&c, 1); } else return;
    }
    win_invalidate(w);
}
static int c_close(struct window *w) {
    (void)w;
    if (M.busy) return 0;
    kfree(C.body); kfree(C.ln); C.body = NULL; C.ln = NULL; C.win = NULL;
    return 1;
}
static void c_tick(struct window *w) { if (C.focus == 2) win_invalidate(w); }
static const struct winops c_ops = { c_draw, c_mouse, c_key, c_close, c_tick };

static void compose_open(const char *to, const char *subj, const char *body, const char *in_reply) {
    if (!acct_ok) { msgbox(M.win, "Courrier", "Configurez d'abord votre compte (Fichier > Compte).", MB_OK, NULL, NULL); return; }
    if (C.win) { win_focus(C.win); return; }
    memset(&C, 0, sizeof C);
    C.body = kalloc_try(BODY_MAX);
    if (!C.body) return;
    C.to.max = 127; C.subj.max = 127;
    ledit_set(&C.to, to ? to : ""); ledit_set(&C.subj, subj ? subj : "");
    if (body) { C.len = MIN((u32)strlen(body), BODY_MAX - 1); memcpy(C.body, body, C.len); }
    if (in_reply) strlcpy(C.in_reply, in_reply, sizeof C.in_reply);
    C.focus = to && to[0] ? 2 : 0; C.hbtn = C.press = -1;
    char t[160]; sprintf(t, "Nouveau message");
    C.win = win_create(APP_MAIL, t, IC_MAIL, 760, 560, &c_ops, NULL);
    if (!C.win) { kfree(C.body); C.body = NULL; return; }
    C.win->minw = 480; C.win->minh = 360;
}

static int c_send(void) {
    if (M.busy) return 0;
    char err[100];
    if (!password()[0]) { ask_password(NULL); return 0; }
    M.busy = 1;
    int r = smtp_send(C.to.buf, C.subj.buf, C.body, C.len, C.in_reply, err);
    M.busy = 0;
    if (r < 0) { status(err); msgbox(C.win, "Envoi impossible", err, MB_OK, NULL, NULL); return 0; }
    status("Message envoy\xc3\xa9");
    show_toast("Message envoy\xc3\xa9");
    C.len = 0; c_close_now();
    return 1;
}

/* ---------- mot de passe demandé pendant la session ---------- */
static void (*pw_then)(void);
static void pw_cb(int ok, const char *text, void *ctx) {
    (void)ctx;
    if (!ok || !text[0]) return;
    strlcpy(sess_pass, text, sizeof sess_pass);
    if (is_google()) strip_spaces(sess_pass);
    if (pw_then) pw_then();
}
static void ask_password(void (*then)(void)) {
    pw_then = then;
    char p[160]; sprintf(p, "Mot de passe du compte %.80s :", A.addr);
    inputbox_secret(M.win, "Courrier", p, pw_cb, NULL);
}

/* ---------- réponses ---------- */
static char *quote_body(const char *intro) {                          /* texte cité « > » */
    u32 cap = M.tlen + M.tlen / 8 + 600;
    char *o = kalloc_try(cap); if (!o) return NULL;
    u32 k = sprintf(o, "\n\n%s\n> ", intro);
    for (u32 i = 0; i < M.tlen && k + 4 < cap && k < BODY_MAX - 8; i++) {
        o[k++] = M.text[i];
        if (M.text[i] == '\n') { o[k++] = '>'; o[k++] = ' '; }
    }
    o[k] = 0;
    return o;
}
static void reply(int forward) {
    if (M.sel < 0 || !M.text) return;
    char subj[220], intro[300], to[160] = "";
    const char *s = M.h_subj;
    if (forward) sprintf(subj, "Tr : %.200s", s);
    else if (ieq(s, "re:", 3) || ieq(s, "re :", 4)) strlcpy(subj, s, sizeof subj);
    else sprintf(subj, "Re : %.200s", s);
    if (!forward) { char r[160]; email_of(M.h_reply[0] ? M.h_reply : M.h_from, r, sizeof r); strlcpy(to, r, sizeof to); }
    if (forward) sprintf(intro, "-------- Message transf\xe9r\xe9 --------\nDe : %.100s\nDate : %.60s\nObjet : %.100s\n", M.h_from, M.h_date, M.h_subj);
    else { char n[100]; short_from(M.h_from, n, sizeof n); sprintf(intro, "%.80s a \xe9""crit :", n); }
    char *b;
    if (forward) {
        u32 cap = M.tlen + 600; b = kalloc_try(cap);
        if (b) { u32 k = sprintf(b, "\n\n%s\n", intro); u32 n = MIN(M.tlen, BODY_MAX - 8 - k); memcpy(b + k, M.text, n); b[k + n] = 0; }
    } else b = quote_body(intro);
    compose_open(to, subj, b ? b : "", forward ? NULL : M.h_msgid);
    kfree(b);
    if (C.win) { C.caret = 0; C.focus = forward ? 0 : 2; }
}

/* ---------- pièces jointes ---------- */
static int att_save_i;
static void att_save_cb(int ok, int dir, const char *name, void *ctx) {
    (void)ctx;
    if (!ok || !M.raw || att_save_i >= M.natt) return;
    struct att *a = &M.att[att_save_i];
    u8 *d = kalloc_try(a->len + 4);
    if (!d) { msgbox(M.win, "Courrier", fs_errmsg(E_NOMEM), MB_OK, NULL, NULL); return; }
    u32 n = a->b64 ? (u32)b64_dec(M.raw + a->off, a->len, d) : a->qp ? (u32)qp_dec(M.raw + a->off, a->len, d, 0) : (memcpy(d, M.raw + a->off, a->len), a->len);
    int e = fs_write(dir, name, d, n);
    kfree(d);
    if (e < 0) msgbox(M.win, "Courrier", fs_errmsg(fs_err), MB_OK, NULL, NULL);
    else show_toast("Pi\xc3\xa8""ce jointe enregistr\xc3\xa9""e");
}
static void att_save(int i) {
    att_save_i = i;
    char u[200]; strlcpy(u, M.att[i].name, sizeof u);          /* noms de fichiers : code interne (Latin-1) */
    for (char *p = u; *p; p++) if (*p == '/' || *p == '\\' || *p == ':') *p = '_';
    int d = fs_find(FS_ROOT, "Documents");
    filedlg(M.win, 1, d < 0 ? FS_ROOT : d, u, att_save_cb, NULL);
}

/* ---------- réglages du compte ---------- */
static const char *flabels[7] = { "Votre nom", "Adresse", "Mot de passe", "Serveur IMAP (r\xc3\xa9""ception)", "Port", "Serveur SMTP (envoi)", "Port" };
static void settings_show(void) {
    M.view = 1;
    for (int i = 0; i < 7; i++) { memset(&M.f[i], 0, sizeof M.f[i]); M.f[i].max = i == 4 || i == 6 ? 5 : 90; }
    M.f[2].secret = 1;
    ledit_set(&M.f[0], A.name); ledit_set(&M.f[1], A.addr); ledit_set(&M.f[2], A.pass);
    ledit_set(&M.f[3], A.imap); ledit_set(&M.f[5], A.smtp);
    char p[8];
    if (A.iport) { sprintf(p, "%d", A.iport); ledit_set(&M.f[4], p); }
    if (A.sport) { sprintf(p, "%d", A.sport); ledit_set(&M.f[6], p); }
    M.fsave = A.save_pw; M.ffocus = A.addr[0] ? -1 : 0;
    if (M.win) win_invalidate(M.win);
}
static void settings_apply(void) {
    if (!M.f[1].len || !M.f[3].len || !M.f[5].len) { guess_servers(); }
    int at = 0; for (int i = 0; i < M.f[1].len; i++) if (M.f[1].buf[i] == '@') at = 1;
    if (!at) { msgbox(M.win, "Courrier", "Indiquez une adresse \xc3\xa9lectronique compl\xc3\xa8te (nom@exemple.fr).", MB_OK, NULL, NULL); return; }
    strlcpy(A.name, M.f[0].buf, sizeof A.name); strlcpy(A.addr, M.f[1].buf, sizeof A.addr);
    strlcpy(A.user, A.addr, sizeof A.user);
    strlcpy(A.imap, M.f[3].buf, sizeof A.imap); strlcpy(A.smtp, M.f[5].buf, sizeof A.smtp);
    A.iport = atoi(M.f[4].buf); if (!A.iport) A.iport = 993;
    A.sport = atoi(M.f[6].buf); if (!A.sport) A.sport = 465;
    if (is_google()) strip_spaces(M.f[2].buf), M.f[2].len = strlen(M.f[2].buf), M.f[2].caret = M.f[2].len;
    A.save_pw = M.fsave;
    if (A.save_pw) strlcpy(A.pass, M.f[2].buf, sizeof A.pass);
    else { A.pass[0] = 0; if (M.f[2].len) strlcpy(sess_pass, M.f[2].buf, sizeof sess_pass); }
    if (!cfg_save_acct()) return;
    acct_ok = 1;
    imap_close();
    M.view = 0; M.nm = 0; M.sel = -1; free_view();
    win_invalidate(M.win);
    refresh();
}

/* ---------- dessin de la fenêtre principale ---------- */
static void wrap(int width) {
    kfree(M.lines); M.lines = NULL; M.nlines = 0; M.lw = width;
    if (!M.text) return;
    u32 cap = 1024; M.lines = kalloc_try(cap * 4);
    if (!M.lines) return;
    u32 p = 0;
    for (;;) {
        if ((u32)M.nlines >= cap) { u32 *n = kalloc_try(cap * 8); if (!n) break; memcpy(n, M.lines, cap * 4); kfree(M.lines); M.lines = n; cap *= 2; }
        M.lines[M.nlines++] = p;
        if (p >= M.tlen) break;
        u32 q = p, brk = 0; int w = 0;
        while (q < M.tlen && M.text[q] != '\n') {
            int cw = text_w_l1(&font_ui, M.text + q, 1);
            if (w + cw > width && q > p) break;
            w += cw; if (M.text[q] == ' ') brk = q + 1;
            q++;
        }
        if (q >= M.tlen) break;
        p = M.text[q] == '\n' ? q + 1 : brk > p ? brk : q;
    }
}
static int read_h(struct window *w) { return CH(w) - TOOL_H - STAT_H; }
static const char *tb_lbl[5] = { "Nouveau", "Relever", "R\xc3\xa9pondre", "Transf\xc3\xa9rer", "Supprimer" };
static int tb_x(int i) { int x = 12; for (int k = 0; k < i; k++) x += text_w(&font_ui, tb_lbl[k]) + 34; return x; }
static int tb_w(int i) { return text_w(&font_ui, tb_lbl[i]) + 26; }
static int tb_enabled(int i) { return M.view == 0 && (i < 2 || (M.sel >= 0 && M.text)); }
#define FX 200
static void draw_settings(struct window *w) {
    int x = CX(w), y = CY(w);
    gfx_text(&font_title, x + 32, y + 24, T.text, "Compte de courrier");
    gfx_text(&font_ui, x + 32, y + 64, T.text2, "Adresse et mot de passe de votre messagerie. Les serveurs sont remplis tout seuls pour Gmail,");
    gfx_text(&font_ui, x + 32, y + 86, T.text2, "Outlook, Orange, Free, SFR, La Poste, Yahoo... V\xc3\xa9rifiez-les aupr\xc3\xa8s de votre fournisseur sinon.");
    int yy = y + 122;
    for (int i = 0; i < 7; i++) {
        int fx = x + 32 + FX, fw = 380;
        if (i == 4 || i == 6) continue;
        gfx_text(&font_ui, x + 32, yy + 7, T.text, flabels[i]);
        if (i == 3 || i == 5) fw = 290;
        ui_ledit(fx, yy, fw, 32, &M.f[i], M.ffocus == i);
        if (i == 2) ui_button(fx + fw + 10, yy, 90, 32, M.f[2].secret ? "Afficher" : "Masquer", M.fhover == 51 ? UI_HOVER : 0);
        if (i == 3 || i == 5) { gfx_text(&font_ui, fx + fw + 12, yy + 7, T.text2, "Port"); ui_ledit(fx + fw + 52, yy, 70, 32, &M.f[i + 1], M.ffocus == i + 1); }
        yy += 44;
        if (i == 2) {
            ui_check(fx, yy, M.fsave, M.fhover == 50);
            gfx_text(&font_ui, fx + 30, yy + 1, T.text, "M\xc3\xa9moriser le mot de passe sur ce disque");
            gfx_text(&font_sm, fx + 30, yy + 23, T.text3, "Il serait alors lisible par qui a acc\xc3\xa8s au disque (fichiers non chiffr\xc3\xa9s).");
            yy += 52;
        }
    }
    yy += 8;
    gfx_text(&font_sm, x + 32 + FX, yy, T.text3, "Gmail, Outlook, Yahoo : utilisez un \xc2\xab mot de passe d'application \xc2\xbb cr\xc3\xa9\xc3\xa9 dans votre compte.");
    gfx_text(&font_sm, x + 32 + FX, yy + 18, T.text3, "Attention : FarfaOS ne v\xc3\xa9rifie pas le certificat des serveurs (comme pour le navigateur).");
    yy += 48;
    ui_button(x + 32 + FX, yy, 130, 34, "Enregistrer", UI_ACCENT | (M.fhover == 60 ? UI_HOVER : 0));
    if (acct_ok) ui_button(x + 32 + FX + 142, yy, 110, 34, "Annuler", M.fhover == 61 ? UI_HOVER : 0);
}
static int settings_hit(struct window *w, int mx, int my) {         /* champ (0..6), 50 case, 60/61 boutons */
    (void)w;
    int yy = 122;
    for (int i = 0; i < 7; i++) {
        if (i == 4 || i == 6) continue;
        int fx = 32 + FX, fw = (i == 3 || i == 5) ? 290 : 380;
        if (my >= yy && my < yy + 32) {
            if (mx >= fx && mx < fx + fw) return i;
            if (i == 2 && mx >= fx + fw + 10 && mx < fx + fw + 100) return 51;
            if ((i == 3 || i == 5) && mx >= fx + fw + 52 && mx < fx + fw + 122) return i + 1;
        }
        yy += 44;
        if (i == 2) { if (my >= yy && my < yy + 22 && mx >= fx && mx < fx + 320) return 50; yy += 52; }
    }
    yy += 56;
    if (my >= yy && my < yy + 34) { if (mx >= 32 + FX && mx < 32 + FX + 130) return 60; if (acct_ok && mx >= 32 + FX + 142 && mx < 32 + FX + 252) return 61; }
    return -1;
}
static void draw(struct window *w) {
    int x = CX(w), y = CY(w), W_ = CW(w), H = CH(w);
    gfx_round_ex(x, y, W_, H, w->max ? 0 : 8, T.dark ? HEX(0x202020) : HEX(0xFFFFFF), 12);
    if (M.view == 1) {
        draw_settings(w);
        int sy = y + H - STAT_H;
        gfx_fill(x, sy, W_, 1, T.sep);
        return;
    }
    /* barre d'outils */
    gfx_fill(x, y, W_, TOOL_H, T.win);
    for (int i = 0; i < 5; i++) {
        int en = tb_enabled(i) && !M.busy;
        ui_button(x + tb_x(i), y + 8, tb_w(i), 32, tb_lbl[i], (i == 0 ? UI_ACCENT : 0) | (!en ? UI_OFF : M.hbtn == i ? UI_HOVER : 0));
    }
    if (acct_ok) { char a[120]; strlcpy(a, A.addr, sizeof a); int tw = text_w(&font_sm, a); if (x + W_ - tw - 16 > x + tb_x(5)) gfx_text(&font_sm, x + W_ - tw - 16, y + 17, T.text3, a); }
    gfx_fill(x, y + TOOL_H - 1, W_, 1, T.sep);
    int ly = y + TOOL_H, lh = read_h(w);
    /* liste */
    struct rect old = gfx_get_clip(), c = { x, ly, LIST_W, lh };
    if (rect_intersect(&c, old)) {
        gfx_clip_rect(c);
        gfx_fill(x, ly, LIST_W, lh, T.dark ? HEX(0x1A1A1A) : HEX(0xF7F8FA));
        if (!M.nm) gfx_text(&font_ui, x + 20, ly + 20, T.text3, acct_ok ? (M.busy ? "Chargement..." : "Aucun message") : "Aucun compte configur\xc3\xa9");
        for (int i = M.top; i < M.nm; i++) {
            int ry = ly + (i - M.top) * ROW_H;
            if (ry > ly + lh) break;
            struct msg *m = &M.m[i];
            if (i == M.sel) gfx_fill(x, ry, LIST_W, ROW_H, T.sel);
            else if (i == M.hover) gfx_fill(x, ry, LIST_W, ROW_H, T.hover);
            if (!m->seen) gfx_fill(x + 6, ry + 12, 4, ROW_H - 24, T.accent);
            const struct font *F = m->seen ? &font_ui : &font_uib;
            int dw = text_w_l1(&font_sm, m->date, strlen(m->date));
            struct rect r1 = { x + 18, ry, LIST_W - 36 - dw, ROW_H }, oc = gfx_get_clip();
            if (rect_intersect(&r1, oc)) { gfx_clip_rect(r1); gfx_text_l1(F, x + 18, ry + 8, T.text, m->from, strlen(m->from)); gfx_clip_rect(oc); }
            gfx_text_l1(&font_sm, x + LIST_W - 14 - dw, ry + 10, T.text3, m->date, strlen(m->date));
            struct rect r2 = { x + 18, ry, LIST_W - 32, ROW_H };
            if (rect_intersect(&r2, oc)) { gfx_clip_rect(r2); gfx_text_l1(&font_sm, x + 18, ry + 33, m->seen ? T.text2 : T.text, m->subj, strlen(m->subj)); gfx_clip_rect(oc); }
            gfx_fill(x + 12, ry + ROW_H - 1, LIST_W - 24, 1, T.sep);
        }
        if (M.nm * ROW_H > lh) ui_scrollbar(x + LIST_W - 10, ly + 2, lh - 4, M.nm * ROW_H, lh, M.top * ROW_H);
        gfx_clip_rect(old);
    }
    gfx_fill(x + LIST_W, ly, 1, lh, T.sep);
    /* message */
    int rx = x + LIST_W + 24, rw = W_ - LIST_W - 48;
    struct rect rc = { x + LIST_W + 1, ly, W_ - LIST_W - 1, lh };
    if (rect_intersect(&rc, old)) {
        gfx_clip_rect(rc);
        if (!M.text) gfx_text(&font_ui, rx, ly + 24, T.text3, M.nm ? "Choisissez un message dans la liste." : "");
        else {
            int yy = ly + 18 - M.rscroll;
            gfx_text_l1(&font_big, rx, yy, T.text, M.h_subj, strlen(M.h_subj)); yy += font_big.height + 12;
            gfx_text(&font_uib, rx, yy, T.text2, "De"); gfx_text_l1(&font_ui, rx + 60, yy, T.text, M.h_from, strlen(M.h_from)); yy += 24;
            gfx_text(&font_uib, rx, yy, T.text2, "\xc3\x80"); gfx_text_l1(&font_ui, rx + 60, yy, T.text, M.h_to, strlen(M.h_to)); yy += 24;
            gfx_text(&font_uib, rx, yy, T.text2, "Date"); gfx_text_l1(&font_ui, rx + 60, yy, T.text, M.h_date, strlen(M.h_date)); yy += 30;
            if (M.natt) {
                int ax = rx;
                for (int i = 0; i < M.natt; i++) {
                    char lb[120]; u32 kb = (M.att[i].b64 ? M.att[i].len * 3 / 4 : M.att[i].len) / 1024;
                    snprintf(lb, sizeof lb, "%.60s (%u Ko)", M.att[i].name, kb ? kb : 1);
                    int bw = text_w_l1(&font_sm, lb, strlen(lb)) + 40;
                    if (ax + bw > rx + rw && ax > rx) { ax = rx; yy += 34; }
                    gfx_round(ax, yy, bw, 28, 6, M.hatt == i ? T.hover : (T.dark ? HEX(0x2C2C2C) : HEX(0xF0F2F5)));
                    gfx_blit(icon(IC_DOC, 16), 16, 16, ax + 8, yy + 6, 255);
                    gfx_text_l1(&font_sm, ax + 30, yy + 6, T.text, lb, strlen(lb));
                    ax += bw + 8;
                }
                yy += 40;
            }
            gfx_fill(rx, yy, rw, 1, T.sep); yy += 14;
            if (M.lw != rw) wrap(rw);
            int lh2 = font_ui.height + 6;
            for (int i = 0; i < M.nlines; i++) {
                int py = yy + i * lh2;
                if (py > ly + lh) break;
                if (py + lh2 < ly) continue;
                u32 a = M.lines[i], e = i + 1 < M.nlines ? M.lines[i + 1] : M.tlen;
                while (e > a && (M.text[e - 1] == '\n' || M.text[e - 1] == ' ')) e--;
                color col = M.text[a] == '>' ? T.text3 : T.text;
                gfx_text_l1(&font_ui, rx, py, col, M.text + a, e - a);
            }
        }
        gfx_clip_rect(old);
    }
    /* barre d'état */
    int sy = y + H - STAT_H;
    gfx_fill(x, sy, W_, 1, T.sep);
    gfx_fill(x, sy + 1, W_, STAT_H - 1, T.win);
    gfx_text_ul(&font_sm, x + 10, sy + 6, T.text2, M.status, W_ - 20);
}
static int doc_h(struct window *w) {                                 /* hauteur du message affiché */
    int rw = CW(w) - LIST_W - 48;
    if (M.lw != rw) wrap(rw);
    return 18 + font_big.height + 12 + 78 + (M.natt ? 40 + 34 * (M.natt / 3) : 0) + 14 + M.nlines * (font_ui.height + 6) + 40;
}
static int att_at(struct window *w, int mx, int my) {
    if (!M.natt || !M.text) return -1;
    int rx = LIST_W + 24, rw = CW(w) - LIST_W - 48;
    int yy = TOOL_H + 18 - M.rscroll + font_big.height + 12 + 78, ax = rx;
    for (int i = 0; i < M.natt; i++) {
        char lb[120]; u32 kb = (M.att[i].b64 ? M.att[i].len * 3 / 4 : M.att[i].len) / 1024;
        snprintf(lb, sizeof lb, "%.60s (%u Ko)", M.att[i].name, kb ? kb : 1);
        int bw = text_w_l1(&font_sm, lb, strlen(lb)) + 40;
        if (ax + bw > rx + rw && ax > rx) { ax = rx; yy += 34; }
        if (mx >= ax && mx < ax + bw && my >= yy && my < yy + 28) return i;
        ax += bw + 8;
    }
    return -1;
}
static void do_tb(int i) {
    if (!tb_enabled(i) || M.busy) return;
    switch (i) {
    case 0: compose_open("", "", "", NULL); break;
    case 1: refresh(); break;
    case 2: reply(0); break;
    case 3: reply(1); break;
    case 4: msgbox(M.win, "Courrier", "Supprimer ce message du serveur ?", MB_YESNO, delete_cb, NULL); break;
    }
}
static int mouse(struct window *w, int ev, int mx, int my, int arg) {
    if (M.busy) return 0;
    if (M.view == 1) {
        int h = settings_hit(w, mx, my);
        if (ev == EV_DOWN) {
            if (h >= 0 && h < 7) { if (M.ffocus == 1 && h != 1) guess_servers(); M.ffocus = h; struct ledit *e = &M.f[h]; e->caret = e->len; e->sel = 0; return 1; }
            if (h == 50) { M.fsave = !M.fsave; return 1; }
            if (h == 51) { M.f[2].secret = !M.f[2].secret; return 1; }
            if (h == 60) { settings_apply(); return 1; }
            if (h == 61) { M.view = 0; return 1; }
            M.ffocus = -1; return 1;
        }
        if (h != M.fhover) { M.fhover = h; return 1; }
        return 0;
    }
    int lh = read_h(w);
    int hb = -1;
    if (my >= 8 && my < 40) for (int i = 0; i < 5; i++) if (mx >= tb_x(i) && mx < tb_x(i) + tb_w(i)) hb = i;
    int row = mx < LIST_W && my >= TOOL_H && my < TOOL_H + lh ? M.top + (my - TOOL_H) / ROW_H : -1;
    if (row >= M.nm) row = -1;
    int at = mx > LIST_W ? att_at(w, mx, my) : -1;
    if (ev == EV_WHEEL) {
        if (mx < LIST_W) M.top = CLAMP(M.top + arg * 2, 0, MAX(0, M.nm - lh / ROW_H));
        else M.rscroll = CLAMP(M.rscroll + arg * 60, 0, MAX(0, doc_h(w) - lh));
        return 1;
    }
    if (ev == EV_DOWN) { M.press = hb; if (row >= 0 && row != M.sel) open_msg(row); if (at >= 0) att_save(at); return 1; }
    if (ev == EV_UP) { if (M.press >= 0 && M.press == hb) do_tb(hb); M.press = -1; return 1; }
    if (ev == EV_LEAVE) { hb = -1; row = -1; at = -1; }
    if (hb != M.hbtn || row != M.hover || at != M.hatt) { M.hbtn = hb; M.hover = row; M.hatt = at; return 1; }
    return 0;
}
static void key(struct window *w, struct key_event *k) {
    if (M.busy) return;
    if (M.view == 1) {
        if (k->code == K_TAB) {
            static const int order[7] = { 0, 1, 2, 3, 4, 5, 6 };
            int i = 0; while (i < 7 && order[i] != M.ffocus) i++;
            if (M.ffocus == 1) guess_servers();
            M.ffocus = order[(i + ((k->mods & MOD_SHIFT) ? 6 : 1)) % 7];
            M.f[M.ffocus].caret = M.f[M.ffocus].len;
            win_invalidate(w); return;
        }
        if (k->code == K_ENTER) { settings_apply(); return; }
        if (k->code == K_ESC && acct_ok) { M.view = 0; win_invalidate(w); return; }
        if (M.ffocus >= 0 && ledit_key(&M.f[M.ffocus], k)) win_invalidate(w);
        return;
    }
    int lh = read_h(w);
    if (CTRL_ONLY(k) && k->ch == 'n') { do_tb(0); return; }
    if (CTRL_ONLY(k) && k->ch == 'r') { do_tb(2); return; }
    if (k->code == K_F5) { do_tb(1); return; }
    switch (k->code) {
    case K_DEL: do_tb(4); return;
    case K_UP: if (M.sel > 0) { open_msg(M.sel - 1); if (M.sel < M.top) M.top = M.sel; } return;
    case K_DOWN: if (M.sel + 1 < M.nm) { open_msg(M.sel + 1); if ((M.sel - M.top + 1) * ROW_H > lh) M.top = M.sel - lh / ROW_H + 1; } return;
    case K_PGDN: M.rscroll = CLAMP(M.rscroll + lh - 60, 0, MAX(0, doc_h(w) - lh)); break;
    case K_PGUP: M.rscroll = CLAMP(M.rscroll - lh + 60, 0, MAX(0, doc_h(w) - lh)); break;
    case K_HOME: M.rscroll = 0; break;
    default: if (k->ch == ' ') { M.rscroll = CLAMP(M.rscroll + lh - 60, 0, MAX(0, doc_h(w) - lh)); break; } return;
    }
    win_invalidate(w);
}
static int close(struct window *w) {
    (void)w;
    if (M.busy) return 0;
    if (C.win) win_close(C.win);
    if (C.win) return 0;
    if (is.tcp >= 0) { char e[100]; imap_cmd("LOGOUT", NULL, e); }
    imap_close();
    free_view();
    kfree(M.m); M.m = NULL; M.win = NULL;
    return 1;
}
static const struct winops ops = { draw, mouse, key, close, NULL };

/* ---------- menus ---------- */
enum { ML_NEW = 1, ML_CHECK, ML_ACCT, ML_CLOSE, ML_REPLY, ML_FWD, ML_DEL, ML_ATT, ML_COPY, ML_ABOUT };
static struct menu_item ml_file[] = { { "Nouveau message\tCtrl+N", ML_NEW, 0 }, { "Relever le courrier\tF5", ML_CHECK, 0 }, { "", 0, MI_SEP },
    { "Compte...", ML_ACCT, 0 }, { "", 0, MI_SEP }, { "Fermer\tAlt+F4", ML_CLOSE, 0 } };
static struct menu_item ml_edit[] = { { "Copier le texte du message", ML_COPY, 0 } };
static struct menu_item ml_msg[] = { { "R\xc3\xa9pondre\tCtrl+R", ML_REPLY, 0 }, { "Transf\xc3\xa9rer", ML_FWD, 0 }, { "", 0, MI_SEP },
    { "Enregistrer les pi\xc3\xa8""ces jointes...", ML_ATT, 0 }, { "", 0, MI_SEP }, { "Supprimer\tSuppr", ML_DEL, 0 } };
static struct menu_item ml_help[] = { { "\xc3\x80 propos du Courrier", ML_ABOUT, 0 } };
static const struct mbar_menu ml_bar[] = { { "Fichier", ml_file, 6 }, { "\xc3\x89""dition", ml_edit, 1 }, { "Message", ml_msg, 6 }, { "Aide", ml_help, 1 } };
static struct menubar ml_mb;
static void ml_prepare(void *ctx) {
    (void)ctx;
    int b = M.busy ? MI_OFF : 0, has = M.sel >= 0 && M.text && M.view == 0 ? 0 : MI_OFF;
    ml_file[0].flags = ml_file[1].flags = acct_ok ? b : MI_OFF; ml_file[3].flags = b;
    ml_edit[0].flags = has;
    ml_msg[0].flags = ml_msg[1].flags = ml_msg[5].flags = has | b;
    ml_msg[3].flags = has | b | (M.natt ? 0 : MI_OFF);
}
static void ml_cb(int id, void *ctx) {
    (void)ctx;
    if (!M.win || M.busy) return;
    switch (id) {
    case ML_NEW: do_tb(0); return;
    case ML_CHECK: do_tb(1); return;
    case ML_ACCT: settings_show(); return;
    case ML_CLOSE: win_close(M.win); return;
    case ML_REPLY: do_tb(2); return;
    case ML_FWD: do_tb(3); return;
    case ML_DEL: do_tb(4); return;
    case ML_ATT: for (int i = M.natt - 1; i >= 0; i--) { att_save(i); break; } return;
    case ML_COPY: if (M.text) { clip_set(M.text, M.tlen); show_toast("Texte copi\xc3\xa9"); } return;
    case ML_ABOUT: msgbox(M.win, "Courrier", "Courrier de " OS_REF " : r\xc3\xa9""ception IMAP (bo\xc3\xaete de r\xc3\xa9""ception, 100 derniers messages) et envoi SMTP, "
                          "en texte brut. Pi\xc3\xa8""ces jointes : enregistrement seulement.\nAttention : les certificats des serveurs ne sont pas v\xc3\xa9rifi\xc3\xa9s.", MB_OK, NULL, NULL); return;
    }
}

void mail_open(void) {
    if (M.win) { win_focus(M.win); return; }
    memset(&M, 0, sizeof M);
    M.m = kalloc_try(MAXMSG * sizeof(struct msg));
    if (!M.m) { show_toast("M\xc3\xa9moire insuffisante"); return; }
    M.sel = -1; M.hover = -1; M.hbtn = -1; M.press = -1; M.hatt = -1; M.ffocus = -1; M.fhover = -1;
    M.win = win_create(APP_MAIL, "Courrier", IC_MAIL, 1040, 680 + MBAR_H, &ops, NULL);
    if (!M.win) { kfree(M.m); M.m = NULL; return; }
    M.win->minw = 760; M.win->minh = 420 + MBAR_H;
    ml_mb = (struct menubar){ ml_bar, 4, ml_cb, ml_prepare, NULL, -1, -1 };
    M.win->mbar = &ml_mb;
    cfg_load_acct();
    if (!acct_ok) { settings_show(); strcpy(M.status, "Configurez votre compte de courrier"); return; }
    strcpy(M.status, "Pr\xc3\xaat");
    refresh();
}
u32 mail_mem(void) { return M.win ? MAXMSG * sizeof(struct msg) + M.rawlen + tcap : 0; }
