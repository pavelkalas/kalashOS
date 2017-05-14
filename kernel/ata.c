/* ATA PIO, primarni master, LBA28 */
#include "kernel.h"

enum { DATA = 0x1F0, COUNT = 0x1F2, LBA0, LBA1, LBA2, DRIVE, CMD };
char ata_model[41];
u32  ata_sectors, ata_rd, ata_wr;
static bool unflushed;

static int wait_ready(bool drq)
{
    for (int i = 0; i < 4; i++) inb(0x3F6);         /* 400 ns */
    u32 start = ticks;
    for (;;) {
        u8 s = inb(CMD);
        if (!(s & 0x80)) {
            if (s & 0x21) return -1;                /* ERR / DF */
            if (!drq || (s & 8)) return 0;
        }
        if (ticks - start > 500) return -1;         /* 5 s */
    }
}

bool ata_init(void)
{
    static u16 id[256];
    outb(0x3F6, 2);                                 /* bez preruseni */
    if (inb(CMD) == 0xFF) return false;
    outb(DRIVE, 0xE0);
    wait_ready(false);
    outb(COUNT, 0); outb(LBA0, 0); outb(LBA1, 0); outb(LBA2, 0);
    outb(CMD, 0xEC);
    if (!inb(CMD) || wait_ready(true)) return false;
    for (int i = 0; i < 256; i++) id[i] = inw(DATA);
    for (int i = 0; i < 20; i++) {
        ata_model[i * 2] = id[27 + i] >> 8;
        ata_model[i * 2 + 1] = id[27 + i];
    }
    for (int i = 39; i >= 0 && ata_model[i] == ' '; i--) ata_model[i] = 0;
    ata_sectors = id[60] | id[61] << 16;
    return ata_sectors != 0;
}

static int start(u32 lba, u32 n, u8 cmd)
{
    if (lba + n > ata_sectors) return -1;
    if (wait_ready(false)) return -1;
    outb(DRIVE, 0xE0 | (lba >> 24 & 15));
    outb(COUNT, n);
    outb(LBA0, lba); outb(LBA1, lba >> 8); outb(LBA2, lba >> 16);
    outb(CMD, cmd);
    return 0;
}

int ata_read(u32 lba, u32 count, void *buf)
{
    u16 *p = buf;
    while (count) {
        u32 n = count > 128 ? 128 : count;
        if (start(lba, n, 0x20)) return -1;
        for (u32 s = 0; s < n; s++, p += 256) {
            if (wait_ready(true)) return -1;
            void *d = p;
            u32 c = 256;
            __asm__ volatile("rep insw" : "+D"(d), "+c"(c) : "d"(DATA) : "memory");
        }
        lba += n; count -= n; ata_rd += n;
    }
    return 0;
}

int ata_write(u32 lba, u32 count, const void *buf)
{
    const u16 *p = buf;
    while (count) {
        u32 n = count > 128 ? 128 : count;
        if (start(lba, n, 0x30)) return -1;
        for (u32 s = 0; s < n; s++, p += 256) {
            if (wait_ready(true)) return -1;
            const void *d = p;
            u32 c = 256;
            __asm__ volatile("rep outsw" : "+S"(d), "+c"(c) : "d"(DATA) : "memory");
        }
        if (wait_ready(false)) return -1;
        lba += n; count -= n; ata_wr += n;
    }
    unflushed = true;
    return 0;
}

int ata_flush(void)                                 /* pocka, az bude vse zapsane opravdu na disku */
{
    if (!unflushed) return 0;
    unflushed = false;
    outb(CMD, 0xE7);
    return wait_ready(false);
}
