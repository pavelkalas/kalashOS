/* Beh po startu z UEFI: bez BIOSu a radice preruseni. Casovac je v procesoru (APIC), klavesnice se jen
 * ctou, obraz a pamet zjistil zavadec (boot/efi.c). Taky strankovani: jadro je 32bitove, ale nova PC
 * davaji registry karet i obraz nad 4 GB, takze se namapuji do okna 256-768 MB. */
#include "kernel.h"

Efi efi;
static u32 pdpt[8] __attribute__((aligned(32)));
static u32 pd[4][1024] __attribute__((aligned(4096)));      /* 2MB stranky, 64bitove polozky */
static u32 win = 0x10000000;
static bool paging;

static u32  rdmsr(u32 r) { u32 a, d; __asm__ volatile("rdmsr" : "=a"(a), "=d"(d) : "c"(r)); return a; }
static void wrmsr(u32 r, u32 a, u32 d) { __asm__ volatile("wrmsr" :: "c"(r), "a"(a), "d"(d)); }
static uint64_t tsc(void) { uint64_t t; __asm__ volatile("rdtsc" : "=A"(t)); return t; }

static bool cpu_has(u32 bits)
{
    u32 a = 1, b, c = 0, d;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
    return (d & bits) == bits;
}

static bool page_on(void)
{
    if (paging) return true;
    if (!cpu_has(1 << 3 | 1 << 5 | 1 << 6 | 1 << 16)) return false;     /* PSE, MSR, PAE, PAT */
    for (int k = 0; k < 4; k++) {
        pdpt[k * 2] = (u32)pd[k] | 1;
        for (u32 i = 0; i < 512; i++) pd[k][i * 2] = ((u32)k << 30 | i << 21) | 0x83;
    }
    wrmsr(0x277, 0x00070106, 0x00070406);           /* PAT: polozka 1 = slucovani zapisu, pro rychly obraz */
    __asm__ volatile("mov %%cr4, %%eax; or $0x30, %%eax; mov %%eax, %%cr4; mov %0, %%cr3;"
                     "mov %%cr0, %%eax; or $0x80000000, %%eax; mov %%eax, %%cr0" :: "r"(pdpt) : "eax", "memory");
    return paging = true;
}

static void flush_tlb(void) { __asm__ volatile("mov %%cr3, %%eax; mov %%eax, %%cr3" ::: "eax", "memory"); }

/* adresa zarizeni -> adresa pro jadro; screen = obraz (zapisy se smi slucovat). 0 = nejde to */
u32 map_device(u32 lo, u32 hi, u32 size, bool screen)
{
    if (!hi && !screen) return lo;
    if (!page_on()) return hi ? 0 : lo;
    u32 off = lo & 0x1FFFFF, n = (off + size + 0x1FFFFF) >> 21, at = win;
    u32 kind = screen ? 0x8B : 0x9B;                /* PWT = polozka 1 v PAT, PCD+PWT = bez mezipameti */
    if (!hi) {                                      /* pod 4 GB zustane na sve adrese */
        for (u32 i = 0; i < n; i++) { u32 a = (lo & ~0x1FFFFFu) + (i << 21); pd[a >> 30][(a >> 21 & 511) * 2] = a | kind; }
        flush_tlb();
        return lo;
    }
    if (win + (n << 21) > 0x30000000) return 0;
    for (u32 i = 0; i < n; i++, win += 1 << 21) {
        uint64_t a = ((uint64_t)hi << 32 | (lo & ~0x1FFFFFu)) + ((uint64_t)i << 21);
        pd[win >> 30][(win >> 21 & 511) * 2] = (u32)a | kind;
        pd[win >> 30][(win >> 21 & 511) * 2 + 1] = a >> 32;
    }
    flush_tlb();
    return at + off;
}

/* ---- casovac v procesoru ---- */
static bool x2;
static volatile u32 *apic;
static u32  ard(u32 r) { return x2 ? rdmsr(0x800 + r / 16) : apic[r / 4]; }
static void awr(u32 r, u32 v) { if (x2) wrmsr(0x800 + r / 16, v, 0); else apic[r / 4] = v; }
void efi_eoi(void) { awr(0xB0, 0); }

u32 efi_usec(void)
{
    static uint64_t t0;
    uint64_t t = tsc();
    if (!t0) t0 = t;
    return (t - t0) * 1000 / efi.tsc_khz;
}

static void timer_start(void)
{
    u32 b = rdmsr(0x1B);
    x2 = b >> 10 & 1;
    apic = (u32 *)(b & 0xFFFFF000);
    if (!x2) wrmsr(0x1B, b | 1 << 11, 0);
    awr(0x80, 0);
    awr(0xF0, 0x12F);                               /* zapnout, falesna preruseni na vektor 0x2F */
    awr(0x350, 0x10000);
    awr(0x360, 0x10000);
    awr(0x3E0, 3);                                  /* delic 16 */
    awr(0x320, 0x10000);
    awr(0x380, 0xFFFFFFFF);
    uint64_t t = tsc();
    while (tsc() - t < (uint64_t)efi.tsc_khz * 50) { }
    u32 n = (0xFFFFFFFF - ard(0x390)) / 5;          /* za 10 ms */
    awr(0x320, 0x20020);                            /* periodicky na vektor 0x20 */
    awr(0x380, n ? n : 1);
}

/* i8042: notebooky a starsi desky ho maji i pod UEFI. Vraci false, kdyz tam neni. */
bool efi_ps2;
static bool ps2_wait(u8 mask, u8 want) { for (u32 t = efi_usec(); efi_usec() - t < 50000; ) if ((inb(0x64) & mask) == want) return true; return false; }
static void ps2_start(void)
{
    if (inb(0x64) == 0xFF || !ps2_wait(2, 0)) return;
    outb(0x64, 0xAD); ps2_wait(2, 0);
    outb(0x64, 0xA7); ps2_wait(2, 0);
    for (int i = 0; i < 32 && inb(0x64) & 1; i++) inb(0x60);
    outb(0x64, 0x20);
    if (!ps2_wait(1, 1)) return;
    u8 c = inb(0x60);
    ps2_wait(2, 0);
    outb(0x64, 0x60); ps2_wait(2, 0);
    outb(0x60, (c | 0x40) & ~0x13); ps2_wait(2, 0);         /* preklad na sadu 1, bez preruseni */
    outb(0x64, 0xAE); ps2_wait(2, 0);
    outb(0x60, 0xF4);                               /* klavesnice, posilej */
    if (ps2_wait(1, 1)) inb(0x60);
    efi_ps2 = true;
    klog("kbd: řadič i8042");
}

void efi_tick(void)                                 /* z preruseni casovace */
{
    for (int i = 0; efi_ps2 && i < 8 && inb(0x64) & 1; i++) kbd_irq();
    xhci_tick();
}

void efi_init(void)
{
    const Efi *p = (const Efi *)0x7E00;
    __asm__("" : "+r"(p));
    if (p->magic != 0x4946454B || !p->tsc_khz) return;
    efi = *p;
    ((volatile Efi *)p)->magic = 0;
    outb(0x21, 0xFF); outb(0xA1, 0xFF);             /* stary radic preruseni umlcet */
    bios_mem_kb = efi.mem_kb;
    timer_start();
    ps2_start();
}

/* svazek nacteny do pameti z instalacni flashky nebo CD */
static int ram_rw(Disk *d, u32 lba, u32 n, void *buf, bool wr)
{
    u8 *a = (u8 *)d->a + lba * 512;
    if (wr) memcpy(a, buf, n * 512); else memcpy(buf, a, n * 512);
    return 0;
}

Disk *efi_ramdisk(void)
{
    Disk *d = efi.ram ? disk_new("RAM", ram_rw, NULL) : NULL;
    if (!d) return NULL;
    strlcpy(d->model, "Instalační médium v paměti", sizeof d->model);
    d->a = efi.ram;
    disk_add(d, efi.ram_secs, 0);
    return d;
}
