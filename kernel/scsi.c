/* Prikazy SCSI spolecne pro vsechny radice a dva z nich: LSI/Symbios 53C8xx a VMware PVSCSI */
#include "kernel.h"

/* d->a = cislo zarizeni, d->b = LUN, d->send posle prikaz a vrati stav (0 = dobre, -1 = neodpovida) */
static int cmd10(Disk *d, u8 op, u32 lba, u32 n, void *buf, bool wr)
{
    u8 c[10] = { op, 0, lba >> 24, lba >> 16, lba >> 8, lba, 0, n >> 8, n, 0 };
    return d->send(d, c, 10, buf, n * 512, wr) ? -1 : 0;
}
static int rw(Disk *d, u32 lba, u32 n, void *buf, bool wr) { return cmd10(d, wr ? 0x2A : 0x28, lba, n, buf, wr); }
static int flush(Disk *d) { return cmd10(d, 0x35, 0, 0, NULL, false); }

/* zeptat se zarizeni 'target', jestli je to disk */
void scsi_probe(const char *bus, int (*send)(Disk *, const u8 *, int, void *, u32, bool), void *ctx, int target)
{
    static u8 b[64] __attribute__((aligned(64)));
    for (int lun = 0; lun < 8; lun++) {
        Disk *d = disk_new(bus, rw, flush);
        if (!d) return;
        d->send = send;
        d->p = ctx;
        d->a = target;
        d->b = lun;
        static const u8 inq[6] = { 0x12, 0, 0, 0, 36, 0 }, tur[6] = { 0 }, spin[6] = { 0x1B, 0, 0, 0, 1, 0 }, cap[10] = { 0x25 };
        memset(b, 0xFF, sizeof b);
        int s = send(d, inq, 6, b, 36, false);
        if (s == 2) s = send(d, inq, 6, b, 36, false);
        if (s) return;
        if (b[0] == 0x7F) { if (!lun) return; continue; }
        if (b[0]) continue;                         /* neni to disk */
        int n = 0;
        for (int i = 8; i < 32; i++) if (b[i] != ' ' || (n && d->model[n - 1] != ' ')) d->model[n++] = b[i] < ' ' ? ' ' : b[i];
        for (int i = 0; i < 6 && send(d, tur, 6, NULL, 0, false) > 0; i++)     /* prvni dotazy po resetu hlasi pozornost */
            if (i == 3) send(d, spin, 6, NULL, 0, false);
        if (send(d, cap, 10, b, 8, false) && send(d, cap, 10, b, 8, false)) continue;
        u32 last = (u32)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3];
        if (b[6] != 2 || b[4] || b[5] || b[7]) { klog("disk: %s má jiné sektory než 512 B, vynechán", d->model); continue; }
        disk_add(d, last + 1, last == 0xFFFFFFFF);
    }
}

/* ---- LSI / Symbios / NCR 53C8xx: radic vykonava "skript" z pameti ---- */
typedef struct {
    volatile u8 *r;                                 /* registry v pameti */
    volatile u32 *s;                                /* skript */
    volatile u8 *m;                                 /* 0 zprava, 8 CDB, 32 stav, 40 prijata zprava */
} Lsi;
enum { SCNTL0 = 0, SCNTL1 = 1, SCNTL3 = 3, SCID = 4, SXFER = 5, DSTAT = 0x0C, ISTAT = 0x14, CTEST3 = 0x1B, DSP = 0x2C, DSPS = 0x30, DMODE = 0x38,
       DIEN = 0x39, DCNTL = 0x3B, SIEN0 = 0x40, SIEN1 = 0x41, SIST0 = 0x42, SIST1 = 0x43, STIME0 = 0x48, STEST3 = 0x4F };

static void lsi_reset(Lsi *l)
{
    volatile u8 *r = l->r;
    r[ISTAT] = 0x40;
    for (u32 t = usec(); usec() - t < 1000; ) { }
    r[ISTAT] = 0;
    for (u32 t = usec(); usec() - t < 1000; ) { }
    r[SCNTL0] = 0xCA;                               /* plna arbitraz, kontrola parity */
    r[SCNTL3] = 0x33;                               /* asynchronne */
    r[SCID] = 7;
    r[SXFER] = 0;
    r[STIME0] = 0x0C;                               /* 200 ms na odpoved zarizeni */
    r[DMODE] = 0;
    r[DCNTL] = 0x01;                                /* prepnout na instrukce 53C8xx */
    r[DIEN] = 0; r[SIEN0] = 0; r[SIEN1] = 0;
}

static int lsi_send(Disk *d, const u8 *cdb, int clen, void *buf, u32 len, bool wr)
{
    Lsi *l = d->p;
    volatile u8 *r = l->r, *m = l->m;
    m[0] = 0x80 | d->b;
    for (int i = 0; i < clen; i++) m[8 + i] = cdb[i];
    m[32] = 0xFF;
    u32 at = (u32)l->s, msg = (u32)m;
    int n = 0;
#define I(a, b) do { l->s[n++] = (a); l->s[n++] = (b); } while (0)
#define ADR(i) (at + (i) * 8)
    I(0x41000000 | d->a << 16, ADR(27));            /*  0 vyber zarizeni; pri prevolani znovu */
    I(0x0E000001, msg);                             /*  1 IDENTIFY */
    I(0x820B0000, ADR(9));                          /*  2 podle faze: prikaz */
    I(0x800A0000, ADR(11));                         /*  3 data ven */
    I(0x810A0000, ADR(13));                         /*  4 data dovnitr */
    I(0x830A0000, ADR(15));                         /*  5 stav */
    I(0x870A0000, ADR(17));                         /*  6 zprava */
    I(0x98080000, 2);                               /*  7 neocekavana faze */
    I(0x98080000, 2);
    I(0x0A000000 | clen, msg + 8);                  /*  9 */
    I(0x80080000, ADR(2));
    I(wr && len ? 0x08000000 | len : 0x98080000, wr && len ? (u32)buf : 3);     /* 11 */
    I(0x80080000, ADR(2));
    I(!wr && len ? 0x09000000 | len : 0x98080000, !wr && len ? (u32)buf : 3);   /* 13 */
    I(0x80080000, ADR(2));
    I(0x0B000001, msg + 32);                        /* 15 */
    I(0x80080000, ADR(2));
    I(0x0F000001, msg + 40);                        /* 17 */
    I(0x800C0004, ADR(22));                         /* 18 odpojeni */
    I(0x800C0000, ADR(28));                         /* 19 hotovo */
    I(0x60000040, 0);                               /* 20 ostatni zpravy jen potvrdit */
    I(0x80080000, ADR(2));
    I(0x7C027F00, 0);                               /* 22 zarizeni se odpoji a pak se ozve samo */
    I(0x60000040, 0);
    I(0x48000000, 0);
    I(0x50000000, ADR(27));                         /* 25 */
    I(0x80080000, ADR(17));                         /* 26 prvni zprava po navratu je IDENTIFY */
    I(0x98080000, 4);                               /* 27 */
    I(0x7C027F00, 0);                               /* 28 */
    I(0x60000040, 0);
    I(0x48000000, 0);
    I(0x98080000, 1);
#undef I
#undef ADR
    __asm__ volatile("" ::: "memory");
    (void)r[DSTAT]; (void)r[SIST0]; (void)r[SIST1];
    *(volatile u32 *)(r + DSP) = at;
    u32 t = ticks;
    for (;;) {
        u8 i = r[ISTAT];
        if (i & 2) {                                /* chyba na sbernici nebo nikdo neodpovida */
            u8 s0 = r[SIST0], s1 = r[SIST1];
            if (s0 & 0x8F || s1 & 7) break;
        }
        if (i & 1) {
            u8 s = r[DSTAT];
            u32 code = *(volatile u32 *)(r + DSPS);
            if ((s & 0x7D) == 4 && code == 1) return m[32];
            if ((s & 0x7D) == 4 && code == 3 && !len && ticks - t < 3000) {
                cpu_sleep(1);                       /* prikaz bez dat jeste pracuje, zeptat se znovu (QEMU se ozve sam) */
                if (!(r[ISTAT] & 3)) *(volatile u32 *)(r + DSP) = at + 2 * 8;
                continue;
            }
            if (s & 0x7D) break;
        }
        if (ticks - t > 3000) break;
    }
    lsi_reset(l);
    return -1;
}

void lsi_init(void)
{
    static const u16 ids[] = { 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x0A, 0x0B, 0x0C, 0x0F, 0x10, 0x12, 0x13, 0x20, 0x21 };
    for (int i = 0; i < npci; i++) {
        bool ok = false;
        for (unsigned k = 0; k < sizeof ids / 2; k++) if (pci[i].ven == 0x1000 && pci[i].dev == ids[k]) ok = true;
        u32 b = ok ? pci_bar(&pci[i], 1) : 0;
        Lsi *l = b ? dma_alloc(sizeof *l) : NULL;
        if (!l) continue;
        pci_enable(&pci[i]);
        l->r = (u8 *)b;
        l->s = dma_alloc(4096);
        if (!l->s) return;
        l->m = (u8 *)l->s + 2048;
        lsi_reset(l);
        l->r[SCNTL1] = 8;                           /* reset sbernice SCSI */
        cpu_sleep(2);
        l->r[SCNTL1] = 0;
        cpu_sleep(30);
        for (int t = 0; t < 16; t++) if (t != 7) scsi_probe("SCSI", lsi_send, l, t);
    }
}

/* ---- VMware PVSCSI ---- */
typedef struct { volatile u32 *r, *st, *req, *cmp; } Pv;

static void pv_cmd(Pv *p, u32 cmd, const void *data, u32 size)
{
    const u32 *w = data;
    p->r[0] = cmd;
    for (u32 i = 0; i < size / 4; i++) p->r[1] = w[i];
}

static int pv_send(Disk *d, const u8 *cdb, int clen, void *buf, u32 len, bool wr)
{
    Pv *p = d->p;
    volatile u32 *q = p->req + p->st[0] % 32 * 32;
    for (int i = 0; i < 32; i++) q[i] = 0;
    q[0] = 1;
    q[2] = (u32)buf;
    q[4] = len;
    q[9] = !len ? 4 : wr ? 16 : 8;
    volatile u8 *b = (u8 *)q;
    for (int i = 0; i < clen; i++) b[40 + i] = cdb[i];
    b[56] = clen;
    b[58] = d->b;
    b[65] = 0x20;
    b[67] = d->a;
    __asm__ volatile("" ::: "memory");
    u32 done = p->st[3];
    p->st[0]++;
    __asm__ volatile("" ::: "memory");
    p->r[(len ? 0x4018 : 0x3014) / 4] = 0;
    if (!disk_wait(&p->st[3], 0xFFFFFFFF, done + 1, 3000)) return -1;
    volatile u32 *c = p->cmp + done % 128 * 8;
    u32 host = c[5] & 0xFFFF, st = c[5] >> 16;
    p->st[4] = done + 1;
    return host && !st ? (host == 0x0C || host == 0x0D ? 0 : -1) : (int)st;     /* mene dat, nez se chtelo, nevadi */
}

void pvscsi_init(void)
{
    for (int i = 0; i < npci; i++) {
        u32 b = pci[i].ven == 0x15AD && pci[i].dev == 0x07C0 ? pci_bar(&pci[i], 0) : 0;
        Pv *p = b ? dma_alloc(sizeof *p) : NULL;
        if (!p) continue;
        pci_enable(&pci[i]);
        p->r = (u32 *)b;
        p->st = dma_alloc(4096);
        p->req = dma_alloc(4096);
        p->cmp = dma_alloc(4096);
        if (!p->cmp) return;
        pv_cmd(p, 1, NULL, 0);
        static u32 s[132];                          /* velikosti a cisla stranek vsech tri kruhu */
        memset(s, 0, sizeof s);
        s[0] = s[1] = 1;
        s[2] = (u32)p->st >> 12;
        s[4] = (u32)p->req >> 12;
        s[68] = (u32)p->cmp >> 12;
        pv_cmd(p, 3, s, sizeof s);
        p->r[0x2010 / 4] = 0;                       /* bez preruseni */
        for (int t = 0; t < 16; t++) scsi_probe("SCSI", pv_send, p, t);
    }
}
