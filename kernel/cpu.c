/* Preruseni, casovac, RTC hodiny, restart/vypnuti */
#include "kernel.h"

volatile u32 ticks;
u8 bios_mask[2];                            /* masky preruseni, jak je nechal BIOS (bios.c) */
static volatile bool idling;
static volatile u8 load_hist[120];
static volatile u32 load_pos;
extern u32 isr_table[48];

static struct { u16 lo, sel; u8 zero, type; u16 hi; } __attribute__((packed)) idt[256];

static void pic_init(void)
{
    bios_mask[0] = inb(0x21); bios_mask[1] = inb(0xA1);
    outb(0x20, 0x11); outb(0xA0, 0x11);
    outb(0x21, 0x20); outb(0xA1, 0x28);     /* IRQ0-15 -> INT 0x20-0x2F */
    outb(0x21, 4);    outb(0xA1, 2);
    outb(0x21, 1);    outb(0xA1, 1);
    outb(0x21, 0xFC); outb(0xA1, 0xFF);     /* povolit jen casovac a klavesnici */
}

void cpu_init(void)
{
    for (int i = 0; i < 48; i++) {
        idt[i].lo = isr_table[i];
        idt[i].hi = isr_table[i] >> 16;
        idt[i].sel = 0x08;
        idt[i].type = 0x8E;
    }
    struct { u16 lim; u32 base; } __attribute__((packed)) idtr = { sizeof idt - 1, (u32)idt };
    __asm__ volatile("lidt %0" :: "m"(idtr));
    pic_init();
    u16 div = 1193182 / 100;
    outb(0x43, 0x34);
    outb(0x40, div & 0xFF);
    outb(0x40, div >> 8);
}

static void panic(const Regs *r)
{
    v_hold(false);
    static const char *names[] = {
        "Dělení nulou", "Debug", "NMI", "Breakpoint", "Přetečení", "Meze pole",
        "Neplatná instrukce", "FPU není k dispozici", "Dvojitá chyba", "?", "Neplatný TSS",
        "Chybí segment", "Chyba zásobníku", "Obecná chyba ochrany", "Výpadek stránky" };
    char b[80];
    v_fill(0, 0, SCR_W, SCR_H, ' ', 0x4F);
    v_text(10, 5, " " OS_NAME " ", 0xF4, BL_NONE);
    snprintf(b, sizeof b, "Došlo k závažné chybě %02X: %s", r->num, r->num < 15 ? names[r->num] : "?");
    v_text(10, 8, b, 0x4F, BL_NONE);
    snprintf(b, sizeof b, "EIP=%08X  ERR=%08X  EFLAGS=%08X", r->eip, r->err, r->eflags);
    v_text(10, 10, b, 0x4F, BL_NONE);
    snprintf(b, sizeof b, "EAX=%08X  EBX=%08X  ECX=%08X  EDX=%08X", r->eax, r->ebx, r->ecx, r->edx);
    v_text(10, 11, b, 0x4F, BL_NONE);
    snprintf(b, sizeof b, "ESI=%08X  EDI=%08X  EBP=%08X", r->esi, r->edi, r->ebp);
    v_text(10, 12, b, 0x4F, BL_NONE);
    v_text(10, 15, "SYSTÉM ZASTAVEN - restartujte počítač", 0x4E, BL_NONE);
    v_cursor_show(false);
    for (;;) __asm__ volatile("cli; hlt");
}

void irq_enable(int line)
{
    if (efi.magic) return;
    if (line >= 8) { outb(0xA1, inb(0xA1) & ~(1 << (line - 8))); line = 2; }
    outb(0x21, inb(0x21) & ~(1 << line));
}

u32 usec(void)
{
    if (efi.magic) return efi_usec();
    u32 t, c;
    do {                                            /* tik nesmi prijit mezi ctenim */
        t = ticks;
        outb(0x43, 0);
        c = inb(0x40);
        c |= inb(0x40) << 8;
    } while (t != ticks);
    c = 11931 - (c > 11931 ? 11931 : c);
    return t * 10000 + c * 10000 / 11931;
}

u32  pci_read(u32 a)         { outl(0xCF8, 0x80000000 | a); return inl(0xCFC); }
void pci_write(u32 a, u32 v) { outl(0xCF8, 0x80000000 | a); outl(0xCFC, v); }

/* ---- zvuk: reproduktor v pocitaci, tony hraje casovac z fronty ---- */
static volatile struct { u16 hz, len; } tones[64];
static volatile u32 thead, ttail, tone_end;
static bool playing;

static void speaker(u32 hz)
{
    if (hz) {
        u32 d = 1193182 / hz;
        outb(0x43, 0xB6);
        outb(0x42, d);
        outb(0x42, d >> 8);
    }
    outb(0x61, (inb(0x61) & ~3) | (hz ? 3 : 0));
}

void sound(int hz, int len)                         /* do fronty; 0, 0 = ticho a fronta pryc */
{
    if (!hz && !len) { ttail = thead; tone_end = ticks; return; }
    u32 n = (thead + 1) % 64;
    if (n == ttail) return;
    tones[thead].hz = hz;
    tones[thead].len = len;
    thead = n;
}

int sound_left(void) { return (thead + 64 - ttail) % 64 + playing; }

static void sound_tick(void)
{
    if (playing && (int)(ticks - tone_end) < 0) return;
    if (thead == ttail) { if (playing) speaker(0); playing = false; return; }
    speaker(tones[ttail].hz);
    tone_end = ticks + tones[ttail].len;
    ttail = (ttail + 1) % 64;
    playing = true;
}

/* zatizeni: v kolika ze 100 tiku za sekundu procesor nespal */
static void timer_tick(void)
{
    static u32 busy;
    if (!idling) busy++;
    if (!(++ticks % 10)) power_poll();
    sound_tick();
    if (ticks % 100) return;
    load_pos = (load_pos + 1) % 120;
    load_hist[load_pos] = busy;
    busy = 0;
}

void cpu_idle(void)
{
    idling = true;
    __asm__ volatile("hlt");
    idling = false;
}

void cpu_sleep(u32 t) { for (u32 s = ticks; ticks - s < t; ) cpu_idle(); }

int cpu_load(int ago) { return load_hist[(load_pos + 120 - ago) % 120]; }

void isr_handler(Regs *r)
{
    if (r->num < 32) panic(r);
    if (efi.magic) {                                /* z UEFI jen casovac procesoru, klavesnice se cte pri nem */
        if (r->num != 0x20) return;
        timer_tick();
        efi_eoi();
        efi_tick();
        return;
    }
    if (r->num == 0x20) timer_tick();
    else if (r->num == 0x21) kbd_irq();
    else if (r->num == 0x2C && (int)r->num != 0x20 + net_irq_line) kbd_irq();
    else if ((int)r->num == 0x20 + net_irq_line) {
        static int alien;                           /* na sdilene lince vola nekdo, koho neobsluhujeme: vypnout ji, */
        if (net_irq()) alien = 0;                   /* sit se stejne kontroluje i v ui_idle() */
        else if (++alien > 2000) {
            int l = net_irq_line, port = l < 8 ? 0x21 : 0xA1;
            outb(port, inb(port) | 1 << (l & 7));
        }
    }
    if (r->num >= 0x28) outb(0xA0, 0x20);
    outb(0x20, 0x20);
}

/* ---- CMOS ---- */
static u8 cmos_get(u8 reg) { outb(0x70, reg); return inb(0x71); }
static void cmos_set(u8 reg, u8 v) { outb(0x70, reg); outb(0x71, v); }
static u8 from_bcd(u8 v) { return (v & 15) + (v >> 4) * 10; }
static u8 to_bcd(u8 v) { return v / 10 << 4 | v % 10; }

void rtc_read(DateTime *t)
{
    static const u8 regs[6] = { 9, 8, 7, 4, 2, 0 };
    u8 a[6], b[6];
    do {                                    /* cist dokud neni stabilni */
        while (cmos_get(0x0A) & 0x80) { }
        for (int i = 0; i < 6; i++) a[i] = cmos_get(regs[i]);
        while (cmos_get(0x0A) & 0x80) { }
        for (int i = 0; i < 6; i++) b[i] = cmos_get(regs[i]);
    } while (memcmp(a, b, 6));
    u8 mode = cmos_get(0x0B);
    bool pm = a[3] & 0x80;
    a[3] &= 0x7F;
    if (!(mode & 4)) for (int i = 0; i < 6; i++) a[i] = from_bcd(a[i]);
    if (!(mode & 2)) a[3] = a[3] % 12 + (pm ? 12 : 0);
    *t = (DateTime){ 2000 + a[0], a[1], a[2], a[3], a[4], a[5] };
}

void rtc_write(const DateTime *t)
{
    u8 mode = cmos_get(0x0B);
    u8 v[6] = { t->year % 100, t->mon, t->day, t->hour, t->min, t->sec };
    static const u8 regs[6] = { 9, 8, 7, 4, 2, 0 };
    mode |= 2;                              /* 24h rezim */
    cmos_set(0x0B, mode | 0x80);
    for (int i = 0; i < 6; i++) cmos_set(regs[i], mode & 4 ? v[i] : to_bcd(v[i]));
    cmos_set(0x0B, mode & 0x7F);
}

u32 mem_total_kb(void)
{
    if (bios_mem_kb) return bios_mem_kb;
    u32 hi = cmos_get(0x34) | cmos_get(0x35) << 8;     /* 64KB bloky nad 16 MB */
    if (hi) return 16384 + hi * 64;
    return 1024 + (cmos_get(0x30) | cmos_get(0x31) << 8);
}

u32 mem_used_kb(void)
{
    extern u8 __image_end[], __bss_start[], __bss_end[];
    return ((u32)__image_end - 0x10000 + (__bss_end - __bss_start)) / 1024;
}

/* ---- zpravy od spousteciho skriptu: QEMU fw_cfg, soubor opt/kalash/host = "8080:80:10.0.2.15" ---- */
int host_port, host_guest_port;
u32 host_guest_ip;

static u32 fw_be(int bytes) { u32 v = 0; while (bytes--) v = v << 8 | inb(0x511); return v; }

void host_init(void)
{
    char name[56], v[40], ip[20];
    outw(0x510, 0);
    if (fw_be(4) != 0x51454D55) return;             /* "QEMU" */
    outw(0x510, 0x19);
    for (u32 n = fw_be(4); n && n < 200; n--) {
        u32 size = fw_be(4), sel = fw_be(2);
        fw_be(2);
        for (int i = 0; i < 56; i++) name[i] = inb(0x511);
        name[55] = 0;
        if (strcmp(name, "opt/kalash/host") || size >= sizeof v) continue;
        outw(0x510, sel);
        for (u32 i = 0; i < size; i++) v[i] = inb(0x511);
        v[size] = 0;
        const char *p = v;
        int a = parse_int(&p), b = *p++ == ':' ? parse_int(&p) : -1;
        if (a < 1 || b < 1 || *p != ':') return;
        strlcpy(ip, p + 1, sizeof ip);
        if (!net_parse_ip(ip, &host_guest_ip)) return;
        host_port = a;
        host_guest_port = b;
        return;
    }
}

/* ukonci QEMU se stavem 99, tools/run.sh ho pak spusti znovu s novou siti */
void host_relaunch(void)
{
    if (host_port && settings_need_relaunch()) outl(0xF4, 49);
}

void reboot(void)
{
    session_now();
    host_relaunch();                        /* zmena site potrebuje i nove spusteni QEMU */
    __asm__ volatile("cli");
    for (int i = 0; i < 100000 && (inb(0x64) & 2); i++) { }
    outb(0x64, 0xFE);
    if (efi.magic) {                        /* novejsi pocitace: reset pres cipset */
        for (u32 t = efi_usec(); efi_usec() - t < 100000; ) { }
        outb(0xCF9, 6);
        for (u32 t = efi_usec(); efi_usec() - t < 100000; ) { }
    }
    struct { u16 lim; u32 base; } __attribute__((packed)) none = { 0, 0 };
    __asm__ volatile("lidt %0; int3" :: "m"(none));
    for (;;) __asm__ volatile("hlt");
}

/* ACPI: v tabulce FADT jsou porty, v DSDT objekt _S5_ s hodnotou pro vypnuto.
 * Tlacitko na pocitaci (a Shutdown v Proxmoxu) ohlasi bit 8 stavoveho portu. */
static u16 pm_cnt[2], pm_evt[2], pm_en;
static u8 pm_off[2];
static u32 off_at;
static const u8 *acpi_find(const u8 *from, u32 len)
{
    for (const u8 *p = from; p < from + len; p += 16) {
        u8 sum = 0;
        if (memcmp(p, "RSD PTR ", 8)) continue;
        for (int i = 0; i < 20; i++) sum += p[i];
        if (!sum) return p;
    }
    return NULL;
}

void acpi_init(void)
{
#define U32(p) (*(const u32 *)(p))
    const u8 *ebda = (const u8 *)0x40E, *f = NULL, *r = NULL;
    __asm__("" : "+r"(ebda));
    if (!efi.magic) r = acpi_find((const u8 *)((u32)*(const u16 *)ebda << 4), 1024);
    if (!r) r = acpi_find((const u8 *)0xE0000, 0x20000);
    if (efi.rsdp) r = (const u8 *)efi.rsdp;
    if (!r) return;
    int step = !U32(r + 16) || efi.magic ? 8 : 4;   /* XSDT ma 64bitove adresy, RSDT 32bitove */
    if (r[15] < 2 || !U32(r + 24) || U32(r + 28)) step = 4;
    const u8 *t = (const u8 *)U32(r + (step == 8 ? 24 : 16));
    if (!t) return;
    for (u32 i = 36; i + step <= U32(t + 4); i += step) if (step == 4 || !U32(t + i + 4)) if (!memcmp((const u8 *)U32(t + i), "FACP", 4)) f = (const u8 *)U32(t + i);
    if (!f) return;
    const u8 *d = (const u8 *)U32(f + 40), *s = NULL;
    if (!d && U32(f + 4) >= 148 && !U32(f + 144)) d = (const u8 *)U32(f + 140);
    if (!d) return;
    u32 len = U32(d + 4);
    for (u32 i = 36; i + 20 < len && !s; i++) if (!memcmp(d + i, "_S5_", 4) && d[i + 4] == 0x12) s = d + i + 5;
    if (!s) return;
    s += (*s >> 6) + 2;                             /* delka a pocet prvku */
    for (int i = 0; i < 2; i++) { if (*s == 0x0A) s++; pm_off[i] = *s++; }
    u16 smi = U32(f + 48);
    pm_cnt[0] = U32(f + 64); pm_cnt[1] = U32(f + 68);
    if (!pm_cnt[0]) return;
    if (!(inw(pm_cnt[0]) & 1) && smi && f[52]) {    /* prepnout pocitac do rezimu ACPI */
        outb(smi, f[52]);
        for (int i = 0; i < 300 && !(inw(pm_cnt[0]) & 1); i++) cpu_sleep(1);
    }
    if (f[112] & 0x10 || f[88] < 4) return;         /* tlacitko neni na pevnem portu */
    pm_evt[0] = U32(f + 56); pm_evt[1] = U32(f + 60);
    pm_en = f[88] / 2;
    for (int i = 0; i < 2; i++) if (pm_evt[i]) { outw(pm_evt[i], 0xFFFF); outw(pm_evt[i] + pm_en, 0x100); }
    klog("acpi: vypínací tlačítko je připravené");
#undef U32
}

static void acpi_off(void)
{
    if (!pm_cnt[0]) return;
    for (int i = 0; i < 2; i++) if (pm_cnt[i]) outw(pm_cnt[i], (inw(pm_cnt[i]) & 0x203) | pm_off[i] << 10 | 1 << 13);
    cpu_sleep(50);
}

/* vola se z casovace; vypne se az v getkey(), ne uprostred zapisu na disk */
void power_poll(void)
{
    for (int i = 0; i < 2; i++) if (pm_evt[i] && inw(pm_evt[i]) & 0x100) { outw(pm_evt[i], 0x100); if (!off_at) off_at = ticks; }
    if (off_at && ticks - off_at > 200) kbd_break = true;     /* na klavesu nikdo neceka: prerusit, co bezi */
}

void power_check(void)
{
    if (!off_at) return;
    log_event("INFO", "vypnutí tlačítkem");
    poweroff();
}

void poweroff(void)
{
    session_now();
    disk_flush();
    acpi_off();
    bios_apm_off();
    outw(0x604, 0x2000);                    /* QEMU */
    outw(0xB004, 0x2000);                   /* Bochs / stare QEMU */
    outw(0x4004, 0x3400);                   /* VirtualBox */
    v_cursor_show(false);
    v_fill(0, 0, SCR_W, SCR_H, ' ', 0x00);
    v_text(SCR_W / 2 - 18, SCR_H / 2, "Nyní můžete počítač bezpečně vypnout.", 0x0E, BL_HIDE);
    for (;;) { v_blink_tick(); __asm__ volatile("hlt"); }
}
