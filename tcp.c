/* tcp.c - TCP (client) : connexion, envoi avec réémission, réception dans l'ordre, fermeture.
 * Volontairement simple : pas de mise en file des segments hors d'ordre (l'émetteur les renverra). */
#include "net.h"

u64 usb_deadline(u32 ms);
int usb_expired(u64 dl);
u32 ms_now(void);
int ip_send(u32 dst, u8 proto, const u8 *payload, int len);
u16 net_csum(const void *d, int len, u32 sum);
u32 net_pseudo(u32 src, u32 dst, u8 proto, int len);

#define NTCP 6
#define RBUF 65536
#define SBUF 32768
enum { T_CLOSED, T_SYN, T_EST, T_FINW, T_CLOSEW };
enum { F_FIN = 1, F_SYN = 2, F_RST = 4, F_PSH = 8, F_ACK = 16 };

struct tcb {
    int used, state, err, fin_rcvd;
    u32 rip; u16 lport, rport;
    u32 iss, snd_una, snd_nxt, snd_wnd, rcv_nxt;
    u16 mss;
    u8 *rbuf; u32 rhead, rcount;           /* données reçues non lues (anneau) */
    u8 *sbuf; u32 slen;                    /* données envoyées non acquittées (depuis snd_una) */
    u32 rto, rtime; int retries;
    u32 last_wnd;
};
static struct tcb tcbs[NTCP];

static u32 rfree(struct tcb *c) { return RBUF - c->rcount; }

static void output(struct tcb *c, u8 flags, u32 seq, const u8 *d, int len) {
    static u8 s[1500];
    int hl = (flags & F_SYN) ? 24 : 20;
    wbe16(s, c->lport); wbe16(s + 2, c->rport);
    wbe32(s + 4, seq); wbe32(s + 8, (flags & F_ACK) ? c->rcv_nxt : 0);
    s[12] = (hl / 4) << 4; s[13] = flags;
    u32 w = rfree(c); if (w > 65535) w = 65535;
    wbe16(s + 14, w); c->last_wnd = w;
    wbe16(s + 16, 0); wbe16(s + 18, 0);
    if (flags & F_SYN) { s[20] = 2; s[21] = 4; wbe16(s + 22, 1460); }
    if (len) memcpy(s + hl, d, len);
    wbe16(s + 16, net_csum(s, hl + len, net_pseudo(netcfg.ip, c->rip, 6, hl + len)));
    ip_send(c->rip, 6, s, hl + len);
}
static void send_rst(u32 ip, u16 sport, u16 dport, u32 seq, u32 ack, int with_ack) {
    u8 s[20];
    wbe16(s, dport); wbe16(s + 2, sport); wbe32(s + 4, seq); wbe32(s + 8, ack);
    s[12] = 5 << 4; s[13] = F_RST | (with_ack ? F_ACK : 0); wbe16(s + 14, 0); wbe16(s + 16, 0); wbe16(s + 18, 0);
    wbe16(s + 16, net_csum(s, 20, net_pseudo(netcfg.ip, ip, 6, 20)));
    ip_send(ip, 6, s, 20);
}

void tcp_input(u32 src, u32 dst, const u8 *p, int len) {
    (void)dst;
    if (len < 20) return;
    u16 sport = be16(p), dport = be16(p + 2);
    u32 seq = be32(p + 4), ack = be32(p + 8);
    int hl = (p[12] >> 4) * 4; u8 fl = p[13]; u16 wnd = be16(p + 14);
    if (hl < 20 || hl > len) return;
    const u8 *d = p + hl; int dl = len - hl;
    struct tcb *c = NULL;
    for (int i = 0; i < NTCP; i++)
        if (tcbs[i].used && tcbs[i].state != T_CLOSED && tcbs[i].rip == src && tcbs[i].rport == sport && tcbs[i].lport == dport) { c = &tcbs[i]; break; }
    if (!c) {
        if (!(fl & F_RST)) {
            if (fl & F_ACK) send_rst(src, sport, dport, ack, 0, 0);
            else send_rst(src, sport, dport, 0, seq + dl + ((fl & F_SYN) ? 1 : 0), 1);
        }
        return;
    }
    if (fl & F_RST) { c->err = 1; c->state = T_CLOSED; return; }
    if (c->state == T_SYN) {
        if ((fl & (F_SYN | F_ACK)) == (F_SYN | F_ACK) && ack == c->iss + 1) {
            c->rcv_nxt = seq + 1; c->snd_una = ack; c->snd_wnd = wnd;
            for (int i = 20; i + 1 < hl; ) {                         /* option MSS */
                u8 k = p[i];
                if (k == 0) break;
                if (k == 1) { i++; continue; }
                if (k == 2 && i + 3 < hl) { u16 m = be16(p + i + 2); if (m >= 256 && m < c->mss) c->mss = m; }
                if (p[i + 1] < 2) break;
                i += p[i + 1];
            }
            c->state = T_EST; c->retries = 0; c->rto = 1000;
            output(c, F_ACK, c->snd_nxt, NULL, 0);
        }
        return;
    }
    if (fl & F_ACK) {
        if ((int)(ack - c->snd_una) > 0 && (int)(ack - c->snd_nxt) <= 0) {
            u32 n = ack - c->snd_una;
            if (n > c->slen) n = c->slen;
            memmove(c->sbuf, c->sbuf + n, c->slen - n); c->slen -= n;
            c->snd_una = ack; c->retries = 0; c->rto = 1000; c->rtime = ms_now();
        }
        c->snd_wnd = wnd;
    }
    int need_ack = 0;
    if (dl > 0 || (fl & F_FIN)) {
        if (seq == c->rcv_nxt && !c->fin_rcvd) {
            u32 n = dl;
            if (n > rfree(c)) n = rfree(c);
            for (u32 i = 0; i < n; i++) c->rbuf[(c->rhead + c->rcount + i) % RBUF] = d[i];
            c->rcount += n; c->rcv_nxt += n;
            if ((fl & F_FIN) && n == (u32)dl) {
                c->rcv_nxt++; c->fin_rcvd = 1;
                if (c->state == T_EST) c->state = T_CLOSEW;
            }
        }
        need_ack = 1;                                                /* y compris en double : ACK répété */
    }
    if (need_ack) output(c, F_ACK, c->snd_nxt, NULL, 0);
}

void tcp_timers(void) {
    u32 now = ms_now();
    for (int i = 0; i < NTCP; i++) {
        struct tcb *c = &tcbs[i];
        if (!c->used || c->state == T_CLOSED) continue;
        int pending = c->state == T_SYN || c->slen > 0;
        if (!pending || now - c->rtime < c->rto) continue;
        if (++c->retries > 7) { c->err = 1; c->state = T_CLOSED; continue; }
        c->rtime = now; c->rto = MIN(c->rto * 2, 8000);
        if (c->state == T_SYN) output(c, F_SYN, c->iss, NULL, 0);
        else output(c, F_ACK | F_PSH, c->snd_una, c->sbuf, MIN(c->slen, c->mss));
    }
}

int tcp_connect(u32 ip, u16 port, int ms) {
    if (!net_ready()) return -1;
    struct tcb *c = NULL; int idx = -1;
    for (int i = 0; i < NTCP; i++) if (!tcbs[i].used) { c = &tcbs[i]; idx = i; break; }
    if (!c) return -1;
    u8 *rb = c->rbuf, *sb = c->sbuf;
    memset(c, 0, sizeof *c);
    c->rbuf = rb ? rb : kalloc_try(RBUF); c->sbuf = sb ? sb : kalloc_try(SBUF);
    if (!c->rbuf || !c->sbuf) return -1;
    c->used = 1; c->rip = ip; c->rport = port; c->lport = 49152 + net_rand16() % 16000;
    c->iss = net_rand32(); c->snd_una = c->iss; c->snd_nxt = c->iss + 1;
    c->mss = 1460; c->rto = 1000; c->rtime = ms_now();
    c->state = T_SYN;
    output(c, F_SYN, c->iss, NULL, 0);
    u64 dl = usb_deadline(ms);
    while (c->state == T_SYN && !usb_expired(dl)) { net_poll(); net_wait_hook(); }
    if (c->state != T_EST) {
        int refused = c->err;
        c->used = 0; c->state = T_CLOSED;
        return refused ? -2 : -3;
    }
    return idx;
}

int tcp_send(int ci, const void *data, int len) {
    if (ci < 0 || ci >= NTCP) return -1;
    struct tcb *c = &tcbs[ci];
    const u8 *d = data;
    u64 dl = usb_deadline(30000);
    while (len > 0) {
        if (c->err || (c->state != T_EST && c->state != T_CLOSEW)) return -1;
        u32 inflight = c->snd_nxt - c->snd_una;
        u32 room = SBUF - c->slen, wnd = c->snd_wnd > inflight ? c->snd_wnd - inflight : 0;
        u32 n = MIN((u32)len, MIN(room, MIN(wnd, (u32)c->mss)));
        if (n == 0) {
            if (usb_expired(dl)) return -1;
            net_poll(); net_wait_hook();
            continue;
        }
        memcpy(c->sbuf + c->slen, d, n);
        if (!c->slen) c->rtime = ms_now();
        c->slen += n;
        output(c, F_ACK | F_PSH, c->snd_nxt, d, n);
        c->snd_nxt += n; d += n; len -= n;
        dl = usb_deadline(30000);
    }
    return 0;
}

int tcp_recv(int ci, void *buf, int max, int ms) {
    if (ci < 0 || ci >= NTCP) return -1;
    struct tcb *c = &tcbs[ci];
    u64 dl = usb_deadline(ms);
    for (;;) {
        if (c->rcount) {
            u32 n = MIN((u32)max, c->rcount);
            u8 *o = buf;
            for (u32 i = 0; i < n; i++) o[i] = c->rbuf[(c->rhead + i) % RBUF];
            c->rhead = (c->rhead + n) % RBUF; c->rcount -= n;
            if (c->last_wnd < 8192 && rfree(c) >= 16384 && c->state != T_CLOSED) output(c, F_ACK, c->snd_nxt, NULL, 0);   /* fenêtre rouverte */
            return n;
        }
        if (c->fin_rcvd) return 0;
        if (c->err || c->state == T_CLOSED) return -1;
        if (usb_expired(dl)) return -2;
        net_poll(); net_wait_hook();
    }
}

void tcp_close(int ci) {
    if (ci < 0 || ci >= NTCP) return;
    struct tcb *c = &tcbs[ci];
    if (c->used && (c->state == T_EST || c->state == T_CLOSEW) && !c->err) {
        output(c, F_FIN | F_ACK, c->snd_nxt, NULL, 0);
        c->snd_nxt++;
        u64 dl = usb_deadline(300);                                  /* laisse arriver l'acquittement */
        while (!usb_expired(dl) && c->snd_una != c->snd_nxt && !c->err) net_poll();
    }
    c->state = T_CLOSED; c->used = 0;
}
