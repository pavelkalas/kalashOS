/* Kalash Commander - dvoupanelovy spravce souboru */
#include "kernel.h"

#define MAXF 1024
#define LIST (SCR_H - 8)                            /* viditelnych polozek */
#define P_ATTR 0x1B

typedef struct { char dir[PATHMAX]; Ent f[MAXF]; int n, sel, top; } Panel;
static Panel pan[2];
static int act;

static void load(Panel *p, const char *focus)
{
    int n;
    while ((n = fs_list(p->dir, NULL, p->f, MAXF)) < 0 && p->dir[1]) strlcpy(p->dir, "\\", 2);
    if (n < 0) { ui_msg("Chyba disku", fs_error(n), true); n = 0; }
    p->n = 0;
    for (int i = 0; i < n; i++) if (strcmp(p->f[i].name, ".")) p->f[p->n++] = p->f[i];
    if (focus) for (int i = 0; i < p->n; i++) if (!strcmp(p->f[i].name, focus)) p->sel = i;
    if (p->sel >= p->n) p->sel = p->n ? p->n - 1 : 0;
}

static const char *kind(const Ent *e)
{
    static const char *const t[][2] = { { ".KS", "Skript KalashScript" }, { ".BAT", "Dávkový soubor" }, { ".TXT", "Textový soubor" },
                                        { ".LOG", "Protokol" }, { ".CFG", "Nastavení" }, { ".BAK", "Záloha" } };
    if (is_dots(e)) return "O úroveň výš";
    if (e->attr & A_DIR) return "Adresář";
    const char *x = strchr(e->name, '.');
    for (int i = 0; x && i < 6; i++) if (!strcmp(x, t[i][0])) return t[i][1];
    return "Soubor";
}

static void draw(int i)
{
    Panel *p = &pan[i];
    int pw = SCR_W / 2, x = i * pw, ph = LIST + 5, kw = pw - 41;    /* kw = sirka sloupce Druh */
    char b[MAX_W], k_col[MAX_W] = "", num[16], t[PATHMAX + 2];
    if (p->sel < p->top) p->top = p->sel;
    if (p->sel >= p->top + LIST) p->top = p->sel - LIST + 1;
    v_fill(x, 1, pw, ph, ' ', P_ATTR);
    snprintf(t, sizeof t, "C:%s", p->dir);
    u8 ta = i == act ? 0x30 : P_ATTR;
    bool fits = (int)strlen(t) <= pw - 6;
    ui_frame(x, 1, pw, ph, P_ATTR, fits ? t : NULL, ta, true);
    ui_scroll(SC_LEFT + i, fits ? 0 : x + 3, fits ? -1 : 1, pw - 6, t, ta);     /* dlouha cesta roluje */
    if (kw > 8) snprintf(k_col, sizeof k_col, "│ %-*s", kw - 1, "Druh");
    snprintf(b, sizeof b, "   Název    %s│ Velikost│  Datum │ Čas  ", k_col);
    v_text(x + 1, 2, b, 0x1E, BL_NONE);
    for (int r = 0; r < LIST; r++) {
        int k = p->top + r;
        u8 a = P_ATTR;
        Ent *e = k < p->n ? &p->f[k] : NULL;
        if (kw > 8) snprintf(k_col, sizeof k_col, "│ %-*s", kw - 1, e ? kind(e) : "");
        if (e) {
            bool dir = e->attr & A_DIR;
            a = k == p->sel && i == act ? 0x30 : dir ? 0x1F : e->attr & A_RO ? 0x1D : is_runnable(e->name) ? 0x1A : P_ATTR;
            snprintf(b, sizeof b, "%-12s%s│%9s│%02d.%02d.%02d│%02d:%02d ", e->name, k_col,
                     dir ? is_dots(e) ? "\x11NAHORU\x10" : "\x10" "ADRES.\x11"
                         : e->size > 9999999 ? "velký" : fmt_num(e->size, num),
                     e->date & 31, e->date >> 5 & 15, ((e->date >> 9) + 80) % 100, e->time >> 11, e->time >> 5 & 63);
        } else snprintf(b, sizeof b, "            %s│         │        │      ", k_col);
        v_text(x + 1, 3 + r, b, a, BL_NONE);
        if (e && k == p->sel && i == act) v_put(x, 3 + r, 0x10, 0x1E, BL_HIDE);     /* blikajici ukazatel */
    }
    for (int j = 1; j < pw - 1; j++) v_put(x + j, 3 + LIST, '─', P_ATTR, BL_NONE);
    u32 total = 0;
    int nf = 0;
    for (int k = 0; k < p->n; k++) if (!(p->f[k].attr & A_DIR)) { nf++; total += p->f[k].size; }
    snprintf(b, sizeof b, "Souborů: %d, %s bajtů", nf, fmt_num(total, num));
    v_text(x + 2, 4 + LIST, b, 0x1E, BL_NONE);
}

/* podrobnosti o vybrane polozce; dlouhy text roluje */
static void draw_info(void)
{
    char b[320], path[PATHMAX], num[16];
    Panel *p = &pan[act];
    if (!p->n) { ui_scroll(SC_INFO, 0, SCR_H - 2, SCR_W, "", 0x0F); return; }
    Ent *e = &p->f[p->sel];
    if (is_dots(e)) strlcpy(b, " Enter = o úroveň výš  \x04  Tab = druhý panel  \x04  F7 = nový adresář  \x04  F9 = nový soubor  \x04  písmeno = skok na název  \x04  F1 = nápověda", sizeof b);
    else {
        path_join(path, p->dir, e->name);
        int n = snprintf(b, sizeof b, " C:%s  \x04  %s", path, kind(e));
        if (!(e->attr & A_DIR)) n += snprintf(b + n, sizeof b - n, ", %s bajtů", fmt_num(e->size, num));
        n += snprintf(b + n, sizeof b - n, "  \x04  změněno %d. %d. %d v %02d:%02d%s%s", e->date & 31, e->date >> 5 & 15,
                      1980 + (e->date >> 9), e->time >> 11, e->time >> 5 & 63,
                      e->attr & A_RO ? "  \x04  jen pro čtení" : "", e->attr & A_HID ? "  \x04  skrytý" : "");
        snprintf(b + n, sizeof b - n, "  \x04  Enter = %s  \x04  F5 = kopírovat  \x04  F6 = přesunout  \x04  F8 = smazat",
                 e->attr & A_DIR ? "otevřít" : is_runnable(e->name) ? "spustit, F4 = upravit" : "upravit, F3 = číst");
    }
    ui_scroll(SC_INFO, 0, SCR_H - 2, SCR_W, b, 0x0F);
}

static void draw_all(void)
{
    char b[48], num[16];
    snprintf(b, sizeof b, "Kalash Commander, volno %s B", fmt_num(fs_free(), num));
    ui_title(b, NULL);
    draw(0);
    draw(1);
    draw_info();
    ui_footer("F1 Pomoc|F3 Číst|F4 Edit|F5 Kopie|F6 Přesun|F7 Adr|F8 Smaž|F9 Nový|F10 Konec", NULL, 0);
}

static void report(int e, const char *what) { if (e) ui_msg(what, fs_error(e), true); }

static void reload(const char *focus) { load(&pan[act], focus); load(&pan[!act], NULL); }

static void enter_dir(Panel *p, const Ent *e)
{
    char old[13] = "";
    if (!is_dots(e)) {
        char t[PATHMAX];
        path_join(t, p->dir, e->name);
        strlcpy(p->dir, t, PATHMAX);
    } else {
        int n = strlen(p->dir);
        while (n && p->dir[n - 1] != '\\') n--;
        strlcpy(old, p->dir + n, sizeof old);
        p->dir[n > 1 ? n - 1 : 1] = 0;
    }
    p->sel = p->top = 0;
    load(p, old);
}

static void transfer(Panel *p, Ent *e, bool move)
{
    char src[PATHMAX], dst[PATHMAX], label[48];
    Ent d;
    path_join(src, p->dir, e->name);
    path_join(dst, pan[!act].dir, e->name);
    snprintf(label, sizeof label, "%s %s do:", move ? "Přesunout / přejmenovat" : "Kopírovat", e->name);
    if (!ui_input(move ? "Přesun" : "Kopírování", label, dst, 110)) return;
    /* samotny nazev = v aktualnim panelu; existujici adresar = dovnitr */
    if (!strchr(dst, '\\') && !strchr(dst, '/')) {
        char t[PATHMAX];
        path_join(t, p->dir, dst);
        strlcpy(dst, t, sizeof dst);
    }
    char abs[PATHMAX];
    int r = fs_abspath(dst, abs);
    if (!r && fs_stat(abs, &d) == E_OK && (d.attr & A_DIR) && strcmp(abs, src)) {
        path_join(dst, abs, e->name);
        r = fs_abspath(dst, abs);
    }
    if (!r && !strcmp(abs, src)) r = E_SAME;
    if (!r && fs_stat(abs, &d) == E_OK && !(d.attr & A_DIR) && !(e->attr & A_DIR)) {
        if (ui_ask("Pozor", "Cílový soubor existuje. Přepsat?", "Ano|Ne", true) != 0) return;
        if (move) r = fs_delete(abs);
    }
    if (!r) {
        ui_status("PRACUJI", 0x4F);
        r = move ? fs_rename(src, abs) : fs_copytree(src, abs);
        if (!r) log_event("AUDIT", "KC: %s C:%s do C:%s", move ? "přesun" : "kopie", src, abs);
    }
    report(r, move ? "Přesun se nezdařil" : "Kopírování se nezdařilo");
    reload(NULL);
}

void kc_run(void)
{
    static Screen saved;
    char path[PATHMAX], name[PATHMAX];
    static bool active;
    if (active) { ui_msg("Kalash Commander", "Commander už běží.", true); return; }
    active = true;
    v_save(&saved);
    ui_scroll_clear();
    v_cursor_show(false);
    act = 0;
    strlcpy(pan[0].dir, fs_cwd, PATHMAX);
    if (!pan[1].dir[0]) strlcpy(pan[1].dir, "\\", 2);
    pan[0].sel = pan[0].top = 0;
    load(&pan[0], NULL);
    load(&pan[1], NULL);
    for (;;) {
        draw_all();
        Panel *p = &pan[act];
        Ent none = { .name = ".." }, *e = p->n ? &p->f[p->sel] : &none;
        bool real = !is_dots(e), dir = e->attr & A_DIR;
        int k = getkey();
        path_join(path, p->dir, real ? e->name : "");
        switch (k) {
        case KEY_ESC: case KEY_F10: goto out;
        case KEY_TAB: act = !act; break;
        case KEY_UP:   if (p->sel) p->sel--; break;
        case KEY_DOWN: if (p->sel + 1 < p->n) p->sel++; break;
        case KEY_PGUP: p->sel = p->sel > LIST ? p->sel - LIST : 0; break;
        case KEY_PGDN: p->sel += LIST; if (p->sel >= p->n) p->sel = p->n ? p->n - 1 : 0; break;
        case KEY_HOME: p->sel = 0; break;
        case KEY_END:  p->sel = p->n ? p->n - 1 : 0; break;
        case KEY_ENTER:
            if (!p->n) break;
            if (dir) { enter_dir(p, e); break; }
            if (is_runnable(e->name)) shell_run_file(path);
            else edit_run(path, false);
            v_cursor_show(false);
            reload(NULL);
            break;
        case KEY_F1:
            ui_msg("Kalash Commander",
                "\x18\x19 PgUp PgDn    pohyb v seznamu\n"
                "Tab           přepnout panel\n"
                "Enter         otevřít adresář, upravit soubor,\n"
                "              spustit skript .KS nebo .BAT\n"
                "písmeno       skok na název\n"
                "F3 F4         prohlížet / upravit soubor\n"
                "F5 F6         kopírovat / přesunout, přejmenovat\n"
                "F7 F9         nový adresář / nový soubor\n"
                "F8, Del       smazat\n"
                "F12           klávesnice CZ/US", false);
            break;
        case KEY_F3: case KEY_F4:
            if (!real || dir) break;
            edit_run(path, k == KEY_F3);
            reload(NULL);
            break;
        case KEY_F5: case KEY_F6:
            if (real) transfer(p, e, k == KEY_F6);
            break;
        case KEY_F7: case KEY_F9: {
            name[0] = 0;
            if (!ui_input(k == KEY_F7 ? "Nový adresář" : "Nový soubor", "Název:", name, 13)) break;
            if (strchr(name, '\\') || strchr(name, '/')) { report(E_BADNAME, "Chyba"); break; }
            path_join(path, p->dir, name);
            if (k == KEY_F7) report(fs_mkdir(path), "Adresář nelze vytvořit");
            else {
                int r = fs_abspath(path, name);
                if (r) report(r, "Chyba"); else edit_run(path, false);
            }
            strupr(path);
            const char *f = path + strlen(path);
            while (f > path && f[-1] != '\\') f--;
            reload(f);
            break;
        }
        case KEY_F8: case KEY_DEL: {
            char q[80];
            if (!real) break;
            snprintf(q, sizeof q, dir ? "Smazat adresář %s a VŠE v něm?" : "Smazat soubor %s?", e->name);
            if (ui_ask("Smazat", q, "Ano|Ne", true) != 0) break;
            ui_status("MAŽU", 0x4F);
            int r = dir ? fs_deltree(path) : fs_delete(path);
            if (!r) log_event("AUDIT", "KC: smazáno C:%s", path);
            report(r, "Smazání se nezdařilo");
            reload(NULL);
            break;
        }
        default:
            if (k > 32 && k < 256)
                for (int i = 1; i <= p->n; i++) {
                    int j = (p->sel + i) % p->n;
                    if ((u8)p->f[j].name[0] == toup(k)) { p->sel = j; break; }
                }
        }
    }
out:
    active = false;
    ui_scroll_clear();
    v_restore(&saved);
    kbd_break = false;
}
