/* IDE/ATA pres porty (PIO): oba kanaly, master i slave, i radice na nestandardnich portech */
#include "kernel.h"

/* d->a = porty prikazu, d->b = ridici port, d->c = 0x00 master / 0x10 slave, d->ext = umi LBA48 */
enum { DATA, ERR, COUNT, LBA0, LBA1, LBA2, DRIVE, CMD };

static int wait_ready(const Disk *d, bool drq, u32 limit)
{
    for (int i = 0; i < 4; i++) inb(d->b);          /* 400 ns */
    u32 start = ticks;
    for (;;) {
        u8 s = inb(d->a + CMD);
        if (!(s & 0x80)) {
            if (s & 0x21) return -1;                /* ERR / DF */
            if (!drq || (s & 8)) return 0;
        }
        if (ticks - start > limit) return -1;
    }
}

/* Pred prikazem: ERR ve stavu patri minulemu prikazu. Po chybe zustane radic uprostred prenosu, spravi ho reset. */
static int select(const Disk *d, u8 dev)
{
    outb(d->a + DRIVE, dev);
    for (int i = 0; i < 4; i++) inb(d->b);
    if (inb(d->a + CMD) & 0xA9) {                   /* BSY, DF, DRQ, ERR */
        outb(d->b, 6);
        for (u32 t = ticks; ticks - t < 2;) ;       /* cpu_sleep() by mezitim pustil sit, a ta umi sahnout na disk */
        outb(d->b, 2);
        for (u32 t = ticks; ticks - t < 2;) ;
        outb(d->a + DRIVE, dev);
        for (u32 t = ticks; inb(d->b) & 0x80;) if (ticks - t > 500) return -1;
    }
    return 0;
}

static int rw(Disk *d, u32 lba, u32 n, void *buf, bool wr)
{
    bool ext = lba + n > 0x0FFFFFFF;
    if (ext && !d->ext) return -1;
    if (select(d, 0xE0 | d->c | (ext ? 0 : lba >> 24))) return -1;
    if (ext) { outb(d->a + COUNT, 0); outb(d->a + LBA0, lba >> 24); outb(d->a + LBA1, 0); outb(d->a + LBA2, 0); }
    outb(d->a + COUNT, n);
    outb(d->a + LBA0, lba); outb(d->a + LBA1, lba >> 8); outb(d->a + LBA2, lba >> 16);
    outb(d->a + CMD, wr ? (ext ? 0x34 : 0x30) : ext ? 0x24 : 0x20);
    for (u32 s = 0; s < n; s++) {
        if (wait_ready(d, true, 1000)) return -1;
        void *p = (u8 *)buf + s * 512;
        u32 c = 256;
        if (wr) __asm__ volatile("rep outsw" : "+S"(p), "+c"(c) : "d"(d->a + DATA) : "memory");
        else __asm__ volatile("rep insw" : "+D"(p), "+c"(c) : "d"(d->a + DATA) : "memory");
    }
    return wr ? wait_ready(d, false, 1000) : 0;
}

static int flush(Disk *d)
{
    if (select(d, 0xE0 | d->c)) return -1;
    outb(d->a + CMD, 0xE7);
    return wait_ready(d, false, 3000);
}

/* model a velikost z odpovedi IDENTIFY; stejne pro IDE i SATA */
void ata_ident(Disk *d, const u16 *id)
{
    for (int i = 0; i < 20; i++) { d->model[i * 2] = id[27 + i] >> 8; d->model[i * 2 + 1] = id[27 + i]; }
    d->ext = (id[83] & 0xC400) == 0x4400;
    bool big = (id[106] & 0xD000) == 0x5000 && (id[117] | id[118]) && (id[117] | id[118] << 16) != 256;
    if (big) klog("disk: %s má jiné sektory než 512 B, vynechán", d->model);
    else if (d->ext) disk_add(d, id[100] | id[101] << 16, id[102] | id[103] << 16);
    else disk_add(d, id[60] | id[61] << 16, 0);
}

static void channel(u16 io, u16 ctl)
{
    static u16 id[256];
    if (!io || !ctl) return;
    outb(ctl, 2);                                   /* bez preruseni */
    for (int s = 0; s < 2; s++) {
        Disk *d = disk_new("IDE", rw, flush);
        if (!d) return;
        d->a = io; d->b = ctl; d->c = s << 4;
        outb(io + DRIVE, 0xA0 | d->c);
        for (int i = 0; i < 4; i++) inb(ctl);
        u8 st = inb(io + CMD);
        if (st == 0xFF || st == 0x7F) return;       /* na kanalu nic neni */
        if (wait_ready(d, false, 100) && inb(io + CMD) & 0x80) continue;
        outb(io + COUNT, 0); outb(io + LBA0, 0); outb(io + LBA1, 0); outb(io + LBA2, 0);
        outb(io + CMD, 0xEC);
        for (int i = 0; i < 4; i++) inb(ctl);
        if (!inb(io + CMD) || wait_ready(d, true, 100)) continue;       /* i CD-ROM, ta neni disk */
        for (int i = 0; i < 256; i++) id[i] = inw(io + DATA);
        ata_ident(d, id);
    }
}

void ata_init(void)
{
    bool legacy = true;
    for (int i = 0; i < npci; i++) {
        if (pci[i].cls != 0x0101) continue;
        const PciDev *p = &pci[i];
        pci_write(p->a + 4, (pci_read(p->a + 4) & 0xFFFF) | 1);
        for (int c = 0; c < 2; c++) {
            if (p->pi >> c * 2 & 1) channel(pci_port(p, c * 2), pci_port(p, c * 2 + 1) + 2);
            else if (legacy) { channel(c ? 0x170 : 0x1F0, c ? 0x376 : 0x3F6); if (c) legacy = false; }
        }
    }
    if (legacy) { channel(0x1F0, 0x3F6); channel(0x170, 0x376); }      /* radic mimo PCI */
}
