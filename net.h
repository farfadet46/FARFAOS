/* net.h - réseau de FarfaOS : cartes Ethernet, partage de connexion USB, pile IPv4 (ARP, ICMP, UDP,
 * DHCP, DNS, TCP), NTP, HTTP et TLS 1.3. Tout est interrogé (pas d'interruptions). */
#ifndef NET_H
#define NET_H
#include "kernel.h"

/* ---------- interfaces ---------- */
struct netif {
    const char *name;               /* « Intel PRO/1000 », « Realtek RTL8111 »... */
    const char *kind;               /* « Ethernet », « Partage USB » */
    u8 mac[6];
    int (*link)(struct netif *n);   /* câble branché ? */
    int (*send)(struct netif *n, const void *frame, int len);
    void (*poll)(struct netif *n);  /* trames reçues -> net_rx() */
    void *priv;
    int used, gone;
    u32 rx_pkts, tx_pkts, rx_bytes, tx_bytes;
};
struct netif *net_register(const char *name, const char *kind);
void net_unregister(struct netif *n);
void net_rx(struct netif *n, const u8 *frame, int len);
void net_init(void);
int net_present(void);
struct netif *net_if(int i);
void net_poll(void);                /* boucle du bureau et attentes */
void net_log(const char *fmt, ...);
extern char net_logbuf[2048];

/* configuration (adresses en ordre « humain » : 10.0.2.15 = 0x0A00020F) */
struct netcfg {
    struct netif *nif;              /* interface active */
    u32 ip, mask, gw, dns, dns2, server;
    u32 lease, got_at;              /* bail DHCP (s), obtenu à (ms) */
    int state;                      /* 0 pas de lien, 1 DHCP en cours, 2 configuré */
};
extern struct netcfg netcfg;
int net_ready(void);
void ip_str(u32 ip, char *o);
int ip_parse(const char *s, u32 *ip);
u16 net_rand16(void);
u32 net_rand32(void);
void net_random(u8 *p, int n);

/* ---------- protocoles ---------- */
int icmp_ping(u32 ip, int seq, int ms);          /* temps aller-retour en ms, -1 délai dépassé */
int udp_open(u16 port);                          /* port local (0 : au hasard), renvoie un numéro ou -1 */
void udp_close(int s);
int udp_send(int s, u32 ip, u16 port, const void *d, int len);
int udp_recv(int s, void *buf, int max, int ms, u32 *from, u16 *fport);
int dns_resolve(const char *name, u32 *ip);      /* 0 si trouvé */
int ntp_time(u32 *unix_time);
void set_clock_utc(u32 t);                       /* règle l'horloge (heure de Paris) */
void url_join(const char *base, const char *link, char *out, int max);                    /* heure UTC depuis pool.ntp.org */

/* TCP (client) */
int tcp_connect(u32 ip, u16 port, int ms);       /* numéro de connexion ou <0 */
int tcp_send(int c, const void *d, int len);     /* tout envoyé ou <0 */
int tcp_recv(int c, void *buf, int max, int ms); /* >0 octets, 0 fin, -1 erreur, -2 délai */
void tcp_close(int c);

/* connexion « flux » : TCP ou TLS */
struct stream { int tcp; void *tls; };
int stream_open(struct stream *s, const char *host, u16 port, int tls, char *err, int errmax);
int stream_send(struct stream *s, const void *d, int len);
int stream_recv(struct stream *s, void *buf, int max, int ms);
void stream_close(struct stream *s);

/* TLS 1.3 */
void *tls_open(int tcp, const char *host, char *err, int errmax);
int tls_send(void *t, const void *d, int len);
int tls_recv(void *t, void *buf, int max, int ms);
void tls_close(void *t);

/* HTTP(S) : télécharge une adresse ; suit les redirections. Le résultat est alloué (kfree). */
struct http_result {
    int status;
    u8 *body; u32 len;
    char type[64];                  /* Content-Type */
    char url[512];                  /* adresse finale (après redirections) */
    char err[96];
};
int http_get(const char *url, struct http_result *r, u32 maxlen, void (*progress)(u32 got, u32 total));
int http_request(const char *url, const char *post, struct http_result *r, u32 maxlen, void (*progress)(u32 got, u32 total));
void cookies_clear(void);
void net_busy(void (*fn)(void));    /* fonction appelée pendant les attentes (rafraîchir l'écran) */
void net_wait_hook(void);

/* cartes */
int e1000_probe(int b, int d, int f, u32 id);
int rtl8139_probe(int b, int d, int f, u32 id);
int rtl8169_probe(int b, int d, int f, u32 id);

/* utilitaires d'octets */
static inline u16 be16(const u8 *p) { return (u16)(p[0] << 8 | p[1]); }
static inline u32 be32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static inline void wbe16(u8 *p, u16 v) { p[0] = v >> 8; p[1] = v; }
static inline void wbe32(u8 *p, u32 v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
#endif
