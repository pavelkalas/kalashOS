/* VirtIO (QEMU, KVM, Proxmox, cloud): disky virtio-blk a virtio-scsi a sitova karta, stare i nove rozhrani */
#include "kernel.h"

typedef struct { u32 addr, hi, len; u16 flags, next; } Desc;
typedef struct {
    volatile Desc *desc;
    volatile u16 *avail, *used;
    int size;
    u16 idx;
    int no;                                         /* cislo fronty */
    volatile u16 *kick;                             /* nove rozhrani, jinak port */
    u16 port;
} Vq;
typedef struct {
    volatile u8 *common, *notify, *isr, *cfg;       /* nove rozhrani; NULL = stare pres porty */
    u32 mult;
    u16 io;
    Vq q;
    u8 *req;                                        /* hlavicka pozadavku, od 512 odpoved */
} Virtio;
typedef struct { void *p; u32 len; bool in; } Seg;

static void kick(Vq *q)                             /* oznamit nove pozadavky */
{
    __asm__ volatile("lock; addl $0,(%%esp)" ::: "memory");
    q->avail[1] = q->idx;
    __asm__ volatile("lock; addl $0,(%%esp)" ::: "memory");
    if (q->kick) *q->kick = q->no; else outw(q->port, q->no);
}

static bool transfer(Virtio *v, const Seg *s, int n)
{
    Vq *q = &v->q;
    int k = 0;
    for (int i = 0; i < n; i++) {
        if (!s[i].len) continue;
        if (k) { q->desc[k - 1].flags |= 1; q->desc[k - 1].next = k; }
        q->desc[k].addr = (u32)s[i].p;
        q->desc[k].hi = 0;
        q->desc[k].len = s[i].len;
        q->desc[k].flags = s[i].in ? 2 : 0;
        k++;
    }
    q->avail[2 + q->idx % q->size] = 0;
    q->idx++;
    kick(q);
    u32 t = ticks;
    while (q->used[1] != q->idx) if (ticks - t > 3000) return false;
    __asm__ volatile("" ::: "memory");
    return true;
}

static u32 cfg32(Virtio *v, int off) { return v->cfg ? *(volatile u32 *)(v->cfg + off) : inl(v->io + 20 + off); }
static u16 cfg16(Virtio *v, int off) { return v->cfg ? *(volatile u16 *)(v->cfg + off) : inw(v->io + 20 + off); }

/* najde zarizeni a domluvi vlastnosti; *feat = o co stojime -> co mame */
static Virtio *begin(const PciDev *p, u32 *feat)
{
    Virtio *v = dma_alloc(sizeof *v);
    if (!v || !(v->req = dma_alloc(4096))) return NULL;
    pci_enable(p);
    if (pci_read(p->a + 4) >> 16 & 0x10)
        for (int c = pci_read(p->a + 0x34) & 0xFC, i = 0; c && i < 48; i++) {
            u32 h = pci_read(p->a + c);
            if ((h & 255) == 9) {
                int bar = pci_read(p->a + c + 4) & 255, type = h >> 24;
                u32 b = bar < 6 ? pci_bar(p, bar) : 0;
                volatile u8 *a = b ? (u8 *)(b + pci_read(p->a + c + 8)) : NULL;
                if (type == 1 && !v->common) v->common = a;
                if (type == 2 && !v->notify) { v->notify = a; v->mult = pci_read(p->a + c + 16); }
                if (type == 3 && !v->isr) v->isr = a;
                if (type == 4 && !v->cfg) v->cfg = a;
            }
            c = h >> 8 & 0xFC;
        }
    if (v->common && v->notify && v->cfg) {
        volatile u8 *c = v->common;
        volatile u32 *c32 = (u32 *)c;
        c[20] = 0;
        for (u32 t = ticks; c[20]; ) if (ticks - t > 100) return NULL;
        c[20] = 1;
        c[20] = 3;
        c32[0] = 0; *feat &= c32[1];
        c32[0] = 1; if (!(c32[1] & 1)) return NULL;
        c32[2] = 0; c32[3] = *feat;
        c32[2] = 1; c32[3] = 1;                     /* VIRTIO_F_VERSION_1 */
        c[20] = 11;
        return c[20] & 8 ? v : NULL;
    }
    v->common = v->cfg = NULL;
    if (!(v->io = pci_port(p, 0))) return NULL;
    outb(v->io + 18, 0);
    outb(v->io + 18, 1);
    outb(v->io + 18, 3);
    *feat &= inl(v->io);
    outl(v->io + 4, *feat);
    return v;
}

static bool queue(Virtio *v, Vq *q, int qi)
{
    q->no = qi;
    if (v->common) {
        volatile u32 *c32 = (u32 *)v->common;
        volatile u16 *c16 = (u16 *)v->common;
        c16[11] = qi;
        q->size = c16[12] > 128 ? 128 : c16[12];
        u8 *m = dma_alloc(8192);
        if (!q->size || !m) return false;
        c16[12] = q->size;
        q->desc = (Desc *)m; q->avail = (u16 *)(m + 2048); q->used = (u16 *)(m + 4096);
        c32[8] = (u32)q->desc; c32[9] = 0;
        c32[10] = (u32)q->avail; c32[11] = 0;
        c32[12] = (u32)q->used; c32[13] = 0;
        q->kick = (u16 *)(v->notify + c16[15] * v->mult);
        q->avail[0] = 1;                            /* bez preruseni */
        c16[14] = 1;
        return true;
    }
    outw(v->io + 14, qi);
    q->size = inw(v->io + 12);
    u32 first = (q->size * 18 + 6 + 4095) & ~4095u;
    u8 *m = q->size ? dma_alloc(first + q->size * 8 + 6) : NULL;
    if (!m) return false;
    q->desc = (Desc *)m; q->avail = (u16 *)(m + q->size * 16); q->used = (u16 *)(m + first);
    q->avail[0] = 1;
    q->port = v->io + 16;
    outl(v->io + 8, (u32)m >> 12);
    return true;
}

static void ready(Virtio *v) { if (v->common) v->common[20] = 15; else outb(v->io + 18, 7); }

static Virtio *start(const PciDev *p, int qi, u32 *feat)    /* disk: jedna fronta */
{
    Virtio *v = begin(p, feat);
    if (!v || !queue(v, &v->q, qi)) return NULL;
    ready(v);
    return v;
}

/* ---- virtio-blk ---- */
static int blk(Disk *d, u32 type, u32 lba, void *buf, u32 len)
{
    Virtio *v = d->p;
    u32 *h = (u32 *)v->req;
    h[0] = type; h[1] = 0; h[2] = lba; h[3] = 0;
    v->req[512] = 0xFF;
    Seg s[] = { { h, 16, false }, { buf, len, type == 0 }, { v->req + 512, 1, true } };
    return transfer(v, s, 3) && !((volatile u8 *)v->req)[512] ? 0 : -1;
}
static int blk_rw(Disk *d, u32 lba, u32 n, void *buf, bool wr) { return blk(d, wr, lba, buf, n * 512); }
static int blk_flush(Disk *d) { return d->ext ? blk(d, 4, 0, NULL, 0) : 0; }

/* ---- virtio-scsi ---- */
static int scsi(Disk *d, const u8 *cdb, int clen, void *buf, u32 len, bool wr)
{
    Virtio *v = d->p;
    memset(v->req, 0, 1024);
    v->req[0] = 1; v->req[1] = d->a; v->req[2] = 0x40; v->req[3] = d->b;
    memcpy(v->req + 19, cdb, clen);
    Seg s[] = { { v->req, 51, false }, { buf, wr ? len : 0, false }, { v->req + 512, 108, true }, { buf, wr ? 0 : len, true } };
    if (!transfer(v, s, 4)) return -1;
    volatile u8 *r = v->req + 512;
    return r[11] ? -1 : r[10];
}

/* ---- virtio-net ---- */
#define FRAME 2048                                  /* hlavicka VirtIO ma vlastnich 16 B pred ramcem */
static Virtio *nv;
static Vq txq;
static u8 *nrx, *ntx;
static int nrxn, ntxn, hdr;
static u16 rxseen, txseen;
static bool has_status;

static void pair(Vq *q, int i, u8 *buf, u32 len, int in)    /* dvojice popisovacu: hlavicka a ramec */
{
    volatile Desc *d = &q->desc[i * 2];
    d[0].addr = (u32)buf; d[0].len = hdr; d[0].flags = 1 | in; d[0].next = i * 2 + 1;
    d[1].addr = (u32)buf + 16; d[1].len = len; d[1].flags = in;
}
static volatile u32 *used_at(Vq *q, u16 i) { return (volatile u32 *)(q->used + 2) + i % q->size * 2; }

static u8 *n_buf(void)                              /* ramce se odesilaji poporade */
{
    u32 t = ticks;
    while ((u16)(txq.idx - (txseen = txq.used[1])) >= ntxn) if (ticks - t > 20) return NULL;
    return ntx + txq.idx % ntxn * FRAME + 16;
}
static void n_send(u32 len)
{
    int i = txq.idx % ntxn;
    pair(&txq, i, ntx + i * FRAME, len, 0);
    txq.avail[2 + txq.idx % txq.size] = i * 2;
    txq.idx++;
    kick(&txq);
}
static int n_recv(u8 **f)
{
    Vq *q = &nv->q;
    if (q->used[1] == rxseen) return 0;
    __asm__ volatile("" ::: "memory");
    volatile u32 *u = used_at(q, rxseen);
    *f = nrx + u[0] / 2 * FRAME + 16;
    return u[1] > (u32)hdr ? (int)u[1] - hdr : -1;
}
static void n_done(void)
{
    Vq *q = &nv->q;
    q->avail[2 + q->idx % q->size] = *used_at(q, rxseen++);
    q->idx++;
    kick(q);
}
static bool n_link(void) { return !has_status || cfg16(nv, 6) & 1; }
static bool n_irq(void) { return nv->common ? nv->isr && *nv->isr : inb(nv->io + 19); }
static void n_irq_on(void) { }

bool virtio_net(const PciDev *p, Nic *n)
{
    if (p->ven != 0x1AF4 || (p->dev != 0x1000 && p->dev != 0x1041)) return false;
    u32 feat = 1 << 5 | 1 << 16;                    /* adresa MAC a stav linky */
    if (!(nv = begin(p, &feat)) || !queue(nv, &nv->q, 0) || !queue(nv, &txq, 1)) return false;
    hdr = nv->common ? 12 : 10;
    has_status = feat >> 16 & 1;
    for (int i = 0; i < 6; i++) net.mac[i] = nv->cfg ? nv->cfg[i] : inb(nv->io + 20 + i);
    if (!(feat & 1 << 5)) { net.mac[0] = 0x52; net.mac[1] = 0x54; for (int i = 2; i < 6; i++) net.mac[i] = usec() >> i; }
    nrxn = nv->q.size / 2 < 64 ? nv->q.size / 2 : 64;
    ntxn = txq.size / 2 < 16 ? txq.size / 2 : 16;
    if (!(nrx = dma_alloc(nrxn * FRAME)) || !(ntx = dma_alloc(ntxn * FRAME))) return false;
    ready(nv);
    for (int i = 0; i < nrxn; i++) {
        pair(&nv->q, i, nrx + i * FRAME, FRAME - 16, 2);
        nv->q.avail[2 + i] = i * 2;
    }
    nv->q.idx = nrxn;
    nv->q.avail[0] = 0;                             /* tady preruseni chceme, probudi hlt */
    kick(&nv->q);
    pci_write(p->a + 4, (pci_read(p->a + 4) & 0xFFFF) & ~0x400u);
    *n = (Nic){ "VirtIO", n_buf, n_send, n_recv, n_done, n_link, n_irq, n_irq_on };
    return true;
}

void virtio_init(void)
{
    for (int i = 0; i < npci; i++) {
        const PciDev *p = &pci[i];
        if (p->ven != 0x1AF4) continue;
        if (p->dev == 0x1001 || p->dev == 0x1042) {
            u32 feat = 1 << 9;                      /* umi zapis z vyrovnavaci pameti */
            Virtio *v = start(p, 0, &feat);
            Disk *d = v ? disk_new("VirtIO", blk_rw, blk_flush) : NULL;
            if (!d) continue;
            strlcpy(d->model, "Virtuální disk virtio-blk", sizeof d->model);
            d->p = v;
            d->ext = feat != 0;
            disk_add(d, cfg32(v, 0), cfg32(v, 4));
        } else if (p->dev == 0x1004 || p->dev == 0x1048) {
            u32 feat = 0;
            Virtio *v = start(p, 2, &feat);
            if (!v) continue;
            int max = cfg16(v, 30);
            for (int t = 0; t <= max && t < 256; t++) scsi_probe("VirtIO", scsi, v, t);
        }
    }
}
