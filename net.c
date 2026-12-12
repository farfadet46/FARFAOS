/* net.c - cœur du réseau : interfaces, Ethernet, ARP, IPv4, ICMP, UDP, DHCP, DNS, NTP */
#include "ui.h"
#include "net.h"
#include "usb.h"

u64 usb_deadline(u32 ms);
int usb_expired(u64 dl);
void time_calibrate(void);
void tcp_input(u32 src, u32 dst, const u8 *p, int len);
void tcp_timers(void);
u32 ms_now(void);

#define MAXIF 4
static struct netif ifs[MAXIF];
struct netcfg netcfg;
static u8 bcast[6] = { 255, 255, 255, 255, 255, 255 };

/* ---------- journal ---------- */
char net_logbuf[2048];
static int nloglen;
void net_log(const char *fmt, ...) {
    char b[160];
    __builtin_va_list ap; __builtin_va_start(ap, fmt);
    int n = vsprintf(b, fmt, ap);
    __builtin_va_end(ap);
    if (nloglen + n + 2 >= (int)sizeof net_logbuf) {
        int keep = sizeof net_logbuf / 2;
        memmove(net_logbuf, net_logbuf + nloglen - keep, keep);
        nloglen = keep;
    }
    memcpy(net_logbuf + nloglen, b, n); nloglen += n;
    net_logbuf[nloglen++] = '\n'; net_logbuf[nloglen] = 0;
}

/* ---------- hasard ---------- */
static u32 rs = 0x2545F491;
static u32 rdtsc32(void) { u32 lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return lo ^ (hi << 7); }
u32 net_rand32(void) {
    rs ^= rdtsc32();
    rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5;
    return rs;
}
u16 net_rand16(void) { return net_rand32() >> 8; }
void net_random(u8 *p, int n) {
    static int has_rdrand = -1;
    if (has_rdrand < 0) { u32 a, b, c, d; __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0)); has_rdrand = (c >> 30) & 1; }
    for (int i = 0; i < n; i++) {
        u32 v = net_rand32();
        if (has_rdrand) { u32 r; u8 ok; __asm__ volatile("rdrand %0; setc %1" : "=r"(r), "=qm"(ok)); if (ok) v ^= r; }
        p[i] = v ^ (v >> 11) ^ (v >> 23);
    }
}

/* ---------- adresses ---------- */
void ip_str(u32 ip, char *o) { sprintf(o, "%u.%u.%u.%u", ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255); }
int ip_parse(const char *s, u32 *ip) {
    u32 v = 0;
    for (int k = 0; k < 4; k++) {
        if (*s < '0' || *s > '9') return 0;
        u32 n = 0;
        while (*s >= '0' && *s <= '9') { n = n * 10 + (*s++ - '0'); if (n > 255) return 0; }
        v = (v << 8) | n;
        if (k < 3) { if (*s != '.') return 0; s++; }
    }
    if (*s) return 0;
    *ip = v; return 1;
}
static u16 csum(const void *d, int len, u32 sum) {
    const u8 *p = d;
    while (len > 1) { sum += (p[0] << 8) | p[1]; p += 2; len -= 2; }
    if (len) sum += p[0] << 8;
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return ~sum;
}
u16 net_csum(const void *d, int len, u32 sum) { return csum(d, len, sum); }
u32 net_pseudo(u32 src, u32 dst, u8 proto, int len) {
    return (src >> 16) + (src & 0xFFFF) + (dst >> 16) + (dst & 0xFFFF) + proto + len;
}

/* ---------- interfaces ---------- */
struct netif *net_register(const char *name, const char *kind) {
    for (int i = 0; i < MAXIF; i++) if (!ifs[i].used) {
        memset(&ifs[i], 0, sizeof ifs[i]);
        ifs[i].used = 1; ifs[i].name = name; ifs[i].kind = kind;
        return &ifs[i];
    }
    return NULL;
}
void net_unregister(struct netif *n) {
    if (!n) return;
    if (netcfg.nif == n) { netcfg.nif = NULL; netcfg.state = 0; netcfg.ip = 0; notify("R\xc3\xa9seau d\xc3\xa9""connect\xc3\xa9"); }
    n->used = 0;
}
int net_ready(void) { return netcfg.state == 2 && netcfg.nif; }

static int eth_send(const u8 *dst, u16 type, const u8 *payload, int len) {
    struct netif *n = netcfg.nif;
    if (!n) return -1;
    static u8 f[1600];
    if (len > 1500) return -1;
    memcpy(f, dst, 6); memcpy(f + 6, n->mac, 6); wbe16(f + 12, type);
    memcpy(f + 14, payload, len);
    int tot = 14 + len;
    if (tot < 60) { memset(f + tot, 0, 60 - tot); tot = 60; }
    n->tx_pkts++; n->tx_bytes += tot;
    return n->send(n, f, tot);
}

/* ---------- ARP ---------- */
struct arpent { u32 ip; u8 mac[6]; u32 t; };
static struct arpent arpc[16];
static int in_poll;
/* Paquets en attente d'une réponse ARP : depuis la boucle réseau (NTP, réponses ICMP, TCP...),
 * on ne peut pas attendre la réponse (net_poll ne se rappelle pas lui-même), et attendre
 * bloquerait tout l'affichage. Le paquet est gardé et part dès que la réponse arrive. */
#define NPEND 4
static struct { u32 hop, t; int len; u8 d[1500]; } pend[NPEND];
static void arp_store(u32 ip, const u8 *mac) {
    int k = 0;
    for (int i = 0; i < 16; i++) {
        if (arpc[i].ip == ip) { k = i; break; }
        if (arpc[i].t < arpc[k].t) k = i;
    }
    arpc[k].ip = ip; memcpy(arpc[k].mac, mac, 6); arpc[k].t = ms_now() | 1;
    for (int i = 0; i < NPEND; i++)
        if (pend[i].len && pend[i].hop == ip) { int n = pend[i].len; pend[i].len = 0; eth_send(mac, 0x0800, pend[i].d, n); }
}
static void arp_request(u32 ip) {
    u8 p[28];
    wbe16(p, 1); wbe16(p + 2, 0x0800); p[4] = 6; p[5] = 4; wbe16(p + 6, 1);
    memcpy(p + 8, netcfg.nif->mac, 6); wbe32(p + 14, netcfg.ip);
    memset(p + 18, 0, 6); wbe32(p + 24, ip);
    eth_send(bcast, 0x0806, p, 28);
}
static void arp_input(const u8 *p, int len) {
    if (len < 28 || be16(p) != 1 || be16(p + 2) != 0x0800) return;
    u32 sip = be32(p + 14), tip = be32(p + 24);
    if (sip) arp_store(sip, p + 8);
    if (be16(p + 6) == 1 && netcfg.ip && tip == netcfg.ip) {        /* qui a mon adresse ? */
        u8 r[28];
        wbe16(r, 1); wbe16(r + 2, 0x0800); r[4] = 6; r[5] = 4; wbe16(r + 6, 2);
        memcpy(r + 8, netcfg.nif->mac, 6); wbe32(r + 14, netcfg.ip);
        memcpy(r + 18, p + 8, 6); wbe32(r + 24, sip);
        eth_send(p + 8, 0x0806, r, 28);
    }
}
static int arp_lookup(u32 ip, u8 *mac) {
    if (ip == 0xFFFFFFFF) { memcpy(mac, bcast, 6); return 1; }
    for (int i = 0; i < 16; i++) if (arpc[i].ip == ip && arpc[i].t) { memcpy(mac, arpc[i].mac, 6); return 1; }
    for (int tries = 0; tries < 3; tries++) {
        arp_request(ip);
        u64 dl = usb_deadline(700);
        while (!usb_expired(dl)) {
            net_poll();
            for (int i = 0; i < 16; i++) if (arpc[i].ip == ip && arpc[i].t) { memcpy(mac, arpc[i].mac, 6); return 1; }
        }
    }
    return 0;
}

/* ---------- IPv4 ---------- */
static u16 ip_id;
int ip_send(u32 dst, u8 proto, const u8 *payload, int len) {
    if (!netcfg.nif || len > 1480) return -1;
    static u8 pk[1500];
    u8 *h = pk;
    h[0] = 0x45; h[1] = 0; wbe16(h + 2, 20 + len); wbe16(h + 4, ++ip_id); wbe16(h + 6, 0x4000);
    h[8] = 64; h[9] = proto; wbe16(h + 10, 0); wbe32(h + 12, netcfg.ip); wbe32(h + 16, dst);
    wbe16(h + 10, csum(h, 20, 0));
    memcpy(pk + 20, payload, len);
    u32 hop = dst;
    if (dst != 0xFFFFFFFF && (dst & netcfg.mask) != (netcfg.ip & netcfg.mask)) hop = netcfg.gw;
    u8 mac[6];
    if (in_poll && hop != 0xFFFFFFFF) {              /* dans la boucle réseau : jamais d'attente */
        for (int i = 0; i < 16; i++) if (arpc[i].ip == hop && arpc[i].t) return eth_send(arpc[i].mac, 0x0800, pk, 20 + len);
        u32 now = ms_now();
        int k = 0;
        for (int i = 0; i < NPEND; i++) {
            if (!pend[i].len || now - pend[i].t > 3000) { k = i; break; }
            if ((int)(pend[i].t - pend[k].t) < 0) k = i;   /* file pleine : remplace le plus ancien */
        }
        pend[k].hop = hop; pend[k].t = now; pend[k].len = 20 + len; memcpy(pend[k].d, pk, 20 + len);
        arp_request(hop);
        return len;
    }
    if (!arp_lookup(hop, mac)) return -1;
    return eth_send(mac, 0x0800, pk, 20 + len);
}

/* ---------- ICMP ---------- */
static volatile int ping_got; static u16 ping_seq;
static void icmp_input(u32 src, const u8 *p, int len) {
    if (len < 8) return;
    if (p[0] == 8) {                                               /* demande d'écho : réponse */
        static u8 r[1480];
        if (len > 1480) return;
        memcpy(r, p, len); r[0] = 0; wbe16(r + 2, 0); wbe16(r + 2, csum(r, len, 0));
        ip_send(src, 1, r, len);
    } else if (p[0] == 0 && be16(p + 4) == 0x4D49 && be16(p + 6) == ping_seq) ping_got = 1;
}
int icmp_ping(u32 ip, int seq, int ms) {
    u8 p[40];
    p[0] = 8; p[1] = 0; wbe16(p + 2, 0); wbe16(p + 4, 0x4D49); wbe16(p + 6, seq);
    for (int i = 8; i < 40; i++) p[i] = 'a' + i % 26;
    wbe16(p + 2, csum(p, 40, 0));
    ping_seq = seq; ping_got = 0;
    u64 t0 = usb_time_us();
    if (ip_send(ip, 1, p, 40) < 0) return -1;
    u64 dl = usb_deadline(ms);
    while (!usb_expired(dl)) {
        net_poll();
        if (ping_got) return (int)((u32)(usb_time_us() - t0) / 1000);
    }
    return -1;
}

/* ---------- UDP ---------- */
#define NUDP 8
#define UQ 4
struct udpsock { int used; u16 port; struct { int len; u32 ip; u16 port; u8 d[1480]; } q[UQ]; int qh, qt; };
static struct udpsock *us;
int udp_open(u16 port) {
    if (!us) { us = kalloc_try(NUDP * sizeof *us); if (!us) return -1; }
    for (int i = 0; i < NUDP; i++) if (!us[i].used) {
        memset(&us[i], 0, sizeof us[i]);
        us[i].used = 1; us[i].port = port ? port : 49152 + net_rand16() % 16000;
        return i;
    }
    return -1;
}
void udp_close(int s) { if (us && s >= 0 && s < NUDP) us[s].used = 0; }
int udp_send(int s, u32 ip, u16 port, const void *d, int len) {
    if (!us || s < 0 || len > 1472) return -1;
    static u8 p[1480];
    wbe16(p, us[s].port); wbe16(p + 2, port); wbe16(p + 4, 8 + len); wbe16(p + 6, 0);
    memcpy(p + 8, d, len);
    u16 c = csum(p, 8 + len, net_pseudo(netcfg.ip, ip, 17, 8 + len));
    wbe16(p + 6, c ? c : 0xFFFF);
    return ip_send(ip, 17, p, 8 + len);
}
static void dhcp_input(const u8 *p, int len);
static void udp_input(u32 src, const u8 *p, int len) {
    if (len < 8) return;
    u16 sp = be16(p), dp = be16(p + 2), ul = be16(p + 4);
    if (ul < 8 || ul > len) return;
    if (dp == 68 && sp == 67) { dhcp_input(p + 8, ul - 8); return; }
    if (!us) return;
    for (int i = 0; i < NUDP; i++) {
        struct udpsock *u = &us[i];
        if (!u->used || u->port != dp) continue;
        if ((u->qh + 1) % UQ == u->qt) return;                      /* file pleine */
        u->q[u->qh].len = ul - 8; u->q[u->qh].ip = src; u->q[u->qh].port = sp;
        memcpy(u->q[u->qh].d, p + 8, ul - 8);
        u->qh = (u->qh + 1) % UQ;
        return;
    }
}
int udp_recv(int s, void *buf, int max, int ms, u32 *from, u16 *fport) {
    if (!us || s < 0) return -1;
    u64 dl = usb_deadline(ms);
    struct udpsock *u = &us[s];
    for (;;) {
        if (u->qh != u->qt) {
            int n = MIN(max, u->q[u->qt].len);
            memcpy(buf, u->q[u->qt].d, n);
            if (from) *from = u->q[u->qt].ip;
            if (fport) *fport = u->q[u->qt].port;
            u->qt = (u->qt + 1) % UQ;
            return n;
        }
        if (usb_expired(dl)) return -1;
        net_poll();
    }
}

/* ---------- réception ---------- */
static void ip_input(const u8 *p, int len) {
    if (len < 20 || (p[0] >> 4) != 4) return;
    int hl = (p[0] & 15) * 4, tl = be16(p + 2);
    if (hl < 20 || tl > len || tl < hl) return;
    if (be16(p + 6) & 0x3FFF) return;                               /* fragments : non gérés */
    u32 src = be32(p + 12), dst = be32(p + 16);
    if (netcfg.ip && dst != netcfg.ip && dst != 0xFFFFFFFF && (dst | ~netcfg.mask) != 0xFFFFFFFF) return;
    const u8 *d = p + hl; int dl = tl - hl;
    if (p[9] == 1) icmp_input(src, d, dl);
    else if (p[9] == 17) udp_input(src, d, dl);
    else if (p[9] == 6) tcp_input(src, dst, d, dl);
}
void net_rx(struct netif *n, const u8 *f, int len) {
    if (len < 14) return;
    n->rx_pkts++; n->rx_bytes += len;
    if (n != netcfg.nif) return;
    u16 t = be16(f + 12);
    if (t == 0x0806) arp_input(f + 14, len - 14);
    else if (t == 0x0800) ip_input(f + 14, len - 14);
}

/* ---------- DHCP ---------- */
static u32 dhcp_xid, dhcp_offer, dhcp_srv, dhcp_next;
static int dhcp_tries;
static void dhcp_send(int type) {
    static u8 p[300];
    memset(p, 0, sizeof p);
    p[0] = 1; p[1] = 1; p[2] = 6; wbe32(p + 4, dhcp_xid); wbe16(p + 10, 0x8000);   /* réponse en diffusion */
    if (netcfg.state == 2) wbe32(p + 12, netcfg.ip);
    memcpy(p + 28, netcfg.nif->mac, 6);
    wbe32(p + 236, 0x63825363);
    u8 *o = p + 240;
    *o++ = 53; *o++ = 1; *o++ = type;
    *o++ = 61; *o++ = 7; *o++ = 1; memcpy(o, netcfg.nif->mac, 6); o += 6;
    *o++ = 12; *o++ = 7; memcpy(o, "farfaos", 7); o += 7;
    if (type == 3 && netcfg.state != 2) {
        *o++ = 50; *o++ = 4; wbe32(o, dhcp_offer); o += 4;
        *o++ = 54; *o++ = 4; wbe32(o, dhcp_srv); o += 4;
    }
    *o++ = 55; *o++ = 4; *o++ = 1; *o++ = 3; *o++ = 6; *o++ = 51;
    *o++ = 255;
    /* en-têtes UDP/IP faits à la main : pas encore d'adresse */
    static u8 pk[600];
    int ulen = 8 + (o - p);
    u8 *h = pk, *u = pk + 20;
    wbe16(u, 68); wbe16(u + 2, 67); wbe16(u + 4, ulen); wbe16(u + 6, 0);
    memcpy(u + 8, p, o - p);
    h[0] = 0x45; h[1] = 0; wbe16(h + 2, 20 + ulen); wbe16(h + 4, ++ip_id); wbe16(h + 6, 0);
    h[8] = 64; h[9] = 17; wbe16(h + 10, 0);
    u32 src = netcfg.state == 2 ? netcfg.ip : 0;
    wbe32(h + 12, src); wbe32(h + 16, 0xFFFFFFFF);
    wbe16(h + 10, csum(h, 20, 0));
    u16 c = csum(u, ulen, net_pseudo(src, 0xFFFFFFFF, 17, ulen));
    wbe16(u + 6, c ? c : 0xFFFF);
    eth_send(bcast, 0x0800, pk, 20 + ulen);
}
static void dhcp_input(const u8 *p, int len) {
    if (len < 240 || p[0] != 2 || be32(p + 4) != dhcp_xid || be32(p + 236) != 0x63825363) return;
    int type = 0; u32 mask = 0xFFFFFF00, gw = 0, dns = 0, dns2 = 0, srv = 0, lease = 3600;
    for (int i = 240; i < len && p[i] != 255; ) {
        if (p[i] == 0) { i++; continue; }
        u8 o = p[i], l = p[i + 1]; const u8 *v = p + i + 2;
        if (i + 2 + l > len) break;
        if (o == 53 && l >= 1) type = v[0];
        if (o == 1 && l >= 4) mask = be32(v);
        if (o == 3 && l >= 4) gw = be32(v);
        if (o == 6 && l >= 4) { dns = be32(v); if (l >= 8) dns2 = be32(v + 4); }
        if (o == 51 && l >= 4) lease = be32(v);
        if (o == 54 && l >= 4) srv = be32(v);
        i += 2 + l;
    }
    if (type == 2 && netcfg.state == 1) {                           /* OFFER -> REQUEST */
        dhcp_offer = be32(p + 16); dhcp_srv = srv;
        dhcp_send(3);
        dhcp_next = ms_now() + 3000;
    } else if (type == 5) {                                         /* ACK */
        int was = netcfg.state == 2;
        netcfg.ip = be32(p + 16); netcfg.mask = mask; netcfg.gw = gw; netcfg.dns = dns; netcfg.dns2 = dns2;
        netcfg.server = srv; netcfg.lease = lease < 60 ? 60 : lease; netcfg.got_at = ms_now();
        netcfg.state = 2;
        char a[20]; ip_str(netcfg.ip, a);
        net_log("DHCP : %s (%s)", a, netcfg.nif->name);
        if (netcfg.gw) arp_request(netcfg.gw);                      /* routeur connu d'avance */
        if (!was) {
            static char m[80];
            sprintf(m, "Connect\xc3\xa9 \xc3\xa0 Internet (%s)", netcfg.nif->kind);
            notify(m);
        }
    } else if (type == 6) { netcfg.state = 1; dhcp_next = 0; }      /* NAK : on recommence */
}
static void dhcp_tick(void) {
    u32 now = ms_now();
    if (netcfg.state == 1 && (int)(now - dhcp_next) >= 0) {
        dhcp_xid = net_rand32();
        dhcp_send(1);
        dhcp_tries++;
        dhcp_next = now + (dhcp_tries < 4 ? 3000 : 10000);
    } else if (netcfg.state == 2 && now - netcfg.got_at > netcfg.lease * 500) {   /* moitié du bail : renouvelle */
        dhcp_xid = net_rand32();
        netcfg.got_at = now - netcfg.lease * 400;                   /* nouvel essai dans 0,1 bail */
        dhcp_send(3);
    }
}

/* ---------- boucle ---------- */
static int ntp_state, ntp_sock = -1, ntp_tries;
int net_autotime = 1;
static void ntp_auto(void);
static u32 last_link_check;
int net_off;
void net_poll(void) {
    if (in_poll) return;
    in_poll = 1;
    for (int i = 0; i < MAXIF; i++) if (ifs[i].used && !ifs[i].gone) ifs[i].poll(&ifs[i]);
    u32 now = ms_now();
    if (net_off) {                                   /* réseau désactivé : les paquets reçus sont ignorés */
        if (netcfg.nif) { netcfg.nif = NULL; netcfg.state = 0; netcfg.ip = 0; }
        in_poll = 0;
        return;
    }
    if (now - last_link_check >= 500) {
        last_link_check = now;
        /* interface active : la première qui a un lien */
        struct netif *best = NULL;
        for (int i = 0; i < MAXIF && !best; i++) if (ifs[i].used && !ifs[i].gone && ifs[i].link(&ifs[i])) best = &ifs[i];
        if (best != netcfg.nif || (best && netcfg.state == 0)) {
            if (netcfg.nif && netcfg.state == 2 && !best) notify("C\xc3\xa2""ble r\xc3\xa9seau d\xc3\xa9""branch\xc3\xa9");
            netcfg.nif = best; netcfg.ip = 0; netcfg.state = best ? 1 : 0;
            dhcp_tries = 0; dhcp_next = 0;
            memset(arpc, 0, sizeof arpc);
            if (best) net_log("lien actif : %s", best->name);
        }
    }
    if (netcfg.nif) { dhcp_tick(); tcp_timers(); if (netcfg.state == 2 && net_autotime && ntp_state != 3) ntp_auto(); }
    in_poll = 0;
}
static void (*busy_fn)(void);
void net_busy(void (*fn)(void)) { busy_fn = fn; }
void net_wait_hook(void) { if (busy_fn) busy_fn(); }

/* ---------- DNS ---------- */
struct dnsent { char name[64]; u32 ip, t; };
static struct dnsent dnsc[16];
static int dns_build(const char *name, u16 id, u8 *q) {
    wbe16(q, id); wbe16(q + 2, 0x0100); wbe16(q + 4, 1); memset(q + 6, 0, 6);
    int n = 12;
    const char *s = name;
    while (*s) {
        const char *e = s; while (*e && *e != '.') e++;
        int l = e - s;
        if (l < 1 || l > 63 || n + l + 6 > 290) return -1;
        q[n++] = l; memcpy(q + n, s, l); n += l;
        s = *e ? e + 1 : e;
    }
    q[n++] = 0; wbe16(q + n, 1); wbe16(q + n + 2, 1); n += 4;
    return n;
}
/* 0 : adresse trouvée, -2 : nom inexistant, -3 : réponse sans adresse, -1 : pas notre réponse */
static int dns_parse(const u8 *r, int rl, u16 id, u32 *ip) {
    if (rl < 12 || be16(r) != id) return -1;
    if ((r[3] & 15) == 3) return -2;
    int an = be16(r + 6), p = 12;
    for (int k = be16(r + 4); k > 0; k--) {
        while (p < rl && r[p] && !(r[p] & 0xC0)) p += r[p] + 1;
        p += (p < rl && (r[p] & 0xC0)) ? 2 : 1; p += 4;
    }
    for (; an > 0 && p + 10 <= rl; an--) {
        while (p < rl && r[p] && !(r[p] & 0xC0)) p += r[p] + 1;
        p += (p < rl && (r[p] & 0xC0)) ? 2 : 1;
        if (p + 10 > rl) break;
        u16 type = be16(r + p), cls = be16(r + p + 2), dlen = be16(r + p + 8);
        p += 10;
        if (type == 1 && cls == 1 && dlen == 4 && p + 4 <= rl) { *ip = be32(r + p); return 0; }
        p += dlen;
    }
    return -3;
}
static int dns_query(u32 server, const char *name, u32 *ip) {
    u8 q[300];
    u16 id = net_rand16();
    int n = dns_build(name, id, q);
    if (n < 0) return -1;
    int sk = udp_open(0);
    if (sk < 0) return -1;
    static u8 r[1480];
    int found = -1;
    for (int tries = 0; tries < 3 && found == -1; tries++) {
        if (udp_send(sk, server, 53, q, n) < 0) continue;
        u64 dl = usb_deadline(1500);
        while (!usb_expired(dl) && found == -1) {
            u32 from; u16 fp;
            int rl = udp_recv(sk, r, sizeof r, 100, &from, &fp);
            if (rl > 0) found = dns_parse(r, rl, id, ip);
        }
    }
    udp_close(sk);
    return found == 0 ? 0 : -1;
}
int dns_resolve(const char *name, u32 *ip) {
    if (ip_parse(name, ip)) return 0;
    if (!stricmp(name, "localhost")) { *ip = 0x7F000001; return 0; }
    for (int i = 0; i < 16; i++) if (dnsc[i].t && !stricmp(dnsc[i].name, name) && ms_now() - dnsc[i].t < 600000) { *ip = dnsc[i].ip; return 0; }
    if (!net_ready() || strlen(name) > 63) return -1;
    int r = dns_query(netcfg.dns, name, ip);
    if (r < 0 && netcfg.dns2) r = dns_query(netcfg.dns2, name, ip);
    if (r < 0 && netcfg.dns != 0x01010101) r = dns_query(0x01010101, name, ip);   /* 1.1.1.1 en secours */
    if (r == 0) {
        int k = 0;
        for (int i = 0; i < 16; i++) if (dnsc[i].t < dnsc[k].t) k = i;
        strlcpy(dnsc[k].name, name, 64); dnsc[k].ip = *ip; dnsc[k].t = ms_now() | 1;
    }
    return r;
}

/* ---------- NTP ---------- */
int ntp_time(u32 *unix_time) {
    static const char *servers[] = { "pool.ntp.org", "time.google.com", "time.cloudflare.com" };
    for (int k = 0; k < 3; k++) {
        u32 ip;
        if (dns_resolve(servers[k], &ip) < 0) continue;
        int sk = udp_open(0);
        if (sk < 0) return -1;
        u8 q[48]; memset(q, 0, 48); q[0] = 0x23;                   /* version 4, client */
        u8 r[64];
        for (int t = 0; t < 2; t++) {
            udp_send(sk, ip, 123, q, 48);
            u32 from; u16 fp;
            int n = udp_recv(sk, r, sizeof r, 1500, &from, &fp);
            if (n >= 48 && (r[0] & 7) == 4) {
                u32 secs = be32(r + 40);
                udp_close(sk);
                if (!secs) break;
                *unix_time = secs - 2208988800u;
                return 0;
            }
        }
        udp_close(sk);
    }
    return -1;
}

/* ---------- mise à l'heure automatique (une fois, après la connexion), sans bloquer ---------- */
static u32 ntp_t, ntp_ip; static u16 ntp_id;
static void ntp_auto(void) {
    u32 now = ms_now();
    static u8 r[600];
    if (ntp_state == 1 || ntp_state == 2) {
        u32 from; u16 fp;
        int rl;
        while (us && ntp_sock >= 0 && us[ntp_sock].qh != us[ntp_sock].qt) {
            rl = MIN(600, us[ntp_sock].q[us[ntp_sock].qt].len);
            memcpy(r, us[ntp_sock].q[us[ntp_sock].qt].d, rl); from = us[ntp_sock].q[us[ntp_sock].qt].ip; fp = us[ntp_sock].q[us[ntp_sock].qt].port;
            us[ntp_sock].qt = (us[ntp_sock].qt + 1) % UQ;
            (void)from;
            if (ntp_state == 1 && fp == 53 && dns_parse(r, rl, ntp_id, &ntp_ip) == 0) {
                u8 q[48]; memset(q, 0, 48); q[0] = 0x23;
                udp_send(ntp_sock, ntp_ip, 123, q, 48);
                ntp_state = 2; ntp_t = now;
            } else if (ntp_state == 2 && fp == 123 && rl >= 48 && (r[0] & 7) == 4 && be32(r + 40)) {
                set_clock_utc(be32(r + 40) - 2208988800u);
                net_log("heure mise a jour (NTP)");
                ntp_state = 3; udp_close(ntp_sock); ntp_sock = -1;
                return;
            }
        }
        if (now - ntp_t > 3000) {                                   /* délai : nouvel essai (3 au plus) */
            if (++ntp_tries >= 3) { ntp_state = 3; udp_close(ntp_sock); ntp_sock = -1; return; }
            ntp_state = 0;
        }
    }
    if (ntp_state == 0) {
        if (ntp_sock < 0) ntp_sock = udp_open(0);
        if (ntp_sock < 0) { ntp_state = 3; return; }
        u8 q[300]; ntp_id = net_rand16();
        int n = dns_build("pool.ntp.org", ntp_id, q);
        udp_send(ntp_sock, netcfg.dns, 53, q, n);
        ntp_state = 1; ntp_t = now;
    }
}

/* ---------- démarrage : recherche des cartes ---------- */
static int scan_cb(int b, int d, int f, u32 id, u32 cls, void *ctx) {
    (void)ctx;
    if ((cls >> 8) != 0x0200) return 0;                            /* contrôleur Ethernet */
    u16 v = id & 0xFFFF, dev = id >> 16;
    int ok = 0;
    if (v == 0x8086) ok = e1000_probe(b, d, f, id);
    else if (v == 0x10EC && dev == 0x8139) ok = rtl8139_probe(b, d, f, id);
    else if (v == 0x10EC) ok = rtl8169_probe(b, d, f, id);
    if (!ok) net_log("carte Ethernet %04x:%04x non prise en charge", v, dev);
    return 0;
}
struct netif *net_if(int i) { return i >= 0 && i < MAXIF && ifs[i].used ? &ifs[i] : NULL; }
int net_present(void) { for (int i = 0; i < MAXIF; i++) if (ifs[i].used) return 1; return 0; }
void net_init(void) {
    time_calibrate();
    pci_scan(scan_cb, NULL);
}

/* ---------- heure : temps UTC -> heure de Paris (heure d'été européenne) ---------- */
static void civil(u32 days, int *y, int *m, int *d) {        /* jours depuis le 1/1/1970 */
    int z = days + 719468, era = z / 146097, doe = z - era * 146097;
    int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int yy = yoe + era * 400, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1; *m = mp < 10 ? mp + 3 : mp - 9; *y = yy + (*m <= 2);
}
static u32 days_from(int y, int m, int d) {
    y -= m <= 2; int era = y / 400, yoe = y - era * 400;
    int doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
static u32 last_sunday(int y, int m) {                         /* jour (depuis 1970) du dernier dimanche du mois */
    u32 d = days_from(y, m, 31);
    return d - (d + 4) % 7;                                    /* 1/1/1970 = jeudi */
}
void set_clock_utc(u32 t) {
    int y, m, d;
    civil(t / 86400, &y, &m, &d);
    u32 start = last_sunday(y, 3) * 86400 + 3600, end = last_sunday(y, 10) * 86400 + 3600;
    t += (t >= start && t < end) ? 7200 : 3600;
    civil(t / 86400, &y, &m, &d);
    struct datetime dt = { y, m, d, (t % 86400) / 3600, (t % 3600) / 60, t % 60 };
    rtc_write(&dt);
}
