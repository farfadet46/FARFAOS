/* usb.h - pile USB de FarfaOS (contrôleurs xHCI et EHCI, interrogés sans interruptions) */
#ifndef USB_H
#define USB_H
#include "kernel.h"

/* ---------- PCI ---------- */
u32 pci_read32(int b, int d, int f, int off);
void pci_write32(int b, int d, int f, int off, u32 v);
u16 pci_read16(int b, int d, int f, int off);
void pci_write16(int b, int d, int f, int off, u16 v);
u8 pci_read8(int b, int d, int f, int off);
void pci_scan(int (*cb)(int b, int d, int f, u32 id, u32 cls, void *ctx), void *ctx);

/* ---------- temps et mémoire ---------- */
void udelay(u32 us);
void mdelay(u32 ms);
u64 usb_time_us(void);
u64 usb_deadline(u32 ms);
int usb_expired(u64 dl);                     /* horloge (TSC) en microsecondes */
void *dma_alloc(u32 size, u32 align);      /* zéro, aligné ; adresse physique = adresse */
void dma_free(void *p);
#define MMIO32(a) (*(volatile u32 *)(a))

/* ---------- périphériques ---------- */
enum { USB_FS = 1, USB_LS = 2, USB_HS = 3, USB_SS = 4 };   /* mêmes valeurs que le xHCI */
#define USB_MAXDEV 32
#define USB_MAXEP 8

struct usb_dev;
struct usb_ep {
    u8 addr;                /* numéro | 0x80 si IN */
    u8 type;                /* 2 bulk, 3 interruption */
    u16 mps;
    u8 interval;
    void *hc;               /* données du contrôleur pour ce point d'accès */
};
struct usb_hc;
struct usb_hc_ops {
    int (*new_dev)(struct usb_dev *d);                    /* adresse attribuée, EP0 prêt */
    int (*set_mps0)(struct usb_dev *d, int mps);
    int (*control)(struct usb_dev *d, const u8 *setup, void *data, int len, int ms);   /* octets ou <0 */
    int (*config_eps)(struct usb_dev *d, struct usb_ep *eps, int n);
    int (*set_hub)(struct usb_dev *d, int nports, int ttt, int mtt);
    int (*bulk)(struct usb_dev *d, struct usb_ep *ep, void *buf, int len, int ms);       /* octets ou <0 */
    int (*int_submit)(struct usb_dev *d, struct usb_ep *ep, void *buf, int len);
    int (*int_check)(struct usb_dev *d, struct usb_ep *ep);  /* octets reçus, -1 rien, -2 erreur */
    int (*clear_halt)(struct usb_dev *d, struct usb_ep *ep);
    void (*free_dev)(struct usb_dev *d);
    void (*poll)(struct usb_hc *hc);                       /* ports racine : branchements */
};
struct usb_hc {
    const struct usb_hc_ops *ops;
    const char *name;       /* « xHCI », « EHCI » */
    void *priv;
    int index;
};
#define USB_ERR_STALL  (-2)
#define USB_ERR_TIMEOUT (-3)
#define USB_ERR        (-1)

struct usb_dev {
    int used;
    struct usb_hc *hc;
    void *hcd;              /* données du contrôleur pour ce périphérique */
    struct usb_dev *parent; /* concentrateur, ou NULL sur un port racine */
    int port;               /* port (racine ou du concentrateur), à partir de 1 */
    int root_port;
    int speed, addr, depth;
    u32 route;              /* chaîne de routage xHCI */
    struct usb_dev *tt_hub; /* concentrateur haute vitesse qui traduit (périphériques FS/LS) */
    int tt_port;
    u16 mps0, vid, pid;
    u8 cls, sub, proto;
    int kind;               /* 1 concentrateur, 2 stockage, 3 clavier/souris, 5 partage de connexion */
    void *drv;
    char name[40];
};

/* cœur (usb.c) */
void usb_init(void);
void usb_poll(void);                                    /* à appeler souvent (boucle du bureau) */
struct usb_dev *usb_attach(struct usb_hc *hc, struct usb_dev *parent, int port, int speed);
void usb_detach(struct usb_dev *d);
int usb_control(struct usb_dev *d, u8 rt, u8 req, u16 val, u16 idx, void *data, u16 len);
struct usb_hc *usb_register_hc(const struct usb_hc_ops *ops, const char *name, void *priv);
extern int usb_ndev;
extern struct usb_dev usb_devs[USB_MAXDEV];
extern int usb_active;                                  /* au moins un contrôleur pris en charge */
const char *usb_speed_name(int s);

/* contrôleurs */
int xhci_probe(int b, int d, int f);
int ehci_probe(int b, int d, int f);

/* classes */
int hub_init(struct usb_dev *d, const u8 *cfg, int len);
void hub_poll(struct usb_dev *d);
void hub_remove(struct usb_dev *d);
int msc_init(struct usb_dev *d, const u8 *cfg, int len);
void msc_remove(struct usb_dev *d);
int msc_rw(void *m, int write, u32 lba, u32 count, void *buf);
int hid_init(struct usb_dev *d, const u8 *cfg, int len);
void hid_poll(struct usb_dev *d);
void hid_remove(struct usb_dev *d);
int usbnet_init(struct usb_dev *d, const u8 *cfg, int len);
void usbnet_remove(struct usb_dev *d);

/* journal (commande « usb » du Terminal) */
void usb_log(const char *fmt, ...);
extern char usb_logbuf[4096];
#endif
