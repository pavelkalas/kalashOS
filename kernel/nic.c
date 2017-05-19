/* Sitove karty: Intel e1000, Realtek RTL8139 a RTL8168/8111. VirtIO je ve virtio.c.
 * Kazdy ovladac dava jen funkce z Nic; zbytek site (net.c) nevi, jaka karta v pocitaci je. */
#include "kernel.h"

#define BUFSZ 2048
#define barrier() __asm__ volatile("lock; addl $0,(%%esp)" ::: "memory")
static u32 io;                                      /* porty Realteku */
static int rxi, txi;

/* pameti na ramce se berou, az kdyz se karta najde */
static u8 *rxb, *txb;
static bool buffers(int nrx, int ntx) { rxi = txi = 0; return (rxb = dma_alloc(nrx * BUFSZ)) && (txb = dma_alloc(ntx * BUFSZ)); }

/* ---- Intel e1000 ---- */
#define NRX 64
#define NTX 16
typedef struct { u32 addr, hi; u16 len, csum; u8 status, err; u16 special; } __attribute__((packed)) RxD;
typedef struct { u32 addr, hi; u16 len; u8 cso, cmd, status, css; u16 special; } __attribute__((packed)) TxD;
static volatile RxD *rxd;
static volatile TxD *txd;
static volatile u32 *regs;
enum { R_CTRL = 0, R_STATUS = 8, R_ICR = 0xC0, R_IMS = 0xD0, R_IMC = 0xD8, R_RCTL = 0x100, R_TCTL = 0x400, R_TIPG = 0x410,
       R_RDBAL = 0x2800, R_RDBAH = 0x2804, R_RDLEN = 0x2808, R_RDH = 0x2810, R_RDT = 0x2818, R_RXDCTL = 0x2828,
       R_TDBAL = 0x3800, R_TDBAH = 0x3804, R_TDLEN = 0x3808, R_TDH = 0x3810, R_TDT = 0x3818,
       R_MTA = 0x5200, R_RAL = 0x5400, R_RAH = 0x5404 };
#define REG(r) regs[(r) / 4]

static u8 *e_buf(void)
{
    u32 t = ticks;
    while (!(txd[txi].status & 1)) if (ticks - t > 20) return NULL;
    return txb + txi * BUFSZ;
}
static void e_send(u32 len)
{
    txd[txi].len = len;
    txd[txi].status = 0;
    txd[txi].cmd = 0x0B;                            /* EOP | IFCS | RS */
    txi = (txi + 1) % NTX;
    barrier();
    REG(R_TDT) = txi;
}
static int e_recv(u8 **f)
{
    volatile RxD *d = &rxd[rxi];
    if (!(d->status & 1)) return 0;
    *f = rxb + rxi * BUFSZ;
    return (d->status & 2) && !d->err ? d->len : -1;
}
static void e_done(void) { rxd[rxi].status = 0; REG(R_RDT) = rxi; rxi = (rxi + 1) % NRX; }
static bool e_link(void) { return REG(R_STATUS) & 2; }
static bool e_irq(void) { return REG(R_ICR) != 0; }     /* precteni potvrdi preruseni */
static void e_irq_on(void) { REG(R_IMS) = 0xD4; }

static bool e1000(const PciDev *p, Nic *n)
{
    static const u16 ids[] = { 0x100E, 0x100F, 0x1004, 0x1008, 0x100C, 0x1015, 0x1017, 0x10D3 };
    unsigned k = 0;
    while (k < sizeof ids / 2 && ids[k] != p->dev) k++;
    if (p->ven != 0x8086 || k == sizeof ids / 2 || !(regs = (u32 *)pci_bar(p, 0))) return false;
    if (!buffers(NRX, NTX) || !(rxd = dma_alloc(NRX * 16)) || !(txd = dma_alloc(NTX * 16))) return false;
    REG(R_IMC) = 0xFFFFFFFF;
    REG(R_CTRL) |= 1u << 26;                        /* reset */
    cpu_sleep(3);
    REG(R_IMC) = 0xFFFFFFFF;
    (void)REG(R_ICR);
    REG(R_CTRL) = (REG(R_CTRL) | 0x60) & ~(1u << 3 | 1u << 31 | 1u << 7);   /* linka nahoru */
    u32 lo = REG(R_RAL), hi = REG(R_RAH);
    for (int i = 0; i < 6; i++) net.mac[i] = i < 4 ? lo >> i * 8 : hi >> (i - 4) * 8;
    if (!(lo | (hi & 0xFFFF))) return false;
    REG(R_RAH) = hi | 1u << 31;
    for (int i = 0; i < 128; i++) REG(R_MTA + i * 4) = 0;

    for (int i = 0; i < NRX; i++) rxd[i].addr = (u32)(rxb + i * BUFSZ);
    REG(R_RDBAL) = (u32)rxd; REG(R_RDBAH) = 0; REG(R_RDLEN) = NRX * 16;
    REG(R_RDH) = 0; REG(R_RDT) = NRX - 1;
    REG(R_RCTL) = 1u << 1 | 1u << 15 | 1u << 26;    /* prijem, broadcast, bez CRC */
    for (int i = 0; i < NTX; i++) { txd[i].addr = (u32)(txb + i * BUFSZ); txd[i].status = 1; }
    REG(R_TDBAL) = (u32)txd; REG(R_TDBAH) = 0; REG(R_TDLEN) = NTX * 16;
    REG(R_TDH) = 0; REG(R_TDT) = 0;
    REG(R_TIPG) = 0x0060200A;
    REG(R_TCTL) = 1u << 1 | 1u << 3 | 0x0F << 4 | 0x40 << 12;
    *n = (Nic){ p->dev == 0x10D3 ? "Intel 82574L (e1000e)" : "Intel e1000", e_buf, e_send, e_recv, e_done, e_link, e_irq, e_irq_on };
    return true;
}

/* ---- Realtek RTL8139 ---- */
#define RING 32768
static u8 *r9_buf(void)
{
    u32 t = ticks;
    while (!(inl(io + 0x10 + txi * 4) & 0x2000)) if (ticks - t > 20) return NULL;     /* OWN: karta uz ho odeslala */
    return txb + txi * BUFSZ;
}
static void r9_send(u32 len) { barrier(); outl(io + 0x10 + txi * 4, len); txi = (txi + 1) % 4; }
static void r9_start(void)                          /* prijem od zacatku kruhu */
{
    outb(io + 0x37, 0x08);
    outl(io + 0x30, (u32)rxb);
    rxi = 0;
    outb(io + 0x37, 0x0C);
    outw(io + 0x38, 0xFFF0);
    outl(io + 0x44, 7 << 13 | 2 << 11 | 7 << 8 | 0x80 | 8 | 2);      /* 32 KB, ramec vcelku i za koncem, broadcast + nase */
    outl(io + 0x40, 3 << 24 | 6 << 8);
}
static int r9_recv(u8 **f)
{
    if (inb(io + 0x37) & 1) return 0;
    volatile u16 *h = (u16 *)(rxb + rxi);
    int len = h[1];
    if (len == 0xFFF0) return 0;                    /* jeste se kopiruje */
    if (!(h[0] & 1) || len < 18 || len > 1600) { r9_start(); return 0; }
    *f = rxb + rxi + 4;
    return len - 4;
}
static void r9_done(void)
{
    rxi = (rxi + *(volatile u16 *)(rxb + rxi + 2) + 4 + 3) / 4 * 4 % RING;
    outw(io + 0x38, rxi - 16);
}
static bool r9_link(void) { return !(inb(io + 0x58) & 4); }
static bool r_irq(void) { u16 s = inw(io + 0x3E); if (!s || s == 0xFFFF) return false; outw(io + 0x3E, s); return true; }
static void r9_irq_on(void) { outw(io + 0x3C, 0x51); }

static bool r_reset(void)
{
    outw(io + 0x3C, 0);
    outb(io + 0x37, 0x10);
    for (u32 t = ticks; inb(io + 0x37) & 0x10; ) if (ticks - t > 50) return false;
    for (int i = 0; i < 6; i++) net.mac[i] = inb(io + i);
    return true;
}

static bool rtl8139(const PciDev *p, Nic *n)
{
    if (!((p->ven == 0x10EC && (p->dev == 0x8139 || p->dev == 0x8138)) || (p->ven == 0x1186 && p->dev == 0x1300))
        || !(io = pci_port(p, 0))) return false;
    outb(io + 0x52, 0);                             /* probudit */
    if (!r_reset() || !buffers(RING / BUFSZ + 2, 4)) return false;
    for (int i = 0; i < 4; i++) outl(io + 0x20 + i * 4, (u32)(txb + i * BUFSZ));
    r9_start();
    *n = (Nic){ "Realtek RTL8139", r9_buf, r9_send, r9_recv, r9_done, r9_link, r_irq, r9_irq_on };
    return true;
}

/* ---- Realtek RTL8168/8111 a pribuzne ---- */
typedef struct { u32 cmd, vlan, addr, hi; } GD;
#define OWN 0x80000000u
#define EOR 0x40000000u
static volatile GD *grx, *gtx;

static u8 *g_buf(void)
{
    u32 t = ticks;
    while (gtx[txi].cmd & OWN) if (ticks - t > 20) return NULL;
    return txb + txi * BUFSZ;
}
static void g_send(u32 len)
{
    barrier();
    gtx[txi].cmd = OWN | (txi == NTX - 1 ? EOR : 0) | 3u << 28 | len;       /* prvni i posledni cast ramce */
    barrier();
    outb(io + 0x38, 0x40);
    txi = (txi + 1) % NTX;
}
static int g_recv(u8 **f)
{
    u32 c = grx[rxi].cmd;
    if (c & OWN) return 0;
    *f = rxb + rxi * BUFSZ;
    return (c >> 28 & 3) == 3 && !(c & 1u << 21) ? (int)(c & 0x3FFF) - 4 : -1;
}
static void g_give(int i) { grx[i].vlan = 0; barrier(); grx[i].cmd = OWN | (i == NRX - 1 ? EOR : 0) | (BUFSZ - 8); }
static void g_done(void) { g_give(rxi); rxi = (rxi + 1) % NRX; }
static bool g_link(void) { return inb(io + 0x6C) & 2; }
static void g_irq_on(void) { outw(io + 0x3C, 0x35); }       /* prijem, plny kruh, zmena linky */

static void g_phy(bool ocp, int reg, u16 v)
{
    int port = ocp ? 0xB8 : 0x60;                   /* novejsi cipy maji PHY za jinym oknem */
    outl(io + port, ocp ? OWN | (0xA400u + reg * 2) << 15 | v : OWN | (u32)reg << 16 | v);
    for (int i = 0; i < 2000 && (inl(io + port) & OWN); i++) { }
}

static bool rtl8168(const PciDev *p, Nic *n)
{
    static const u16 ids[] = { 0x8168, 0x8161, 0x8169, 0x8167, 0x8136, 0x8129 };
    unsigned k = 0;
    while (k < sizeof ids / 2 && ids[k] != p->dev) k++;
    if (p->ven != 0x10EC || k == sizeof ids / 2 || !(io = pci_port(p, 0)) || !r_reset()) return false;
    if (!buffers(NRX, NTX) || !(grx = dma_alloc(NRX * 16)) || !(gtx = dma_alloc(NTX * 16))) return false;
    u32 xid = inl(io + 0x40) >> 20 & 0x7CF;
    bool newer = xid >= 0x4C0 && xid < 0x600;       /* RTL8168G a dal */
    for (int i = 0; i < NRX; i++) { grx[i].addr = (u32)(rxb + i * BUFSZ); g_give(i); }
    for (int i = 0; i < NTX; i++) gtx[i].addr = (u32)(txb + i * BUFSZ);
    gtx[NTX - 1].cmd = EOR;
    outb(io + 0x50, 0xC0);                          /* odemknout nastaveni */
    outw(io + 0xE0, inw(io + 0xE0) & ~0x60);        /* kontrolni soucty a VLAN si resime sami */
    outw(io + 0xE2, 0);
    outw(io + 0xDA, BUFSZ - 8);
    outb(io + 0xEC, 0x3B);
    outl(io + 0x24, 0); outl(io + 0x20, (u32)gtx);
    outl(io + 0x2C, 0); outl(io + 0x28, 0);
    outl(io + 0xE8, 0); outl(io + 0xE4, (u32)grx);
    if (newer) outl(io + 0xF0, inl(io + 0xF0) & ~(1u << 19));       /* pustit prijem */
    outb(io + 0x37, 0x0C);
    outl(io + 0x40, (inl(io + 0x40) & ~0x700u) | 3 << 24 | 7 << 8);
    outl(io + 0x08, 0); outl(io + 0x0C, 0);
    outl(io + 0x44, (newer ? 0xCF00 : 0xE700) | 8 | 2);
    outb(io + 0x50, 0);
    if (!g_link()) { g_phy(newer, 0x1F, 0); g_phy(newer, 0, 0x1200); }      /* probudit PHY a vyjednat rychlost */
    *n = (Nic){ p->dev == 0x8136 ? "Realtek RTL810xE" : "Realtek RTL8168/8111", g_buf, g_send, g_recv, g_done, g_link, r_irq, g_irq_on };
    return true;
}

bool nic_find(Nic *n)
{
    static bool (*const drv[])(const PciDev *, Nic *) = { virtio_net, e1000, rtl8139, rtl8168 };
    for (int i = 0; i < npci; i++) {
        if (pci[i].cls >> 8 != 2) continue;
        for (unsigned d = 0; d < sizeof drv / sizeof *drv; d++) {
            u32 old = pci_read(pci[i].a + 4) & 0xFFFF;
            pci_write(pci[i].a + 4, (old | 7) & ~0x400u);
            if (!drv[d](&pci[i], n)) { pci_write(pci[i].a + 4, old); continue; }
            int line = pci_read(pci[i].a + 0x3C) & 0xFF;
            if (line > 2 && line < 16 && line != 14 && line != 15) { net_irq_line = line; irq_enable(line); n->irq_on(); }
            return true;
        }
    }
    return false;
}
