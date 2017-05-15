/* SSD NVMe: jedna fronta pro spravu a jedna pro data, bez preruseni */
#include "kernel.h"

#define QN 16
typedef struct {
    volatile u32 *sq, *cq, *sdb, *cdb;              /* fronty a jejich zvonky */
    int tail, head;
    u32 phase, id;
} Queue;
typedef struct { Queue adm, io; u32 *prp; } Nvme;   /* prp = seznam stranek prenosu */

static int submit(Queue *q, const u32 *c)
{
    volatile u32 *s = q->sq + q->tail * 16, *e = q->cq + q->head * 4;
    for (int i = 0; i < 16; i++) s[i] = c[i];
    s[0] |= ++q->id << 16;
    q->tail = (q->tail + 1) % QN;
    __asm__ volatile("" ::: "memory");
    *q->sdb = q->tail;
    if (!disk_wait(&e[3], 1 << 16, q->phase << 16, 3000)) return -1;
    u32 st = e[3] >> 17;
    if (++q->head == QN) { q->head = 0; q->phase ^= 1; }
    *q->cdb = q->head;
    return st & 0x7FF ? -1 : 0;
}

static int rw(Disk *d, u32 lba, u32 n, void *buf, bool wr)
{
    Nvme *v = d->p;
    u32 pages = (n * 512 + 4095) / 4096, a = (u32)buf;
    for (u32 i = 1; i < pages; i++) { v->prp[(i - 1) * 2] = a + i * 4096; v->prp[(i - 1) * 2 + 1] = 0; }
    u32 c[16] = { wr ? 1 : 2, d->a };
    c[6] = a;
    c[8] = pages < 2 ? 0 : pages == 2 ? a + 4096 : (u32)v->prp;
    c[10] = lba;
    c[12] = n - 1;
    return submit(&v->io, c);
}

static int flush(Disk *d)
{
    u32 c[16] = { 0, d->a };
    return submit(&((Nvme *)d->p)->io, c);
}

static void queue(Queue *q, volatile u32 *r, int i, u32 stride)
{
    q->sq = dma_alloc(4096);
    q->cq = dma_alloc(4096);
    q->sdb = r + (0x1000 + 2 * i * stride) / 4;
    q->cdb = r + (0x1000 + (2 * i + 1) * stride) / 4;
    q->phase = 1;
}

static void start(volatile u32 *r)
{
    u32 stride = 4 << (r[1] & 15), limit = ((r[0] >> 24) + 1) * 50 + 100;       /* CAP.TO je po 500 ms */
    if (r[1] >> 16 & 15) return;                    /* chce vetsi stranky nez 4 KB */
    Nvme *v = dma_alloc(sizeof *v);
    if (!v) return;
    v->prp = dma_alloc(4096);
    queue(&v->adm, r, 0, stride);
    queue(&v->io, r, 1, stride);
    u8 *id = dma_alloc(4096);
    if (!id) return;
    if (r[5] & 1) disk_wait(&r[7], 1, 1, limit);
    r[5] &= ~1u;
    if (!disk_wait(&r[7], 1, 0, limit)) return;
    r[3] = 0xFFFFFFFF;                              /* zadna preruseni */
    r[9] = (QN - 1) << 16 | (QN - 1);
    r[10] = (u32)v->adm.sq; r[11] = 0;
    r[12] = (u32)v->adm.cq; r[13] = 0;
    r[5] = 6 << 16 | 4 << 20 | 1;
    if (!disk_wait(&r[7], 1, 1, limit)) return;

    u32 c1[16] = { 6 }; c1[6] = (u32)id; c1[10] = 1;
    if (submit(&v->adm, c1)) return;
    char model[41];
    memcpy(model, id + 24, 40);
    model[40] = 0;
    u32 mdts = id[77], nn = id[516] | id[517] << 8;
    u32 c2[16] = { 5 }; c2[6] = (u32)v->io.cq; c2[10] = (QN - 1) << 16 | 1; c2[11] = 1;
    u32 c3[16] = { 1 }; c3[6] = (u32)v->io.sq; c3[10] = (QN - 1) << 16 | 1; c3[11] = 1 << 16 | 1;
    if (submit(&v->adm, c2) || submit(&v->adm, c3)) return;
    for (u32 ns = 1; ns <= nn && ns <= 8; ns++) {
        Disk *d = disk_new("NVMe", rw, flush);
        u32 c[16] = { 6, ns }; c[6] = (u32)id;
        if (!d || submit(&v->adm, c)) return;
        u32 *w = (u32 *)id, fmt = w[32 + (id[26] & 15)];
        if (!(w[0] | w[1])) continue;
        strlcpy(d->model, model, sizeof d->model);
        if ((fmt >> 16 & 255) != 9) { klog("disk: %s má jiné sektory než 512 B, vynechán", model); continue; }
        d->p = v;
        d->a = ns;
        if (mdts && mdts < 4) d->max = 8 << mdts;
        disk_add(d, w[0], w[1]);
    }
}

void nvme_init(void)
{
    for (int i = 0; i < npci; i++) {
        if (pci[i].cls != 0x0108 || pci[i].pi != 2) continue;
        u32 b = pci_bar(&pci[i], 0);
        if (!b) { klog("nvme: registry leží nad 4 GB, použije se BIOS"); continue; }
        pci_enable(&pci[i]);
        start((u32 *)b);
    }
}
