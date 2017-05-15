/* Disky: seznam ze vsech radicu a systemovy svazek, na kterem lezi C:.
 * Ovladace dostanou nejvys d->max sektoru a pamet, do ktere muze zapisovat i zarizeni (DMA). */
#include "kernel.h"

Disk disks[MAXDISK];
int  ndisks;
Disk *sys_disk;                                     /* z ceho system bezi; NULL = nic */
u32  sys_base, sys_kernel, disk_rd, disk_wr;
bool sys_media;
static u8 dma[65536] __attribute__((aligned(4096)));
static u8 pool[1536 * 1024] __attribute__((aligned(4096)));
static u32 used;

static u32 rd32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }

void *dma_alloc(u32 size)                           /* zarovnane na 4 KB, vynulovane; NULL = dosla */
{
    size = (size + 4095) & ~4095u;
    if (used + size > sizeof pool) return NULL;
    used += size;
    return pool + used - size;
}

Disk *disk_new(const char *bus, int (*rw)(Disk *, u32, u32, void *, bool), int (*flush)(Disk *))
{
    if (ndisks == MAXDISK) return NULL;
    Disk *d = &disks[ndisks];
    memset(d, 0, sizeof *d);
    d->bus = bus;
    d->rw = rw;
    d->flush = flush;
    d->max = 128;
    return d;
}

/* sectors po 512 bajtech; hi = horni polovina 64bitoveho poctu */
void disk_add(Disk *d, u32 sectors, u32 hi)
{
    d->sectors = hi ? 0xFFFFFFFF : sectors;
    for (int i = strlen(d->model) - 1; i >= 0 && d->model[i] == ' '; i--) d->model[i] = 0;
    if (d->sectors) ndisks++;
}

char *disk_size(const Disk *d, char *b, int size)
{
    u32 mb = d->sectors / 2048;
    if (d->sectors == 0xFFFFFFFF) strlcpy(b, "2 TB a více", size);
    else if (mb >= 10000) snprintf(b, size, "%u GB", (mb + 512) / 1024);
    else snprintf(b, size, "%u MB", mb);
    return b;
}

int disk_io(Disk *d, u32 lba, u32 n, void *buf, bool wr)
{
    u8 *p = buf;
    if (!d || lba + n < lba || lba + n > d->sectors) return -1;
    while (n) {
        u32 k = n > d->max ? d->max : n;
        if (wr) memcpy(dma, p, k * 512);
        if (d->rw(d, lba, k, dma, wr) && d->rw(d, lba, k, dma, wr)) return -1;
        if (wr) { d->dirty = true; disk_wr += k; } else { memcpy(p, dma, k * 512); disk_rd += k; }
        lba += k; p += k * 512; n -= k;
    }
    return 0;
}

int disk_sync(Disk *d)                              /* pocka, az bude vse zapsane opravdu na disku */
{
    if (!d || !d->dirty) return 0;
    d->dirty = false;
    return d->flush ? d->flush(d) : 0;
}

/* systemovy svazek */
int disk_read(u32 lba, u32 n, void *buf)        { return disk_io(sys_disk, sys_base + lba, n, buf, false); }
int disk_write(u32 lba, u32 n, const void *buf) { return disk_io(sys_disk, sys_base + lba, n, (void *)buf, true); }
int disk_flush(void) { return disk_sync(sys_disk); }

/* cekani s limitem v setinach sekundy */
bool disk_wait(volatile u32 *reg, u32 mask, u32 want, u32 limit)
{
    u32 t = ticks;
    while ((*reg & mask) != want) if (ticks - t > limit) return false;
    return true;
}

static bool same_volume(Disk *d, const u8 *vbr)     /* je na nem svazek, ze ktereho se startovalo? */
{
    static u8 b[512];
    return !disk_io(d, sys_base, 1, b, false) && !memcmp(b + 3, vbr + 3, 59);
}

/* Zavadec nechal na 0x7C00 bootsektor s cislem disku v BIOSu. Kazdy disk z BIOSu se zkusi najit mezi
 * temi s vlastnim ovladacem (stejna velikost a prvni sektor); co se nenajde, zustane pres BIOS. */
void disk_init(void)
{
    static u8 vbr[512], first[8][512], b[512];
    static Disk bd[8];
    const u8 *mem = (const u8 *)0x7C00;
    __asm__("" : "+r"(mem));
    memcpy(vbr, mem, 512);
    sys_base = rd32(vbr + 28);
    sys_kernel = rd32(vbr + 494);
    sys_media = vbr[500];

    if (sys_media && vbr[500] == 2 && !efi.magic) bios_cd(vbr[501], vbr[19] | vbr[20] << 8 ? (u32)(vbr[19] | vbr[20] << 8) : rd32(vbr + 32));
    Disk *ram = efi_ramdisk();                      /* svazek uz je v pameti */
    if (ram) sys_base = 0;
    bool only_bios = bios_shift();
    int nb = bios_disks(bd, 8);                     /* cist se musi driv, nez radice prevezmou ovladace */
    bool ok[8];
    for (int i = 0; i < nb; i++) ok[i] = !disk_io(&bd[i], 0, 1, first[i], false);
    if (only_bios) klog("disk: držel se Shift, disky jen přes BIOS");
    else { ata_init(); ahci_init(); nvme_init(); virtio_init(); lsi_init(); pvscsi_init(); }

    bool taken[MAXDISK] = { false };
    int native = ndisks;
    for (int i = 0; i < nb; i++) {
        Disk *hit = NULL;
        for (int k = 0; k < native && !hit; k++) {
            if (taken[k] || !ok[i] || disk_io(&disks[k], 0, 1, b, false) || memcmp(b, first[i], 512)) continue;
            bool blank = true;
            for (int j = 0; j < 512; j++) if (b[j]) blank = false;
            u32 x = disks[k].sectors, y = bd[i].sectors, diff = x > y ? x - y : y - x;
            if (diff > (blank ? 0 : 16384)) continue;       /* BIOS obcas kousek disku zataji */
            taken[k] = true;
            hit = &disks[k];
        }
        if (!hit && ndisks < MAXDISK) { disks[ndisks] = bd[i]; hit = &disks[ndisks++]; }
        if (hit && bd[i].a == vbr[501]) sys_disk = hit;
    }
    if (ram) sys_disk = ram;
    if (sys_disk && !same_volume(sys_disk, vbr)) sys_disk = NULL;
    for (int i = 0; i < ndisks && !sys_disk; i++) if (same_volume(&disks[i], vbr)) sys_disk = &disks[i];
    for (int i = 0; i < ndisks; i++) {
        char s[16];
        klog("disk: %s %s, %s%s", disks[i].bus, disks[i].model, disk_size(&disks[i], s, sizeof s), &disks[i] == sys_disk ? ", odtud běží systém" : "");
    }
}
