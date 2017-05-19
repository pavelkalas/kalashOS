/* Start systemu: skutecna inicializace, jeji zaznam (DMESG) a uvodni obrazovka */
#include "kernel.h"
#include "logo.inc"

/* ---- zaznam ze startu ---- */
#define KL 128
static struct { u32 us; char s[120]; u8 kind; } kl[KL];    /* kind: 0 zprava, 1 OK, 2 chyba */
static int nkl;
static bool verbose;                                /* zaznam je prave na obrazovce */

static void line_draw(int i, int y)
{
    char t[24];
    v_fill(0, y, SCR_W, 1, ' ', 0x07);
    if (kl[i].kind) {
        int x = v_text(0, y, "[", 0x07, BL_NONE);
        x = v_text(x, y, kl[i].kind == 1 ? "  OK  " : "CHYBA ", kl[i].kind == 1 ? 0x0A : 0x0C, BL_NONE);
        v_text(v_text(x, y, "] ", 0x07, BL_NONE), y, kl[i].s, 0x07, BL_NONE);
        return;
    }
    snprintf(t, sizeof t, "[%5u.%06u] ", kl[i].us / 1000000, kl[i].us % 1000000);
    int x = v_text(0, y, t, 0x08, BL_NONE);
    char *c = strchr(kl[i].s, ':');                 /* cast pred dvojteckou je zdroj zpravy */
    for (char *p = kl[i].s; *p; p++) v_put(x++, y, *p, c && p <= c ? 0x0B : 0x07, BL_NONE);
}

static void log_draw(void)
{
    int from = nkl > SCR_H ? nkl - SCR_H : 0;
    for (int y = 0; y < SCR_H; y++) if (from + y < nkl) line_draw(from + y, y); else v_fill(0, y, SCR_W, 1, ' ', 0x07);
}

static void add(int kind, const char *fmt, va_list ap)
{
    if (nkl == KL) return;
    kl[nkl].us = usec();
    kl[nkl].kind = kind;
    vsnprintf(kl[nkl].s, sizeof kl[0].s, fmt, ap);
    nkl++;
    if (verbose) { log_draw(); ui_sleep(2); }
}

void klog(const char *fmt, ...) { va_list ap; va_start(ap, fmt); add(0, fmt, ap); va_end(ap); }
static void unit(bool ok, const char *fmt, ...) { va_list ap; va_start(ap, fmt); add(ok ? 1 : 2, fmt, ap); va_end(ap); }

void klog_print(void)                               /* prikaz DMESG */
{
    for (int i = 0; i < nkl && !kbd_break; i++) {
        if (kl[i].kind) kprintf("[%s] %s\n", kl[i].kind == 1 ? "  OK  " : "CHYBA ", kl[i].s);
        else kprintf("[%5u.%06u] %s\n", kl[i].us / 1000000, kl[i].us % 1000000, kl[i].s);
    }
}

/* ---- uvodni obrazovka ---- */
static volatile u32 *fb;
static int fw, fh, fs, lx, ly, sx, sy;
static u32 bg;
static bool splash, key_safe, key_log;
static u32 splash_from, frame_last;

static u32 blend(u32 a, u32 b, int k)               /* k 0-256: kolik je tam b */
{
    u32 rb = ((a & 0xFF00FF) * (256 - k) + (b & 0xFF00FF) * k) >> 8, g = ((a & 0xFF00) * (256 - k) + (b & 0xFF00) * k) >> 8;
    return (rb & 0xFF00FF) | (g & 0xFF00);
}

static void logo(int alpha)                         /* alpha 0-256 */
{
    int x = 0, y = 0;
    for (unsigned i = 0; i < sizeof logo_rle; i++) {
        int v = logo_rle[i] >> 4;
        for (int n = (logo_rle[i] & 15) + 1; n; n--) {
            u32 c = x < LOGO_TEXT ? blend(0x5CD6F5, 0x2A5BD7, (x + y) * 256 / (LOGO_TEXT + LOGO_H)) : x < LOGO_OS ? 0xF1F4FA : 0x6FC9F2;
            fb[(ly + y) * fs + lx + x] = blend(bg, v_rgb(c), v * alpha / 15);
            if (++x == LOGO_W) { x = 0; y++; }
        }
    }
}

static int isin(int a)                              /* cela otacka = 4096, vysledek -2048..2048 */
{
    a &= 4095;
    u32 h = a & 2047, t = h * (2048 - h) >> 4;
    int s = 16 * t * 2048 / (1310720 - 4 * t);
    return a < 2048 ? s : -s;
}

#define SPIN 72
static void spinner(u32 t, int alpha)               /* sest tecek po kruznici, dole zpomaluji */
{
    static u32 img[SPIN * SPIN];
    for (int i = 0; i < SPIN * SPIN; i++) img[i] = bg;
    for (int d = 0; d < 6; d++) {
        int p = (int)(t * 4096 / 180) - d * 210, a = p + isin(p) * 5 / 17 + 1024;     /* 1024 = nahore je rychle */
        int cx = (SPIN / 2 << 4) + isin(a + 1024) * 24 / 128, cy = (SPIN / 2 << 4) + isin(a) * 24 / 128;
        for (int y = (cy >> 4) - 5; y <= (cy >> 4) + 5; y++)
            for (int x = (cx >> 4) - 5; x <= (cx >> 4) + 5; x++) {
                int dx = (x << 4) + 8 - cx, dy = (y << 4) + 8 - cy, q = dx * dx + dy * dy, r = 0;
                for (int b = 64; b; b >>= 1) if ((r + b) * (r + b) <= q) r += b;
                int cov = 56 + 8 - r;               /* polomer 3,5 bodu, okraj vyhlazeny */
                if (cov <= 0 || x < 0 || y < 0 || x >= SPIN || y >= SPIN) continue;
                img[y * SPIN + x] = blend(img[y * SPIN + x], v_rgb(0xDCE6F5), (cov > 16 ? 16 : cov) * alpha / 16);
            }
    }
    for (int y = 0; y < SPIN; y++) for (int x = 0; x < SPIN; x++) fb[(sy + y) * fs + sx + x] = img[y * SPIN + x];
}

static void frame(void)                             /* vola i ui_idle(), takze se toci i pri cekani na sit */
{
    if (ticks - frame_last < 2) return;
    frame_last = ticks;
    u32 t = ticks - splash_from;
    if (t <= 34) logo(t < 32 ? t * 8 : 256);
    if (t > 25) spinner(t - 25, t < 57 ? (t - 25) * 8 : 256);
    while (kbd_hit()) {
        int k = getkey();
        if (k == KEY_F8) key_safe = true;
        if (k == KEY_ESC) key_log = true;
    }
}

static void splash_begin(void)
{
    fb = v_pixels(&fw, &fh, &fs, &bg);
    if (!fb) { verbose = true; log_draw(); return; }        /* textovy rezim: rovnou vypis */
    lx = (fw - LOGO_W) / 2;
    ly = fh * 2 / 5 - LOGO_H / 2;
    sx = (fw - SPIN) / 2;
    sy = fh * 3 / 4 - SPIN / 2;
    splash_from = ticks;
    splash = true;
    ui_idle_hook = frame;
}

static void splash_end(void)
{
    if (!splash) return;
    while (ticks - splash_from < 260 && !key_log && !key_safe) { ui_idle(); cpu_idle(); }
    ui_idle_hook = NULL;
    splash = false;
    for (int a = 256; a >= 0; a -= 32) {
        u32 t = ticks;
        logo(a);
        spinner(t - splash_from - 25, a);
        while (ticks - t < 2) cpu_idle();
    }
    v_redraw();
}

/* ---- zjisteny hardware ---- */
static void probe_cpu(void)
{
    u32 r[12], a, b, c, d;
    char name[49];
#define CPUID(l) __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(l), "c"(0))
    CPUID(0x80000000);
    if (a >= 0x80000004) {
        for (int i = 0; i < 3; i++) { CPUID(0x80000002 + i); r[i * 4] = a; r[i * 4 + 1] = b; r[i * 4 + 2] = c; r[i * 4 + 3] = d; }
        memcpy(name, r, 48);
    } else { CPUID(0); memcpy(name, &b, 4); memcpy(name + 4, &d, 4); memcpy(name + 8, &c, 4); name[12] = 0; }
    name[48] = 0;
    char *p = name;
    while (*p == ' ') p++;
    CPUID(1);
    klog("cpu: %s", p);
    klog("cpu: rodina %u, model %u, revize %u;%s%s%s%s", (a >> 8 & 15) + (a >> 20 & 255), (a >> 4 & 15) | (a >> 12 & 0xF0), a & 15,
         d & 1 ? " fpu" : "", d >> 4 & 1 ? " tsc" : "", d >> 25 & 1 ? " sse" : "", c >> 30 & 1 ? " rdrand" : "");
}

static void probe_pci(void)
{
    static const struct { u16 cls; const char *name; } t[] = { { 0x0100, "řadič SCSI" }, { 0x0101, "řadič IDE" }, { 0x0104, "řadič RAID" }, { 0x0106, "řadič SATA" }, { 0x0107, "řadič SAS" },
        { 0x0108, "řadič NVMe" }, { 0x0180, "řadič disků" }, { 0x0200, "síťová karta Ethernet" },
        { 0x0300, "grafická karta VGA" }, { 0x0401, "zvuková karta" }, { 0x0600, "most procesoru" }, { 0x0601, "most ISA" }, { 0x0604, "most PCI" },
        { 0x0680, "systémový most" }, { 0x0C03, "řadič USB" }, { 0x0C05, "sběrnice SMBus" } };
    for (int k = 0; k < npci; k++) {
        const PciDev *d = &pci[k];
        const char *n = "zařízení";
        for (unsigned i = 0; i < sizeof t / sizeof *t; i++) if (t[i].cls == d->cls) n = t[i].name;
        klog("pci: %02X:%02X.%u  %04X:%04X  %s", d->a >> 16, d->a >> 11 & 31, d->a >> 8 & 7, d->ven, d->dev, n);
    }
}

/* ---- start ---- */
void kmain(void)
{
    char n[16], n2[16];
    extern u8 __image_end[], __bss_end[];
    cred.admin = true;                              /* nez se nekdo prihlasi */
    strlcpy(auth_user, "ADMIN", sizeof auth_user);
    cpu_init();
    efi_init();
    bios_init();
    kbd_init();
    __asm__ volatile("sti");
    klog("kernel: %s %s, i486, překladač GCC " __VERSION__, OS_NAME, OS_VER);
    probe_cpu();
    klog("mem: %s KB celkem, jádro %u KB, statická data %u KB", fmt_num(mem_total_kb(), n), ((u32)__image_end - 0x10000) / 1024,
         ((u32)__bss_end - 0x100000) / 1024);
    klog(efi.magic ? "irq: start z UEFI, časovač v procesoru, 100 Hz" : "irq: PIC přesměrován na vektory 0x20-0x2F, časovač 100 Hz");
    DateTime t;
    rtc_read(&t);
    klog("rtc: %02d.%02d.%d %02d:%02d:%02d", t.day, t.mon, t.year, t.hour, t.min, t.sec);

    pci_init();
    acpi_init();
    if (efi.magic) xhci_init();
    disk_init();
    if (!sys_disk) klog("disk: disk se systémem se nepodařilo najít");
    int r = fs_init(), sr = E_IO;
    fs_mount_all();
    VolInfo vi;
    for (int i = 0; fs_volume(i, &vi); i++)
        if (vi.letter) klog("fat%d: %c: %s, %s KB%s", vi.f32 ? 32 : 16, vi.letter, vi.label[0] ? vi.label : "bez jmenovky", fmt_num(vi.total, n), i ? "" : ", systém");
    if (!r && sys_base && !sys_media) install_loader();     /* po aktualizaci disku vymenit i zavadec pro UEFI */
    settings_defaults(&cfg);
    if (!r) sr = settings_load(&cfg);
    klog(sr ? "cfg: vlastní nastavení není, platí výchozí" : "cfg: načteno \\SYSTEM\\SETTINGS.CFG");
    perm_load();
    host_init();

    v_init(cfg.res_w, cfg.res_h);
    mouse_init();
    if (v_pixels(&fw, &fh, &fs, &bg)) klog("video: %s, %dx%dx32, písmo 8x16, %dx%d znaků", v_kind, fw, fh, SCR_W, SCR_H);
    else klog("video: karta bez grafiky, textový režim %dx%d", SCR_W, SCR_H);
    if (cfg.boot_mode == 0) splash_begin();
    else { verbose = true; log_draw(); }

    probe_pci();
    if (!efi.magic) klog("kbd: řadič i8042, klávesnice PS/2");
    unit(!r, r ? "Souborový systém nelze připojit, soubory nebudou dostupné" : "Připojen svazek C:");
    bool nic = net_init();
    if (nic) klog("net: karta %s, %02X:%02X:%02X:%02X:%02X:%02X, linka %s", net_card(), net.mac[0], net.mac[1], net.mac[2], net.mac[3], net.mac[4], net.mac[5],
                  net_link() ? "aktivní" : "bez signálu");
    net_quick = true;
    bool up = nic && !net_up(false);
    net_quick = false;
    if (up) klog("net: %s, brána %s (%s)", net_ipstr(net.ip, n), net_ipstr(net.gw, n2), cfg.net_static ? "ručně" : "DHCP");
    if (nic) unit(up, up ? "Síť je připravena" : "Síť: %s", net_error);
    else klog("net: podporovaná síťová karta nenalezena");
    if (!r) log_event("INFO", "start systému %s %s", OS_NAME, OS_VER);
    unit(true, "Spuštěn protokol událostí");
    bool users = auth_enabled();
    unit(true, users ? "Správa účtů: přihlášení je vyžadováno" : "Správa účtů: žádné účty, start bez přihlášení");
    if (cfg.web_auto && !key_safe) {
        const char *e = web_start(cfg.web_path, cfg.web_port, cfg.web_live, cfg.web_list, cfg.web_pass);
        unit(!e, e ? "HTTP server: %s" : "HTTP server zveřejňuje %pP", e ? e : cfg.web_path);
    }
    klog("kernel: start dokončen, spouštím terminál");

    splash_end();
    while (kbd_hit()) if (getkey() == KEY_F8) key_safe = true;
    if (key_safe) {                                 /* F8: nouzovy start s vychozim nastavenim */
        web_stop();
        Settings s = cfg;
        settings_defaults(&cfg);
        cfg.autoexec = 0;
        cfg.tries = s.tries;                        /* ochrana hesel plati i tady */
        cfg.lock_secs = s.lock_secs;
        cfg.autolock = s.autolock;
        cfg.min_pass = s.min_pass;
        net.ip = 0;
        v_init(cfg.res_w, cfg.res_h);
        log_event("WARN", "nouzový start s výchozím nastavením");
    }
    if (key_log) { verbose = true; log_draw(); }
    if (verbose && cfg.boot_mode != 2) ui_sleep(key_log ? 1500 : 120);
    verbose = false;
    kbd_flush();
    kbd_break = false;
    term_base = cfg.color;
    term_color(term_base);
    if (cfg.keyb) kbd_cz = cfg.keyb == 1;
    v_fill(0, 0, SCR_W, SCR_H, ' ', 0x07);
    auth_login(false);
    shell_run(key_safe);
}
