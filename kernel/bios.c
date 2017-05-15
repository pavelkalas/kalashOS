/* Sluzby BIOSu: mapa pameti, rozliseni VESA a disky, na ktere neni vlastni ovladac (USB, karty SCSI, RAID).
 * Diky nim system bezi vsude tam, odkud ho BIOS dokazal spustit. */
#include "kernel.h"

typedef struct { u32 eax, ebx, ecx, edx, esi, edi; u16 ds, es, flags, num; } RmRegs;
#define R    ((volatile RmRegs *)0x8010)
#define LOW  0x9000                                 /* prenosova pamet pod 1 MB, 24 KB */
#define LOWN 32                                     /* sektoru najednou */
extern const u8 real_bin[], real_end[];
extern u8 bios_mask[2];
u32 bios_mem_kb;

/* pristup na pevne nizke adresy; gcc by jinak varoval pred adresami blizko nuly */
static volatile u8 *low(u32 a) { __asm__("" : "+r"(a)); return (u8 *)a; }
#define L32(a) (*(volatile u32 *)low(a))

static void call(int num)                           /* registry uz jsou v R; vraci je tamtez */
{
    R->num = num;
    u32 fl;
    __asm__ volatile("pushf; pop %0; cli" : "=r"(fl));
    u8 a = inb(0x21), b = inb(0xA1), ma = bios_mask[0] | 2, mb = bios_mask[1];      /* klavesy patri nam */
    if (net_irq_line >= 8) mb |= 1 << (net_irq_line - 8); else if (net_irq_line >= 0) ma |= 1 << net_irq_line;
    outb(0x21, ma);
    outb(0xA1, mb);
    u32 t = L32(0x46C);
    ((void (*)(void))0x8000)();
    t = L32(0x46C) - t;                             /* tiky mezitim pocital BIOS */
    if (t < 100000) ticks += t;
    outb(0x21, a);
    outb(0xA1, b);
    if (fl & 0x200) __asm__ volatile("sti");
}

static void clear(void) { memset((void *)R, 0, sizeof *R); }

void bios_init(void)
{
    if (efi.magic) return;
    memcpy((void *)low(0x8000), real_bin, real_end - real_bin);
    for (int i = 0; i < 8; i++) {                   /* PIC zustava presmerovany, obsluha BIOSu se posune za nim */
        L32((0x20 + i) * 4) = L32((0x08 + i) * 4);
        L32((0x28 + i) * 4) = L32((0x70 + i) * 4);
    }
    u32 next = 0, kb = 0;
    for (int i = 0; i < 64; i++) {
        clear();
        R->eax = 0xE820; R->ebx = next; R->ecx = 20; R->edx = 0x534D4150; R->edi = LOW;
        call(0x15);
        if (R->flags & 1 || R->eax != 0x534D4150) break;
        if (L32(LOW + 16) == 1) kb += L32(LOW + 8) / 1024 + (L32(LOW + 12) << 22);
        if (!(next = R->ebx)) break;
    }
    bios_mem_kb = kb;
}

/* ---- disky ---- */
static int rw13(Disk *d, u32 lba, u32 n, void *buf, bool wr)
{
    if (wr) memcpy((void *)low(LOW), buf, n * 512);
    for (int try = 0; try < 3; try++) {
        volatile u16 *p = (u16 *)low(0x8F00);       /* DAP */
        p[0] = 16; p[1] = n; p[2] = LOW; p[3] = 0; p[4] = lba; p[5] = lba >> 16; p[6] = p[7] = 0;
        clear();
        R->eax = wr ? 0x4300 : 0x4200;
        R->edx = d->a;
        R->esi = 0x8F00;
        call(0x13);
        if (!(R->flags & 1)) {
            if (!wr) memcpy(buf, (void *)low(LOW), n * 512);
            return 0;
        }
        clear();
        R->edx = d->a;
        call(0x13);                                 /* reset a znovu */
    }
    return -1;
}

int bios_disks(Disk *out, int max)
{
    int n = 0;
    if (efi.magic) return 0;
    for (int i = 0; i < *low(0x475) && n < max; i++) {
        Disk *d = &out[n];
        clear();
        R->eax = 0x4100; R->ebx = 0x55AA; R->edx = 0x80 + i;
        call(0x13);
        if (R->flags & 1 || (R->ebx & 0xFFFF) != 0xAA55) continue;
        volatile u16 *p = (u16 *)low(LOW);
        for (int k = 0; k < 40; k++) p[k] = 0;
        p[0] = 30;
        clear();
        R->eax = 0x4800; R->edx = 0x80 + i; R->esi = LOW;
        call(0x13);
        if (R->flags & 1 || p[12] != 512) continue;
        memset(d, 0, sizeof *d);
        d->bus = "BIOS";
        snprintf(d->model, sizeof d->model, "Disk %02Xh přes BIOS", 0x80 + i);
        d->sectors = p[10] | p[11] ? 0xFFFFFFFF : p[8] | (u32)p[9] << 16;
        d->a = 0x80 + i;
        d->max = LOWN;
        d->rw = rw13;
        n++;
    }
    return n;
}

/* svazek z CD do pameti hned za jadro; sektory CD maji 2048 bajtu a zacina v 512. (boot/cdboot.asm) */
void bios_cd(int drive, u32 secs)
{
    extern u8 __bss_end[];
    u32 to = ((u32)__bss_end + 0xFFFFF) & ~0xFFFFFu, n = (secs + 3) / 4;
    if (to / 1024 + n * 2 + 1024 > bios_mem_kb) { klog("cd: málo paměti, systém z CD potřebuje aspoň 96 MB"); return; }
    for (u32 i = 0; i < n; ) {
        u32 k = n - i < 12 ? n - i : 12;
        int try = 0;
        for (; try < 5; try++) {
            volatile u16 *p = (u16 *)low(0x8F00);
            p[0] = 16; p[1] = k; p[2] = LOW; p[3] = 0; p[4] = 512 + i; p[5] = p[6] = p[7] = 0;
            clear();
            R->eax = 0x4200; R->edx = drive; R->esi = 0x8F00;
            call(0x13);
            if (!(R->flags & 1)) break;
            clear();
            R->edx = drive;
            call(0x13);
        }
        if (try == 5) { klog("cd: sektor %u nejde přečíst", 512 + i); return; }
        memcpy((void *)(to + i * 2048), (void *)low(LOW), k * 2048);
        i += k;
    }
    efi.ram = to;
    efi.ram_secs = n * 4;
}

/* ---- obraz ---- */
/* Nastavi rozliseni w x h, nebo nejblizsi mensi. Vraci adresu obrazu, 0 = karta to neumi. */
u32 bios_video(int *w, int *h, int *stride)
{
    static u16 modes[256];
    int nm = 0, best = -1, bw = 0, bh = 0, bs = 0;
    u32 base = 0;
    if (efi.magic) return 0;
    volatile u16 *p = (u16 *)low(LOW);
    p[0] = 'V' | 'B' << 8; p[1] = 'E' | '2' << 8;
    clear();
    R->eax = 0x4F00; R->edi = LOW;
    call(0x10);
    if ((R->eax & 0xFFFF) != 0x004F) return 0;
    volatile u16 *list = (u16 *)low(p[7] + (p[8] << 4));    /* seznam muze lezet v prave prectenem bloku */
    while (nm < 256 && list[nm] != 0xFFFF) { modes[nm] = list[nm]; nm++; }
    for (int i = 0; i < nm; i++) {
        clear();
        R->eax = 0x4F01; R->ecx = modes[i]; R->edi = LOW;
        call(0x10);
        volatile u8 *m = low(LOW);
        if ((R->eax & 0xFFFF) != 0x004F || (p[0] & 0x81) != 0x81 || m[25] != 32 || (m[27] != 6 && m[27] != 4)) continue;
        int x = p[9], y = p[10];
        if (x > *w || y > *h || x < 640 || y < 400 || x > MAX_W * 8 || y > MAX_H * 16 || x * y <= bw * bh) continue;
        best = modes[i]; bw = x; bh = y;
        bs = p[8] / 4;
        base = p[20] | (u32)p[21] << 16;
    }
    if (best < 0 || !base) return 0;
    clear();
    R->eax = 0x4F02; R->ebx = 0x4000 | best;
    call(0x10);
    if ((R->eax & 0xFFFF) != 0x004F) return 0;
    *w = bw; *h = bh; *stride = bs;
    return base;
}

/* ---- vypnuti ---- */
void bios_apm_off(void)
{
    if (efi.magic) return;
    static const u16 seq[][3] = { { 0x5301, 0, 0 }, { 0x530E, 0, 0x0102 }, { 0x5307, 1, 3 } };
    for (int i = 0; i < 3; i++) {
        clear();
        R->eax = seq[i][0]; R->ebx = seq[i][1]; R->ecx = seq[i][2];
        call(0x15);
    }
}

bool bios_shift(void) { return !efi.magic && *low(0x417) & 3; }   /* pri startu se drzel Shift */
