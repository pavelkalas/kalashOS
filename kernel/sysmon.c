/* Monitor systemu (zive hodnoty) a rolujici okno O systemu */
#include "kernel.h"

#define A 0x1B
#define GW (SCR_W - 32)                             /* sloupcu grafu = sekund */
#define GH (7 + (SCR_H - 25) / 3)
#define CY (GH + 4)                                 /* ramecek Kapacita */
#define EY (CY + 4)                                 /* ramecek Udalosti */
#define SX (SCR_W - 30)                             /* ramecek System */
#define EV (SCR_H - 3 - EY)                         /* zobrazenych udalosti */

static void bar(int x, int y, int w, u32 used, u32 total)
{
    while (total > 0xFFFFFF) { total >>= 1; used >>= 1; }
    u32 pct = total ? used * 100 / total : 0;
    int fill = pct * w / 100;
    u8 c = pct < 70 ? 0x1A : pct < 90 ? 0x1E : 0x1C;
    char b[8];
    for (int i = 0; i < w; i++) v_put(x + i, y, i < fill ? '█' : '░', i < fill ? c : 0x18, BL_NONE);
    snprintf(b, sizeof b, "%3d %%", (int)pct);
    v_text(x + w + 1, y, b, 0x1F, BL_NONE);
}

static void row(int y, const char *name, const char *val)
{
    v_text(SX + 3, y, name, A, BL_NONE);
    v_fill(SX + 15, y, 14, 1, ' ', A);
    v_text(SX + 15, y, val, 0x1F, BL_NONE);
}

static void refresh(void)
{
    char b[48], n[16], m[16];
    int load = cpu_load(0);
    for (int i = 0; i < GW; i++) {
        int v = cpu_load(GW - 1 - i), half = (v * GH * 2 + 99) / 100;
        u8 c = v < 50 ? 0x1A : v < 80 ? 0x1E : 0x1C;
        for (int r = 0; r < GH; r++) {
            int lvl = half - r * 2;
            u8 ch = lvl >= 2 ? '█' : lvl == 1 ? '▄' : r ? ' ' : '_';
            v_put(1 + i, 2 + GH - 1 - r, ch, lvl > 0 ? c : 0x18, BL_NONE);
        }
    }
    snprintf(b, sizeof b, " Aktuálně %3d %% ", load);
    v_text(2, GH + 2, b, load < 80 ? 0x1F : 0x4F, load < 80 ? BL_NONE : BL_SWAP);

    u32 up = ticks / 100;
    row(2, "Verze", OS_VER);
    row(3, "Uživatel", auth_user);
    snprintf(b, sizeof b, "%ud %02u:%02u:%02u", up / 86400, up / 3600 % 24, up / 60 % 60, up % 60);
    row(4, "Běží", b);
    row(5, "Čteno", (snprintf(b, sizeof b, "%s KB", fmt_num(disk_rd / 2, n)), b));
    row(6, "Zapsáno", (snprintf(b, sizeof b, "%s KB", fmt_num(disk_wr / 2, n)), b));
    row(7, "Klávesy", fmt_num(kbd_count, n));
    row(8, "Přihlášení", auth_enabled() ? "zapnuto" : "vypnuto");
    row(9, "Síť", !net_present() ? "bez karty" : net.ip ? net_ipstr(net.ip, b) : "nepoužita");
    if (GH > 7) row(10, "HTTP server", web_running() ? "běží" : "vypnutý");

    u32 mt = mem_total_kb(), mu = mem_used_kb(), dt = 0, du;
    VolInfo vi;
    if (fs_volume(0, &vi)) dt = vi.total;
    du = dt - fs_free_kb("\\");
    bar(10, CY + 1, SCR_W - 50, mu, mt);
    snprintf(b, sizeof b, "%s / %s KB", fmt_num(mu, n), fmt_num(mt, m));
    v_text(SCR_W - 28, CY + 1, b, 0x1F, BL_NONE);
    bar(10, CY + 2, SCR_W - 50, du, dt);
    snprintf(b, sizeof b, "%s / %s KB", fmt_num(du, n), fmt_num(dt, m));
    v_text(SCR_W - 28, CY + 2, b, 0x1F, BL_NONE);
}

void sysmon_run(void)
{
    static Screen saved;
    char b[200];
    ui_full(&saved);
    v_cursor_show(false);
    v_fill(0, 1, SCR_W, SCR_H - 2, ' ', A);
    ui_title("Monitor systému", " \x07 ŽIVĚ ");
    session_push('M');
    session_now();                                  /* dal uz se tu na klavesu jen ceka */
    session_next();
    ui_footer("Esc Zpět", "MONITOR", 0x2F);
    snprintf(b, sizeof b, "Procesor - posledních %d s", GW);
    ui_frame(0, 1, SX, GH + 3, A, b, 0x1E, false);
    ui_frame(SX, 1, 30, GH + 3, A, "Systém", 0x1E, false);
    ui_frame(0, CY, SCR_W, 4, A, "Kapacita", 0x1E, false);
    v_text(2, CY + 1, "Paměť", A, BL_NONE);
    v_text(2, CY + 2, "Disk C:", A, BL_NONE);
    ui_frame(0, EY, SCR_W, EV + 2, A, "Poslední události", 0x1E, false);
    const char *p = log_tail(EV);
    for (int r = 0; r < EV && *p; r++) {
        u8 c = 0x10 | log_color(p);
        int n = 0;
        for (; *p && *p != '\n'; p++) if (*p != '\r' && n < (int)sizeof b - 1) b[n++] = *p;
        b[n] = 0;
        if (*p) p++;
        ui_scroll(SC_LINES + r, 2, EY + 1 + r, SCR_W - 4, b, c);        /* dlouhy zaznam roluje */
    }
    do refresh(); while (!ui_sleep(50));
    getkey();
    session_pop();
    ui_full_end(&saved);
}

void about_run(void)
{
    static const char *const text[] = {
        OS_NAME, "verze " OS_VER, "", "operační systém ve stylu MS-DOS", "", "",
        "\x04  JÁDRO  \x04", "", "32bitový chráněný režim x86", "vlastní zavaděč z BIOSu i UEFI", "disky IDE, SATA, NVMe, VirtIO a SCSI", "", "",
        "\x04  SÍŤ  \x04", "", "vlastní TCP/IP, DHCP a DNS", "HTTP a HTTPS (TLS 1.2)", "HTTP server: SERVE", "šifrování: knihovna BearSSL", "", "",
        "\x04  DATA  \x04", "", "souborový systém FAT16", "čitelný ve Windows i Linuxu", "bezpečné pořadí zápisu na disk", "", "",
        "\x04  SPRÁVA  \x04", "", "monitor systému: SYSMON", "protokol událostí: LOG", "uživatelské účty: USER", "zámek stanice: LOCK", "", "",
        "\x04  APLIKACE  \x04", "", "příkazový řádek a dávky", "skripty KalashScript: RUN", "textový editor", "Kalash Commander", "", "", "", "",
    };
    const int W = 52, H = SCR_H > 30 ? 24 : 16, X = (SCR_W - W) / 2, Y = (SCR_H - H) / 2, IN = H - 4;
    int n = sizeof text / sizeof *text;
    ui_push();
    v_cursor_show(false);
    ui_window(X, Y, W, H, 0x1F, "O systému", false);
    v_text(X + 13, Y + H - 2, "libovolná klávesa = zpět", 0x19, BL_HIDE);
    for (int top = -IN;; top = top + 1 >= n ? -IN : top + 1) {
        for (int r = 0; r < IN; r++) {
            int i = top + r;
            const char *s = i >= 0 && i < n ? text[i] : "";
            u8 c = s[0] == 0x04 ? 0x1E : i < 2 ? 0x1F : r == 0 || r == IN - 1 ? 0x19 : 0x1B;    /* okraje ztlumit */
            v_fill(X + 1, Y + 1 + r, W - 2, 1, ' ', c);
            v_text(X + (W - (int)strlen(s)) / 2, Y + 1 + r, s, c, BL_NONE);
        }
        if (ui_sleep(22)) break;
    }
    getkey();
    ui_pop();
}
