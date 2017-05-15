/* SATA v rezimu AHCI: jeden prikaz najednou, bez preruseni */
#include "kernel.h"

/* d->p = registry portu, d->q = pamet: 0 seznam prikazu, 1024 prijate FIS, 2048 tabulka prikazu */
enum { CLB, CLBU, FB, FBU, IS, IE, CMD, RES, TFD, SIG, SSTS, SCTL, SERR, SACT, CI };

static bool stop(volatile u32 *r)
{
    r[CMD] &= ~1u;
    if (!disk_wait(&r[CMD], 1 << 15, 0, 100)) return false;
    r[CMD] &= ~0x10u;
    return disk_wait(&r[CMD], 1 << 14, 0, 100);
}

static void go(volatile u32 *r)
{
    r[SERR] = 0xFFFFFFFF;
    r[IS] = 0xFFFFFFFF;
    r[CMD] |= 0x10;
    r[CMD] |= 1;
}

static int command(Disk *d, u8 cmd, u32 lba, u32 n, void *buf, u32 bytes, bool wr)
{
    volatile u32 *r = d->p;
    volatile u32 *h = d->q, *t = h + 512;
    if (!disk_wait(&r[TFD], 0x88, 0, 500)) return -1;
    h[0] = 5 | (wr ? 1 << 6 : 0) | (bytes ? 1 << 16 : 0);
    h[1] = 0;
    h[2] = (u32)t;
    h[3] = 0;
    t[0] = 0x8027 | cmd << 16;
    t[1] = (lba & 0xFFFFFF) | 0x40000000;
    if (d->ext) t[2] = lba >> 24; else { t[1] |= lba & 0x0F000000; t[2] = 0; }
    t[3] = n;
    t[4] = 0;
    t[32] = (u32)buf;
    t[33] = t[34] = 0;
    t[35] = bytes - 1;
    __asm__ volatile("" ::: "memory");
    r[IS] = 0xFFFFFFFF;
    r[CI] = 1;
    u32 at = ticks;
    while (r[CI] & 1) {
        if (!(r[IS] & 0x78000000) && ticks - at < 3000) continue;
        stop(r);                                    /* chyba: port znovu rozjet */
        go(r);
        return -1;
    }
    return r[TFD] & 0x21 ? -1 : 0;
}

static int rw(Disk *d, u32 lba, u32 n, void *buf, bool wr)
{
    if (d->ext) return command(d, wr ? 0x35 : 0x25, lba, n, buf, n * 512, wr);
    if (lba + n > 0x0FFFFFFF) return -1;
    return command(d, wr ? 0xCA : 0xC8, lba, n, buf, n * 512, wr);
}
static int flush(Disk *d) { return command(d, d->ext ? 0xEA : 0xE7, 0, 0, NULL, 0, false); }

static void port(volatile u32 *r)
{
    static u16 id[256] __attribute__((aligned(4)));
    if ((r[SSTS] & 15) != 3 || !stop(r)) return;
    u8 *m = dma_alloc(4096);
    Disk *d = disk_new("SATA", rw, flush);
    if (!m || !d) return;
    d->p = (void *)r;
    d->q = m;
    r[CLB] = (u32)m; r[CLBU] = 0;
    r[FB] = (u32)m + 1024; r[FBU] = 0;
    r[IE] = 0;
    go(r);
    if (!disk_wait(&r[TFD], 0x80, 0, 1000) || r[SIG] != 0x00000101) return;    /* CD-ROM a podobne */
    if (!command(d, 0xEC, 0, 0, id, 512, false)) ata_ident(d, id);
}

void ahci_init(void)
{
    for (int i = 0; i < npci; i++) {
        const PciDev *p = &pci[i];
        if (p->cls != 0x0106 && !(p->cls == 0x0104 && p->ven == 0x8086)) continue;      /* i Intel v rezimu RAID */
        volatile u32 *g = (u32 *)pci_bar(p, 5);
        if (!g) continue;
        pci_enable(p);
        if (g[9] & 1) {                             /* prevzit radic od BIOSu */
            g[10] |= 2;
            disk_wait(&g[10], 1, 0, 100);
        }
        g[1] |= 1u << 31;
        g[1] &= ~2u;
        for (int k = 0; k < 32; k++) if (g[3] >> k & 1) port(g + 64 + k * 32);
    }
}
