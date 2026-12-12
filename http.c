/* http.c - connexions (TCP ou TLS) et client HTTP/1.1 : redirections, « chunked », taille connue ou non */
#include "net.h"
#include "version.h"

/* ---------- flux ---------- */
int stream_open(struct stream *s, const char *host, u16 port, int tls, char *err, int errmax) {
    s->tcp = -1; s->tls = NULL;
    if (!net_ready()) { strlcpy(err, "Pas de connexion r\xc3\xa9seau (c\xc3\xa2""ble ou partage USB).", errmax); return -1; }
    u32 ip;
    if (dns_resolve(host, &ip) < 0) { sprintf(err, "Le nom \xc2\xab %.60s \xc2\xbb est introuvable.", host); return -1; }
    int c = tcp_connect(ip, port, 10000);
    if (c < 0) { strlcpy(err, c == -2 ? "Connexion refus\xc3\xa9""e par le serveur." : "Le serveur ne r\xc3\xa9pond pas.", errmax); return -1; }
    s->tcp = c;
    if (tls) {
        s->tls = tls_open(c, host, err, errmax);
        if (!s->tls) { tcp_close(c); s->tcp = -1; return -1; }
    }
    return 0;
}
int stream_send(struct stream *s, const void *d, int len) { return s->tls ? tls_send(s->tls, d, len) : tcp_send(s->tcp, d, len); }
int stream_recv(struct stream *s, void *buf, int max, int ms) { return s->tls ? tls_recv(s->tls, buf, max, ms) : tcp_recv(s->tcp, buf, max, ms); }
void stream_close(struct stream *s) {
    if (s->tls) { tls_close(s->tls); s->tls = NULL; }
    if (s->tcp >= 0) { tcp_close(s->tcp); s->tcp = -1; }
}

/* ---------- adresses ---------- */
struct url { int tls; char host[128]; u16 port; char path[400]; };
static int url_parse(const char *u, struct url *o) {
    o->tls = 0; o->port = 80;
    if (!strncmp(u, "https://", 8)) { o->tls = 1; o->port = 443; u += 8; }
    else if (!strncmp(u, "http://", 7)) u += 7;
    int n = 0;
    while (*u && *u != '/' && *u != ':' && *u != '?' && *u != '#' && n < 127) o->host[n++] = *u++;
    o->host[n] = 0;
    if (!n) return -1;
    for (char *p = o->host; *p; p++) *p = to_lower(*p);
    if (*u == ':') {
        u++; u32 p = 0;
        while (*u >= '0' && *u <= '9') p = p * 10 + (*u++ - '0');
        if (!p || p > 65535) return -1;
        o->port = p;
    }
    n = 0;
    if (*u != '/') o->path[n++] = '/';
    while (*u && *u != '#' && n < 398) {
        u8 c = *u++;
        if (c <= ' ' || c >= 0x7F) { if (n < 395) { sprintf(o->path + n, "%%%02X", c); n += 3; } }   /* espaces, accents */
        else o->path[n++] = c;
    }
    o->path[n] = 0;
    return 0;
}
/* adresse absolue à partir d'un lien (relatif ou non) */
void url_join(const char *base, const char *link, char *out, int max) {
    while (*link == ' ' || *link == '\n' || *link == '\t') link++;
    if (!strncmp(link, "http://", 7) || !strncmp(link, "https://", 8)) { strlcpy(out, link, max); return; }
    if (link[0] == '/' && link[1] == '/') {                     /* même protocole */
        strlcpy(out, !strncmp(base, "https:", 6) ? "https:" : "http:", max); strlcat(out, link, max); return;
    }
    const char *p = strstr(base, "://");
    const char *hs = p ? p + 3 : base;
    const char *pe = hs; while (*pe && *pe != '/' && *pe != '?' && *pe != '#') pe++;
    int hl = pe - base;
    if (link[0] == '#' || !link[0]) {                           /* même page */
        int l = 0; while (base[l] && base[l] != '#') l++;
        if (l >= max) l = max - 1;
        memcpy(out, base, l); out[l] = 0;
        if (link[0] == '#') strlcat(out, link, max);            /* garde l'ancre */
        return;
    }
    if (hl >= max) hl = max - 1;
    memcpy(out, base, hl); out[hl] = 0;
    if (link[0] == '/') { strlcat(out, link, max); return; }
    /* dossier de la page courante */
    char dir[512]; int dl = 0;
    const char *q = pe;
    while (*q && *q != '?' && *q != '#' && dl < 510) dir[dl++] = *q++;
    dir[dl] = 0;
    while (dl > 0 && dir[dl - 1] != '/') dir[--dl] = 0;
    if (!dl) strcpy(dir, "/");
    if (link[0] == '?') { int l2 = 0; const char *q2 = pe; while (q2[l2] && q2[l2] != '?' && q2[l2] != '#') l2++; strlcat(out, "", max); char t[512]; if (l2 > 510) l2 = 510; memcpy(t, pe, l2); t[l2] = 0; strlcat(out, t, max); strlcat(out, link, max); return; }
    /* résout ./ et ../ */
    char path[1024]; strlcpy(path, dir, sizeof path); strlcat(path, link, sizeof path);
    char res[1024]; int rl = 0;
    const char *s = path;
    while (*s) {
        if (s[0] == '/' && s[1] == '.' && s[2] == '.' && (s[3] == '/' || !s[3] || s[3] == '?')) {
            while (rl > 0 && res[rl - 1] != '/') rl--;
            if (rl > 0) rl--;
            s += 3; continue;
        }
        if (s[0] == '/' && s[1] == '.' && (s[2] == '/' || !s[2])) { s += 2; continue; }
        if (rl < 1022) res[rl++] = *s;
        s++;
    }
    res[rl] = 0;
    if (!rl) strcpy(res, "/");
    if (res[0] != '/') strlcat(out, "/", max);
    strlcat(out, res, max);
}

/* ---------- HTTP ---------- */
struct rd { struct stream *s; u8 buf[4096]; int pos, len, eof; };
static int rd_byte(struct rd *r) {
    if (r->pos >= r->len) {
        if (r->eof) return -1;
        int n = stream_recv(r->s, r->buf, sizeof r->buf, 20000);
        if (n <= 0) { r->eof = 1; return -1; }
        r->pos = 0; r->len = n;
    }
    return r->buf[r->pos++];
}
static int rd_line(struct rd *r, char *l, int max) {
    int n = 0, c;
    while ((c = rd_byte(r)) >= 0 && c != '\n') if (c != '\r' && n < max - 1) l[n++] = c;
    l[n] = 0;
    return c < 0 && !n ? -1 : n;
}
static u32 hexnum(const char *s) {
    u32 v = 0;
    for (; *s; s++) {
        int d = *s >= '0' && *s <= '9' ? *s - '0' : *s >= 'a' && *s <= 'f' ? *s - 'a' + 10 : *s >= 'A' && *s <= 'F' ? *s - 'A' + 10 : -1;
        if (d < 0) break;
        v = v * 16 + d;
    }
    return v;
}
static int hdr_is(const char *l, const char *name) {
    int n = strlen(name);
    for (int i = 0; i < n; i++) if (to_lower(l[i]) != name[i]) return 0;
    return l[n] == ':';
}
static const char *hdr_val(const char *l) { while (*l && *l != ':') l++; if (*l) l++; while (*l == ' ') l++; return l; }

static int grow(struct http_result *r, u32 *cap, u32 need, u32 maxlen) {
    if (need <= *cap) return 0;
    if (need > maxlen) return -1;
    u32 nc = *cap ? *cap * 2 : 65536;
    while (nc < need) nc *= 2;
    if (nc > maxlen) nc = maxlen;
    u8 *nb = kalloc_try(nc + 1);
    if (!nb) return -1;
    if (r->body) { memcpy(nb, r->body, r->len); kfree(r->body); }
    r->body = nb; *cap = nc;
    return 0;
}

/* ---------- cookies (en mémoire, jusqu'à l'arrêt) ----------
 * Beaucoup de sites redirigent en boucle si on ne renvoie pas leurs cookies (consentement, session). */
#define NCOOK 64
static struct cookie { char dom[64], name[48], val[200]; u8 used, host_only; u32 age; } cooks[NCOOK];
static u32 cook_clock;
static int dom_match(const char *host, const struct cookie *c) {
    if (!strcmp(host, c->dom)) return 1;
    if (c->host_only) return 0;
    int hl = strlen(host), dl = strlen(c->dom);
    return hl > dl && !strcmp(host + hl - dl, c->dom) && host[hl - dl - 1] == '.';
}
static void cookie_set(const char *host, const char *v) {
    struct cookie c; memset(&c, 0, sizeof c);
    int n = 0;
    while (*v == ' ') v++;
    while (*v && *v != '=' && *v != ';' && n < 47) c.name[n++] = *v++;
    c.name[n] = 0;
    if (*v != '=' || !n) return;
    v++; n = 0;
    while (*v && *v != ';' && n < 199) c.val[n++] = *v++;
    c.val[n] = 0;
    strlcpy(c.dom, host, sizeof c.dom); c.host_only = 1;
    int del = 0;
    while (*v == ';') {                                         /* attributs : Domain, Max-Age=0 */
        v++; while (*v == ' ') v++;
        char a[80]; n = 0;
        while (*v && *v != ';' && n < 79) a[n++] = *v++;
        a[n] = 0;
        for (char *p = a; *p && *p != '='; p++) *p = to_lower(*p);
        if (!strncmp(a, "domain=", 7)) {
            const char *d = a + 7; if (*d == '.') d++;
            char dl[64]; strlcpy(dl, d, sizeof dl); for (char *p = dl; *p; p++) *p = to_lower(*p);
            struct cookie t; strlcpy(t.dom, dl, sizeof t.dom); t.host_only = 0;
            int dot = 0; for (char *p = dl; *p; p++) if (*p == '.') dot = 1;
            if (dom_match(host, &t) && dot) { strlcpy(c.dom, dl, sizeof c.dom); c.host_only = 0; }
        } else if (!strncmp(a, "max-age=", 8) && (a[8] == '0' || a[8] == '-')) del = 1;
    }
    int slot = -1, old = 0;
    for (int i = 0; i < NCOOK; i++) {
        if (cooks[i].used && !strcmp(cooks[i].dom, c.dom) && !strcmp(cooks[i].name, c.name)) { slot = i; break; }
        if (!cooks[i].used && slot < 0) slot = i;
    }
    if (del) { if (slot >= 0 && cooks[slot].used && !strcmp(cooks[slot].name, c.name)) cooks[slot].used = 0; return; }
    if (slot < 0) { for (int i = 1; i < NCOOK; i++) if (cooks[i].age < cooks[old].age) old = i; slot = old; }
    c.used = 1; c.age = ++cook_clock;
    cooks[slot] = c;
}
static void cookie_header(const char *host, char *o, int max) {
    o[0] = 0;
    for (int i = 0; i < NCOOK; i++) {
        if (!cooks[i].used || !dom_match(host, &cooks[i])) continue;
        if ((int)(strlen(o) + strlen(cooks[i].name) + strlen(cooks[i].val) + 4) >= max) break;
        strlcat(o, o[0] ? "; " : "Cookie: ", max);
        strlcat(o, cooks[i].name, max); strlcat(o, "=", max); strlcat(o, cooks[i].val, max);
    }
    if (o[0]) strlcat(o, "\r\n", max);
}
void cookies_clear(void) { memset(cooks, 0, sizeof cooks); }

int http_get(const char *url, struct http_result *r, u32 maxlen, void (*progress)(u32 got, u32 total)) {
    return http_request(url, NULL, r, maxlen, progress);
}
/* GET, ou POST d'un formulaire (post : données « application/x-www-form-urlencoded ») */
int http_request(const char *url, const char *post, struct http_result *r, u32 maxlen, void (*progress)(u32 got, u32 total)) {
    memset(r, 0, sizeof *r);
    strlcpy(r->url, url, sizeof r->url);
    static struct rd rdr;
    for (int hop = 0; hop < 8; hop++) {
        struct url u;
        if (url_parse(r->url, &u) < 0) { strlcpy(r->err, "Adresse invalide.", sizeof r->err); return -1; }
        struct stream s;
        if (stream_open(&s, u.host, u.port, u.tls, r->err, sizeof r->err) < 0) return -1;
        static char req[6144], ck[4096];
        int dp = (u.tls && u.port == 443) || (!u.tls && u.port == 80);
        char hostp[140];
        if (dp) strlcpy(hostp, u.host, sizeof hostp); else sprintf(hostp, "%s:%u", u.host, u.port);
        cookie_header(u.host, ck, sizeof ck);
        int n = sprintf(req, "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: Mozilla/5.0 (" OS_REF ")\r\nAccept: text/html,image/*,*/*\r\n"
                     "Accept-Language: fr,en;q=0.5\r\nAccept-Encoding: identity\r\n%sConnection: close\r\n", post ? "POST" : "GET", u.path, hostp, ck);
        if (post) n += sprintf(req + n, "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: %u\r\n", (u32)strlen(post));
        strcpy(req + n, "\r\n");
        if (stream_send(&s, req, strlen(req)) < 0 || (post && stream_send(&s, post, strlen(post)) < 0)) { stream_close(&s); strlcpy(r->err, "Envoi de la requ\xc3\xaate impossible.", sizeof r->err); return -1; }
        memset(&rdr, 0, sizeof rdr); rdr.s = &s;
        char line[600];
        if (rd_line(&rdr, line, sizeof line) < 0 || strncmp(line, "HTTP/", 5)) { stream_close(&s); strlcpy(r->err, "R\xc3\xa9ponse incompr\xc3\xa9hensible du serveur.", sizeof r->err); return -1; }
        const char *sp = line; while (*sp && *sp != ' ') sp++;
        r->status = 0; while (*sp == ' ') sp++;
        while (*sp >= '0' && *sp <= '9') r->status = r->status * 10 + (*sp++ - '0');
        int chunked = 0; u32 clen = 0xFFFFFFFF;
        char loc[512] = "";
        r->type[0] = 0;
        while (rd_line(&rdr, line, sizeof line) > 0) {
            if (hdr_is(line, "content-length")) { const char *v = hdr_val(line); clen = 0; while (*v >= '0' && *v <= '9') clen = clen * 10 + (*v++ - '0'); }
            else if (hdr_is(line, "transfer-encoding") && strstr(hdr_val(line), "chunked")) chunked = 1;
            else if (hdr_is(line, "location")) strlcpy(loc, hdr_val(line), sizeof loc);
            else if (hdr_is(line, "content-type")) strlcpy(r->type, hdr_val(line), sizeof r->type);
            else if (hdr_is(line, "set-cookie")) cookie_set(u.host, hdr_val(line));
        }
        if (r->status >= 300 && r->status < 400 && loc[0]) {
            stream_close(&s);
            char nu[512]; url_join(r->url, loc, nu, sizeof nu);
            strlcpy(r->url, nu, sizeof r->url);
            if (r->status != 307 && r->status != 308) post = NULL;   /* 301, 302, 303 : on continue en GET */
            continue;
        }
        /* corps */
        u32 cap = 0;
        r->len = 0;
        if (grow(r, &cap, clen != 0xFFFFFFFF && clen < maxlen ? clen + 1 : 65536, maxlen) < 0) { stream_close(&s); strlcpy(r->err, "M\xc3\xa9moire insuffisante.", sizeof r->err); return -1; }
        int too_big = 0;
        for (;;) {
            u32 want;
            if (chunked) {
                if (rd_line(&rdr, line, sizeof line) < 0) break;
                if (!line[0] && rd_line(&rdr, line, sizeof line) < 0) break;
                want = hexnum(line);
                if (!want) break;
            } else want = clen == 0xFFFFFFFF ? 0xFFFFFFFF : clen - r->len;
            if (!want) break;
            u32 got = 0;
            while (got < want) {
                if (rdr.pos >= rdr.len) {
                    if (rdr.eof) break;
                    int n = stream_recv(&s, rdr.buf, sizeof rdr.buf, 20000);
                    if (n <= 0) { rdr.eof = 1; break; }
                    rdr.pos = 0; rdr.len = n;
                }
                u32 n = MIN((u32)(rdr.len - rdr.pos), want - got);
                if (grow(r, &cap, r->len + n + 1, maxlen) < 0) { too_big = 1; break; }
                memcpy(r->body + r->len, rdr.buf + rdr.pos, n);
                r->len += n; rdr.pos += n; got += n;
                if (progress) progress(r->len, chunked || clen == 0xFFFFFFFF ? 0 : clen);
            }
            if (too_big || rdr.eof || !chunked) break;
        }
        stream_close(&s);
        if (r->body) r->body[r->len] = 0;
        if (too_big) { strlcpy(r->err, "Fichier trop grand.", sizeof r->err); return -1; }
        if (clen != 0xFFFFFFFF && r->len < clen) { strlcpy(r->err, "T\xc3\xa9l\xc3\xa9""chargement interrompu.", sizeof r->err); return -1; }
        return 0;
    }
    strlcpy(r->err, "Trop de redirections.", sizeof r->err);
    return -1;
}
