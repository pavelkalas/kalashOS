/* Prikazovy radek ve stylu COMMAND.COM */
#include "kernel.h"

#define MAXARG 16
#define MAXF 2048
#define CAPMAX (2 * 1024 * 1024)

typedef struct { int argc; char *argv[MAXARG]; const char *raw; char sw[16], pool[LINE + 40]; int used; } Args;
typedef struct { const char *name, *alias, *usage, *desc; void (*fn)(Args *); } Cmd;

static Ent  files[MAXF];
static char capbuf[CAPMAX], iobuf[CAPMAX];
static bool echo_on = true;
static int  batch_depth;
static void exec(char *line);
static bool run_batch(const char *path, Args *a);
static bool run_script(const char *path, Args *a);
extern const Cmd cmds[];

static bool sw(const Args *a, char c) { return strchr(a->sw, c) && c; }
static void fail(int e, const char *what) { kerr("Chyba: %s%s%s\n", fs_error(e), what ? " - " : "", what ? what : ""); }

static bool need(const Args *a, int n)
{
    if (a->argc >= n) return true;
    kerr("Chybí parametr. Nápověda: HELP <příkaz>\n");
    return false;
}

static bool is_wild(const char *s) { return strchr(s, '*') || strchr(s, '?'); }

/* "C:\DIR\*.TXT" -> dir="C:\DIR\" pat="*.TXT" */
static int split(const char *arg, char *dir, char *pat)
{
    int n = strlen(arg);
    while (n && arg[n - 1] != '\\' && arg[n - 1] != '/' && arg[n - 1] != ':') n--;
    if (n >= PATHMAX - 1 || strlen(arg + n) > 30) return E_BADNAME;
    memcpy(dir, arg, n);
    dir[n] = 0;
    strlcpy(pat, arg + n, 32);
    return E_OK;
}

/* rozvine argument na soubory; vysledek ve files[], dir = absolutni adresar */
static int expand(const char *arg, char *dir, bool with_dirs)
{
    char d[PATHMAX], pat[32];
    int e = split(arg, d, pat);
    if (e || (e = fs_abspath(d, dir))) return e;
    int n = fs_list(dir, NULL, files, MAXF), m = 0;
    if (n < 0) return n;
    if (!is_wild(pat)) {                            /* overit nazev a prevest na 8.3 */
        char p[PATHMAX];
        if (!pat[0] || !strcmp(pat, ".") || !strcmp(pat, "..")) return E_ISDIR;
        if ((e = fs_abspath(arg, p))) return e;
        const char *s = p + strlen(p);
        while (s[-1] != '\\') s--;
        strlcpy(pat, s, sizeof pat);
        with_dirs = true;
    }
    for (int i = 0; i < n; i++)
        if (!is_dots(&files[i]) && (with_dirs || !(files[i].attr & A_DIR)) && wild_match(pat, files[i].name))
            files[m++] = files[i];
    return m ? m : E_NOTFOUND;
}

/* dotaz v terminalu; vraci stisknutou volbu (velke pismeno), Esc/Ctrl+C = 'N' */
static char ask(const char *q, const char *opts)
{
    kerr("%s ", q);
    v_put(term_left + term_x, term_y, '?', (term_base & 0xF0) | 0x0E, BL_HIDE);
    v_cursor_show(false);
    int k;
    do {
        k = toup(getkey() & 0xFF);
        if (k == KEY_ESC || k == CTRL('C')) k = 'N';
        if (k == 'Y') k = 'A';
    } while (!strchr(opts, k) || !k);
    v_cursor_show(true);
    kerr("%c\n", k);
    return k;
}

/* ---- prikazy ---- */
static void c_dir(Args *a)
{
    char abs[PATHMAX], d[PATHMAX], pat[32] = "", num[16], num2[16];
    const char *arg = a->argc > 1 ? a->argv[1] : ".";
    Ent e;
    int r = fs_abspath(arg, abs);
    if (is_wild(arg) || (!r && fs_stat(abs, &e) == E_OK && !(e.attr & A_DIR))) {
        r = split(arg, d, pat);
        if (!r) r = fs_abspath(d, abs);
        strupr(pat);
    }
    if (r) { fail(r, arg); return; }
    int n = fs_list(abs, pat[0] ? pat : NULL, files, MAXF);
    if (n < 0) { fail(n, arg); return; }
    if (sw(a, 'P')) term_paging(true);
    VolInfo v = { 0 };
    fs_volume(fs_drive(abs), &v);
    if (!sw(a, 'B')) kprintf(" Svazek v jednotce %c je %s\n Výpis adresáře %pP\n\n", v.letter, v.label[0] ? v.label : "bez jmenovky", abs);
    int nf = 0, nd = 0, col = 0;
    u32 total = 0;
    for (int i = 0; i < n && !kbd_break; i++) {
        Ent *f = &files[i];
        bool dir = f->attr & A_DIR;
        if (sw(a, 'B')) { if (!is_dots(f)) kprintf("%s\n", f->name); continue; }
        if (dir) nd++; else { nf++; total += f->size; }
        term_color((term_base & 0xF0) | (dir ? 0x0E : f->attr & A_RO ? 0x0D : term_base & 15));
        if (sw(a, 'W')) {
            char b[16];
            snprintf(b, sizeof b, dir ? "[%s]" : "%s", f->name);
            kprintf("%-15s", b);
            if (++col % (term_cols / 16) == 0) kprintf("\n");
        } else {
            char base[13];
            const char *ext = is_dots(f) ? NULL : strchr(f->name, '.');
            strlcpy(base, f->name, ext ? (size_t)(ext - f->name + 1) : sizeof base);
            kprintf("%-8s %-3s  %14s   %02d.%02d.%d  %02d:%02d\n", base, ext ? ext + 1 : "",
                    dir ? "<DIR>         " : fmt_num(f->size, num), f->date & 31, f->date >> 5 & 15,
                    1980 + (f->date >> 9), f->time >> 11, f->time >> 5 & 63);
        }
    }
    term_color(term_base);
    if (col % (term_cols / 16)) kprintf("\n");
    if (sw(a, 'B')) return;
    if (!n) kerr("Soubor nenalezen\n");
    const char *unit = fs_size(fs_free_kb(abs), num2);
    kprintf("%9d soubor(ů) %15s bajtů\n%9d adresář(ů) %14s %s volných\n", nf, fmt_num(total, num), nd, num2, unit);
}

static void c_cd(Args *a)
{
    char abs[PATHMAX];
    Ent e;
    if (a->argc < 2) { kprintf("%pP\n", fs_cwd); return; }
    int r = fs_abspath(a->argv[1], abs);
    if (!r) r = fs_stat(abs, &e);
    if (!r && !(e.attr & A_DIR)) r = E_NOTDIR;
    if (r) { fail(r == E_NOTFOUND ? E_NOPATH : r, a->argv[1]); return; }
    strlcpy(fs_cwd, abs, sizeof fs_cwd);
}

static void c_md(Args *a)
{
    if (!need(a, 2)) return;
    for (int i = 1; i < a->argc; i++) { int r = fs_mkdir(a->argv[i]); if (r) fail(r, a->argv[i]); }
}

static void deltree(const char *path)
{
    char q[LINE + 60];
    Ent e;
    int r = fs_stat(path, &e);
    if (r) { fail(r, path); return; }
    snprintf(q, sizeof q, "Smazat %s a celý jeho obsah (A/N)", path);
    if (ask(q, "AN") == 'A' && (r = fs_deltree(path))) fail(r, path);
}

static void c_rd(Args *a)
{
    if (!need(a, 2)) return;
    for (int i = 1; i < a->argc; i++) {
        if (sw(a, 'S')) { deltree(a->argv[i]); continue; }
        int r = fs_rmdir(a->argv[i]);
        if (r) fail(r, a->argv[i]);
    }
}

static void c_deltree(Args *a)
{
    if (need(a, 2)) for (int i = 1; i < a->argc; i++) deltree(a->argv[i]);
}

static int load(const char *path, char *buf, int max)
{
    Ent e;
    int r = fs_stat(path, &e);
    if (r) return r;
    if (e.attr & A_DIR) return E_ISDIR;
    if (e.size > (u32)max) return E_TOOBIG;
    return fs_read(&e, 0, buf, e.size);
}

static void c_type(Args *a)
{
    if (!need(a, 2)) return;
    for (int i = 1; i < a->argc; i++) {
        int n = load(a->argv[i], iobuf, CAPMAX);
        if (n < 0) { fail(n, a->argv[i]); continue; }
        for (int j = 0; j < n && !kbd_break; j++) term_putc(iobuf[j]);
        if (n && iobuf[n - 1] != '\n') term_putc('\n');
    }
}

static void c_more(Args *a) { term_paging(true); c_type(a); }

static void c_edit(Args *a) { edit_run(a->argc > 1 ? a->argv[1] : NULL, sw(a, 'R')); }
static void c_kc(Args *a) { (void)a; kc_run(); }

static void c_del(Args *a)
{
    char dir[PATHMAX], p[PATHMAX];
    Ent e;
    if (!need(a, 2)) return;
    for (int i = 1; i < a->argc; i++) {
        char arg[LINE + 8];
        strlcpy(arg, a->argv[i], sizeof arg);
        if (!is_wild(arg) && fs_stat(arg, &e) == E_OK && (e.attr & A_DIR)) {
            fail(E_ISDIR, arg);
            continue;
        }
        int n = expand(arg, dir, false);
        if (n < 0) { fail(n, arg); continue; }
        if (is_wild(arg) && !sw(a, 'Y')) {
            char q[LINE + 40];
            snprintf(q, sizeof q, "Smazat %s - celkem %d soubor(ů) (A/N)", arg, n);
            if (ask(q, "AN") != 'A') continue;
        }
        for (int j = 0; j < n && !kbd_break; j++) {
            path_join(p, dir, files[j].name);
            int r = fs_delete(p);
            if (r) fail(r, files[j].name);
        }
    }
}

/* maska cile: "*.BAK" + "DOPIS.TXT" -> "DOPIS.BAK" */
static void apply_mask(const char *mask, const char *name, char *out)
{
    const char *me = strchr(mask, '.'), *ne = strchr(name, '.');
    int n = 0;
    for (int part = 0; part < 2; part++) {
        const char *m = part ? me ? me + 1 : "" : mask, *s = part ? ne ? ne + 1 : "" : name;
        if (part) { if (!me) break; out[n++] = '.'; }
        for (; *m && *m != '.' && n < 24; m++) {
            if (*m == '*') { while (*s && *s != '.' && n < 24) out[n++] = *s++; break; }
            if (*m != '?') out[n++] = *m; else if (*s && *s != '.') out[n++] = *s;
            if (*s && *s != '.') s++;
        }
    }
    if (n && out[n - 1] == '.') n--;
    out[n] = 0;
}

static void transfer(Args *a, bool move)
{
    char dir[PATHMAX], ddir[PATHMAX], tmp[PATHMAX], mask[32], src[PATHMAX], dst[PATHMAX];
    const char *to = a->argc > 2 ? a->argv[2] : ".";
    Ent e;
    int done = 0;
    bool all = sw(a, 'Y');
    if (!need(a, move ? 3 : 2)) return;
    int r = 0, n = expand(a->argv[1], dir, false);
    if (n < 0) { fail(n, a->argv[1]); return; }

    if (!is_wild(to) && fs_stat(to, &e) == E_OK && (e.attr & A_DIR)) {
        r = fs_abspath(to, ddir);
        strlcpy(mask, "*.*", sizeof mask);
    } else {
        r = split(to, tmp, mask);
        if (!r) r = fs_abspath(tmp, ddir);
        if (!r && !mask[0]) r = E_NOPATH;
        if (!r && n > 1 && !is_wild(mask)) r = E_NOTDIR;
    }
    if (r) { fail(r, to); return; }

    for (int i = 0; i < n && !kbd_break; i++) {
        char nm[32], abs[PATHMAX];
        path_join(src, dir, files[i].name);
        apply_mask(mask, files[i].name, nm);
        path_join(dst, ddir, nm);
        r = fs_abspath(dst, abs);
        if (!r && !strcmp(abs, src)) r = E_SAME;
        if (!r && (files[i].attr & A_DIR) && !move) {
            kerr("%s je adresář - použijte XCOPY\n", files[i].name);
            continue;
        }
        if (!r && fs_stat(abs, &e) == E_OK && !(e.attr & A_DIR) && !(files[i].attr & A_DIR)) {
            if (!all) {
                char q[PATHMAX + 40];
                snprintf(q, sizeof q, "Přepsat %s (Ano/Ne/Vše)", abs);
                char c = ask(q, "ANV");
                if (c == 'N') continue;
                if (c == 'V') all = true;
            }
            if (move) r = fs_delete(abs);
        }
        if (!r) r = move ? fs_rename(src, abs) : fs_copy(src, abs);
        if (r) { fail(r, files[i].name); continue; }
        if (n > 1) kprintf("%s\n", files[i].name);
        done++;
    }
    kprintf("%9d soubor(ů) %s\n", done, move ? "přesunuto" : "zkopírováno");
}

static void copy_con(const char *to)
{
    char line[LINE];
    int n = 0;
    kprintf("Pište text. Ctrl+Z nebo F6 = uložit, Ctrl+C = zrušit.\n");
    for (;;) {
        int r = readline(line, LINE);
        if (r == 0) { kprintf("Zrušeno\n"); return; }
        int len = strlen(line);
        if (n + len + 2 > CAPMAX) break;
        memcpy(iobuf + n, line, len);
        n += len;
        if (r == 2) break;
        iobuf[n++] = '\r';
        iobuf[n++] = '\n';
    }
    int r = fs_write(to, iobuf, n);
    if (r) fail(r, to); else kprintf("%9d soubor(ů) zkopírováno\n", 1);
}

static void c_copy(Args *a)
{
    if (a->argc == 3 && !stricmp(a->argv[1], "CON")) copy_con(a->argv[2]);
    else transfer(a, false);
}
static void c_move(Args *a) { transfer(a, true); }

static void c_xcopy(Args *a)
{
    Ent e;
    char dst[PATHMAX], abs[PATHMAX];
    if (!need(a, 3)) return;
    int r = fs_abspath(a->argv[1], abs);
    if (!r) r = fs_abspath(a->argv[2], dst);
    if (!r && !fs_is_root(abs) && fs_stat(dst, &e) == E_OK && (e.attr & A_DIR)) {     /* do existujiciho adresare */
        const char *s = abs + strlen(abs);
        while (s[-1] != '\\') s--;
        char t[PATHMAX];
        path_join(t, dst, s);
        strlcpy(dst, t, sizeof dst);
    }
    if (!r) r = fs_copytree(abs, dst);
    if (r) fail(r, a->argv[1]); else kprintf("Zkopírováno do %pP\n", dst);
}

static void c_ren(Args *a)
{
    char dir[PATHMAX], src[PATHMAX], dst[PATHMAX], nm[32];
    if (!need(a, 3)) return;
    if (strchr(a->argv[2], '\\') || strchr(a->argv[2], '/') || strlen(a->argv[2]) > 30) {
        fail(E_BADNAME, a->argv[2]);
        return;
    }
    int n = expand(a->argv[1], dir, false);
    if (n < 0) { fail(n, a->argv[1]); return; }
    for (int i = 0; i < n; i++) {
        path_join(src, dir, files[i].name);
        apply_mask(a->argv[2], files[i].name, nm);
        path_join(dst, dir, nm);
        int r = fs_rename(src, dst);
        if (r) fail(r, files[i].name);
    }
}

static void c_touch(Args *a)
{
    Ent e;
    if (!need(a, 2)) return;
    for (int i = 1; i < a->argc; i++) {
        int r = fs_stat(a->argv[i], &e);
        r = r == E_OK ? E_EXISTS : r == E_NOTFOUND ? fs_write(a->argv[i], "", 0) : r;
        if (r) fail(r, a->argv[i]);
    }
}

static void c_attrib(Args *a)
{
    u8 set = 0, clr = 0;
    char dir[PATHMAX], p[PATHMAX];
    const char *arg = "*.*";
    for (int i = 1; i < a->argc; i++) {
        const char *s = a->argv[i];
        if ((s[0] == '+' || s[0] == '-') && s[1] && !s[2]) {
            u8 bit = 0;
            switch (toup(s[1])) { case 'R': bit = A_RO; break; case 'H': bit = A_HID; break;
                                  case 'S': bit = A_SYS; break; case 'A': bit = A_ARC; break; }
            if (!bit) { kerr("Neznámý atribut %s\n", s); return; }
            if (s[0] == '+') set |= bit; else clr |= bit;
        } else arg = s;
    }
    int n = expand(arg, dir, false);
    if (n < 0) { fail(n, arg); return; }
    for (int i = 0; i < n && !kbd_break; i++) {
        u8 t = files[i].attr;
        path_join(p, dir, files[i].name);
        if (set | clr) { int r = fs_setattr(p, set, clr); if (r) fail(r, p); }
        else kprintf("  %c%c%c%c   %pP\n", t & A_ARC ? 'A' : ' ', t & A_SYS ? 'S' : ' ', t & A_HID ? 'H' : ' ',
                     t & A_RO ? 'R' : ' ', p);
    }
}

static void tree(const char *path, char *prefix, int plen, bool show_files)
{
    Dir d;
    Ent e, nx;
    bool have = false;
    if (fs_opendir(path, &d)) return;
    for (;;) {
        bool got;
        while ((got = fs_next(&d, &nx)) && (is_dots(&nx) || (!show_files && !(nx.attr & A_DIR)))) { }
        if (have) {
            bool dir = e.attr & A_DIR;
            kprintf("%s%s", prefix, got ? "├───" : "└───");
            term_color((term_base & 0xF0) | (dir ? 0x0E : term_base & 15));
            kprintf("%s\n", e.name);
            term_color(term_base);
            if (dir && plen + 4 < 72 && !kbd_break) {
                char sub[PATHMAX];
                path_join(sub, path, e.name);
                strlcpy(prefix + plen, got ? "│   " : "    ", 5);
                tree(sub, prefix, plen + 4, show_files);
                prefix[plen] = 0;
            }
        }
        if (!got || kbd_break) return;
        e = nx;
        have = true;
    }
}

static void c_tree(Args *a)
{
    char abs[PATHMAX], prefix[MAX_W] = "";
    Dir d;
    int r = fs_abspath(a->argc > 1 ? a->argv[1] : ".", abs);
    if (!r) r = fs_opendir(abs, &d);
    if (r) { fail(r, a->argc > 1 ? a->argv[1] : NULL); return; }
    kprintf("%pP\n", abs);
    tree(abs, prefix, 0, sw(a, 'F'));
}

static void c_find(Args *a)
{
    char dir[PATHMAX], p[PATHMAX];
    if (!need(a, 3)) return;
    int n = expand(a->argv[2], dir, false), len = strlen(a->argv[1]);
    if (n < 0) { fail(n, a->argv[2]); return; }
    for (int i = 0; i < n && !kbd_break; i++) {
        path_join(p, dir, files[i].name);
        int size = load(p, iobuf, CAPMAX), ln = 1;
        if (size < 0) { fail(size, p); continue; }
        kprintf("---------- %pP\n", p);
        for (int s = 0; s < size && !kbd_break; ln++) {
            int e = s;
            bool hit = false;
            while (e < size && iobuf[e] != '\n') e++;
            for (int j = s; j + len <= e && !hit; j++) {
                int k = 0;
                while (k < len && (sw(a, 'C') ? iobuf[j + k] == a->argv[1][k]
                                              : toup(iobuf[j + k]) == toup(a->argv[1][k]))) k++;
                hit = k == len;
            }
            if (hit) {
                kprintf("[%d] ", ln);
                for (int j = s; j < e; j++) term_putc(iobuf[j]);
                term_putc('\n');
            }
            s = e + 1;
        }
    }
}

static void c_echo(Args *a)
{
    const char *s = a->raw;
    while (*s == ' ') s++;
    if (!stricmp(s, "OFF")) echo_on = false;
    else if (!stricmp(s, "ON")) echo_on = true;
    else if (!*s) kprintf("ECHO je %s\n", echo_on ? "zapnuto" : "vypnuto");
    else {
        if (*a->raw == '.') s = a->raw + 1;         /* ECHO. = prazdny radek */
        term_puts(s);
        term_putc('\n');
    }
}

static void c_cls(Args *a) { (void)a; term_clear(); }
static void c_rem(Args *a) { (void)a; }

static void c_pause(Args *a)
{
    (void)a;
    int x = v_text(term_left + term_x, term_y, "Pokračujte stiskem libovolné klávesy", term_base, BL_NONE);
    v_text(x + 1, term_y, "...", (term_base & 0xF0) | 0x0E, BL_HIDE);
    int k = getkey();
    if (k == CTRL('C')) kbd_break = true;
    kprintf("Pokračujte stiskem libovolné klávesy ...\n");
}

static void c_color(Args *a)
{
    const char *hex = "0123456789ABCDEF";
    if (a->argc < 2) { term_base = 0x07; term_clear(); return; }
    const char *s = a->argv[1], *h = strlen(s) == 2 ? strchr(hex, toup(s[0])) : NULL,
               *l = h ? strchr(hex, toup(s[1])) : NULL;
    if (!l || h - hex == l - hex) {
        kerr("Zadejte 2 různé hex číslice: pozadí a text, např. COLOR 1F\n");
        return;
    }
    term_base = (h - hex) << 4 | (l - hex);
    term_clear();
}

static void c_date(Args *a)
{
    static const char *days[] = { "neděle", "pondělí", "úterý", "středa", "čtvrtek", "pátek", "sobota" };
    static const u8 mdays[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    DateTime t;
    rtc_read(&t);
    if (a->argc > 1) {
        const char *s = a->argv[1];
        int d = parse_int(&s), m = *s == '.' ? s++, parse_int(&s) : -1, y = *s == '.' ? s++, parse_int(&s) : -1;
        bool ok = !*s && y >= 2000 && y <= 2099 && m >= 1 && m <= 12 && d >= 1;
        if (!ok || d > mdays[m - 1] + (m == 2 && y % 4 == 0)) {
            kerr("Neplatné datum. Zadejte DD.MM.RRRR (2000-2099)\n");
            return;
        }
        t.day = d; t.mon = m; t.year = y;
        rtc_write(&t);
    }
    int m = t.mon, y = t.year;
    if (m < 3) { m += 12; y--; }
    int w = (t.day + (13 * (m + 1)) / 5 + y + y / 4 - y / 100 + y / 400 + 6) % 7;
    kprintf("Aktuální datum: %s %02d.%02d.%d\n", days[w], t.day, t.mon, t.year);
}

static void c_time(Args *a)
{
    DateTime t;
    rtc_read(&t);
    if (a->argc > 1) {
        const char *s = a->argv[1];
        int h = parse_int(&s), m = *s == ':' ? s++, parse_int(&s) : -1, c = *s == ':' ? s++, parse_int(&s) : 0;
        if (*s || h < 0 || h > 23 || m < 0 || m > 59 || c < 0 || c > 59) {
            kerr("Neplatný čas. Zadejte HH:MM nebo HH:MM:SS\n");
            return;
        }
        t.hour = h; t.min = m; t.sec = c;
        rtc_write(&t);
    }
    kprintf("Aktuální čas: %02d:%02d:%02d\n", t.hour, t.min, t.sec);
}

static void c_ver(Args *a) { (void)a; kprintf("\n%s, verze %s\n\n", OS_NAME, OS_VER); }

static void c_vol(Args *a)
{
    char n1[16], n2[16], root[4];
    VolInfo v;
    (void)a;
    for (int i = 0; fs_volume(i, &v) && !kbd_break; i++) {
        if (!v.letter) continue;
        snprintf(root, sizeof root, i ? "\\%c:" : "\\", v.letter);
        const char *u1 = fs_size(v.total, n1), *u2 = fs_size(fs_free_kb(root), n2);
        kprintf("%s Svazek v jednotce %c je %s\n Disk:    %s (%s)\n Systém:  %s\n", i ? "\n" : "", v.letter, v.label[0] ? v.label : "bez jmenovky",
                v.d->model, v.d->bus, v.f32 ? "FAT32" : "FAT16");
        kprintf(" Celkem:  %14s %s\n Volno:   %14s %s\n", n1, u1, n2, u2);
    }
}

static void c_disks(Args *a) { (void)a; install_list(); }
static void c_install(Args *a) { (void)a; install_run(); }

static void c_mem(Args *a)
{
    (void)a;
    char n1[16], n2[16], n3[16];
    u32 total = mem_total_kb(), used = mem_used_kb();
    kprintf(" Celkem paměti:  %10s KB\n Využívá systém: %10s KB\n Volno:          %10s KB\n",
            fmt_num(total, n1), fmt_num(used, n2), fmt_num(total - used, n3));
}

static void c_keyb(Args *a)
{
    if (a->argc > 1) {
        if (!stricmp(a->argv[1], "CZ")) kbd_cz = true;
        else if (!stricmp(a->argv[1], "US")) kbd_cz = false;
        else { kerr("Zadejte KEYB CZ nebo KEYB US\n"); return; }
        if (batch_depth) return;
    }
    kprintf("Klávesnice: %s (přepíná i F12)\n", kbd_cz ? "CZ" : "US");
}

/* ---- sit ---- */
static void net_fail(void) { kerr("Chyba: %s\n", net_error); }

static void c_net(Args *a)
{
    char b[16], n[16];
    if (!net_present()) { net_up(false); net_fail(); return; }
    int r = net_up(sw(a, 'R'));
    kprintf(" Karta:    %s, %02X:%02X:%02X:%02X:%02X:%02X\n Kabel:    %s\n", net_card(), net.mac[0], net.mac[1], net.mac[2],
            net.mac[3], net.mac[4], net.mac[5], net_link() ? "připojen" : "odpojen");
    if (r) { net_fail(); return; }
    kprintf(" Adresa:   %s\n", net_ipstr(net.ip, b));
    kprintf(" Maska:    %s\n", net_ipstr(net.mask, b));
    kprintf(" Brána:    %s\n", net_ipstr(net.gw, b));
    kprintf(" DNS:      %s\n", net_ipstr(net.dns, b));
    kprintf(" Přijato:  %s KB\n", fmt_num(net.rx / 1024, n));
    kprintf(" Odesláno: %s KB\n", fmt_num(net.tx / 1024, n));
}

static void c_nslookup(Args *a)
{
    char b[16];
    u32 ip;
    if (!need(a, 2)) return;
    if (net_resolve(a->argv[1], &ip)) { net_fail(); return; }
    kprintf("%s má adresu %s\n", a->argv[1], net_ipstr(ip, b));
}

static char *ms_text(u32 us, char *b)
{
    if (us < 1000) strlcpy(b, "<1 ms", 16); else snprintf(b, 16, "%u ms", (us + 500) / 1000);
    return b;
}

static void c_ping(Args *a)
{
    char b[16], t[16], t2[16], t3[16];
    u32 ip, us, lo = 0xFFFFFFFF, hi = 0, sum = 0;
    int count = 4, ok = 0, sent = 0, ttl;
    if (!need(a, 2)) return;
    if (a->argc > 2) { const char *s = a->argv[2]; count = parse_int(&s); if (count < 1 || *s) { kerr("Počet musí být kladné číslo\n"); return; } }
    if (net_resolve(a->argv[1], &ip) || net_up(false)) { net_fail(); return; }
    kprintf("\nPříkaz PING na %s [%s] - 32 bajtů dat:\n", a->argv[1], net_ipstr(ip, b));
    while (sent < count && !kbd_break) {
        u32 start = ticks;
        sent++;
        if (net_ping(ip, &us, &ttl)) { if (kbd_break) break; kprintf("%s.\n", net_error); }
        else {
            kprintf("Odpověď od %s: bajty=32 čas=%s TTL=%d\n", b, ms_text(us, t), ttl);
            ok++;
            sum += us;
            if (us < lo) lo = us;
            if (us > hi) hi = us;
        }
        while (sent < count && ticks - start < 100 && !kbd_break) { ui_idle(); cpu_idle(); }
    }
    kprintf("\nOdesláno: %d, přijato: %d, ztraceno: %d\n", sent, ok, sent - ok);
    if (ok) kprintf("Nejkratší: %s, nejdelší: %s, průměr: %s\n", ms_text(lo, t), ms_text(hi, t2), ms_text(sum / ok, t3));
}

/* jmeno 8.3 z posledni casti adresy */
static void name_from_url(const char *url, char *out)
{
    const char *p = strchr(url, ':'), *s;
    int n = 0, e = 0;
    p = p && p[1] == '/' ? p + 3 : url;
    s = strchr(p, '/');
    for (p = s ? s + 1 : ""; *p && *p != '?' && *p != '#'; p++) if (*p == '/') s = p;
    const char *dot = NULL;
    if (s) for (s++; s < p; s++) {
        if (*s == '.') { dot = s; e = 0; continue; }
        if (!isdig(*s) && !(toup(*s) >= 'A' && toup(*s) <= 'Z') && *s != '_' && *s != '-') continue;
        if (!dot) { if (n < 8) out[n++] = toup(*s); }
        else e++;
    }
    if (!n) { strlcpy(out, "INDEX.HTM", 13); return; }
    if (dot && e) {
        out[n++] = '.';
        for (dot++, e = 0; *dot && *dot != '?' && *dot != '#' && e < 3; dot++)
            if (isdig(*dot) || (toup(*dot) >= 'A' && toup(*dot) <= 'Z')) { out[n++] = toup(*dot); e++; }
    }
    out[n] = 0;
}

static int show_sink(HttpReq *q, const u8 *b, int n)
{
    (void)q;
    for (int i = 0; i < n && !kbd_break; i++) term_putc(b[i]);
    return kbd_break ? E_NET : 0;
}

static void c_get(Args *a)
{
    char name[16], num[16];
    Ent e;
    if (!need(a, 2)) return;
    if (sw(a, 'S')) {                               /* jen vypsat */
        HttpReq q = { .url = a->argv[1], .insecure = sw(a, 'K'), .sink = show_sink };
        int r = http_request(&q);
        if (term_x) term_putc('\n');
        if (r < 0) net_fail(); else if (r >= 400) kerr("Server vrátil chybu %d\n", r);
        return;
    }
    name_from_url(a->argv[1], name);
    const char *to = a->argc > 2 ? a->argv[2] : name;
    char path[PATHMAX];
    strlcpy(path, to, sizeof path);
    if (fs_stat(to, &e) == E_OK) {
        if (e.attr & A_DIR) { path_join(path, to, name); if (fs_stat(path, &e)) e.attr = A_DIR; }
        if (!(e.attr & A_DIR) && !sw(a, 'Y')) {
            char q[PATHMAX + 40];
            snprintf(q, sizeof q, "Přepsat %s (A/N)", path);
            if (ask(q, "AN") != 'A') return;
        }
    }
    if (sw(a, 'K')) kerr("Pozor: totožnost serveru se neověřuje.\n");
    u32 t = ticks;
    int r = http_download(a->argv[1], path, sw(a, 'K'), true);
    if (r < 0) { net_fail(); return; }
    t = ticks - t;
    kprintf("Uloženo do %s: %s bajtů", path, fmt_num(r, num));
    if (r > 100000 && t) kprintf(" (%s KB/s)", fmt_num(r / 1024 * 100 / t, num));
    kprintf("\n");
}

static void c_reboot(Args *a) { (void)a; log_event("INFO", "restart systému"); reboot(); }
static void c_exit(Args *a) { (void)a; log_event("INFO", "vypnutí systému"); poweroff(); }
static void c_sysmon(Args *a) { (void)a; sysmon_run(); }
static void c_about(Args *a) { (void)a; about_run(); }

static void c_lock(Args *a)
{
    (void)a;
    if (!auth_enabled()) { kerr("Nejdřív vytvořte účet: USER ADD jméno\n"); return; }
    log_event("INFO", "stanice uzamčena");
    auth_login(true);
}

static void told(const char *err, const char *ok)
{
    if (!err) kprintf("%s\n", ok);
    else kerr("%s\n", *err ? err : "Nic se nezměnilo.");
}

static void c_user(Args *a)
{
    if (a->argc == 1) auth_list();
    else if (a->argc == 3 && !stricmp(a->argv[1], "ADD")) told(auth_add(a->argv[2]), "Účet vytvořen. Při startu se bude vyžadovat přihlášení.");
    else if (a->argc == 3 && !stricmp(a->argv[1], "DEL")) told(auth_del(a->argv[2]), "Účet smazán.");
    else if (a->argc == 3 && !stricmp(a->argv[1], "ADMIN")) told(auth_role(a->argv[2], !sw(a, 'N')), sw(a, 'N') ? "Účet je teď běžný uživatel." : "Účet je teď správce.");
    else kerr("Použití: USER | USER ADD jméno | USER DEL jméno | USER ADMIN jméno [/N]\n");
}

static void c_perm(Args *a)
{
    char abs[PATHMAX];
    Ent e;
    if (a->argc < 2) { perm_list(NULL); return; }
    int r = fs_abspath(a->argv[1], abs);
    if (!r && !sw(a, 'D')) r = fs_stat(abs, &e);
    if (r && r != E_ACCESS) { fail(r, a->argv[1]); return; }
    if (a->argc == 2 && !sw(a, 'D')) { perm_list(abs); return; }
    if (!sw(a, 'D') && a->argc != 4) { kerr("Použití: PERM složka kdo R|RW|NIC   PERM složka [kdo] /D\n"); return; }
    told(perm_set(abs, a->argc > 2 ? a->argv[2] : NULL, sw(a, 'D') ? NULL : a->argv[3]), "Práva uložena.");
}

static void c_domain(Args *a) { domain_cmd(a->argc, a->argv); }
static void c_passwd(Args *a) { told(auth_passwd(a->argc > 1 ? a->argv[1] : auth_user), "Heslo změněno."); }
static void c_settings(Args *a) { (void)a; settings_run(); }
static void c_update(Args *a) { update_run(a->argc > 1 ? a->argv[1] : NULL); }
static void c_dmesg(Args *a) { (void)a; klog_print(); }

static void c_serve(Args *a)
{
    if (sw(a, 'S')) {                               /* /STOP */
        kprintf(web_running() ? "Server zastaven.\n" : "Server neběží.\n");
        web_stop();
        return;
    }
    if (a->argc > 1) {
        const char *p = a->argc > 2 ? a->argv[2] : "";
        int port = a->argc > 2 ? parse_int(&p) : cfg.web_port;
        if (*p) port = 0;
        char secret[PATHMAX];
        strlcpy(secret, cfg.web_pass, sizeof secret);
        if (sw(a, 'U')) {
            char pw[33] = "";
            if (!ui_password("Nahrávání z prohlížeče", "Heslo, které bude prohlížeč chtít:", pw, sizeof pw)) return;
            if ((int)strlen(pw) < cfg.min_pass) { kerr("Heslo musí mít aspoň %d znaků.\n", cfg.min_pass); return; }
            auth_secret(pw, secret);
            memset(pw, 0, sizeof pw);
        }
        const char *e = web_start(a->argv[1], port, !sw(a, 'N'), cfg.web_list, secret);
        if (e) { kerr("%s\n", e); return; }
        kprintf("Server běží na pozadí, zastaví ho SERVE /STOP.\n");
    }
    web_status();
}

static void c_log(Args *a)
{
    if (sw(a, 'C')) {
        int r = log_clear();
        if (r && r != E_NOTFOUND) { fail(r, NULL); return; }
        log_event("AUDIT", "protokol vymazán");
        return;
    }
    for (const char *p = log_tail(sw(a, 'A') ? 100000 : TERM_ROWS - 5); *p && !kbd_break;) {
        term_color((term_base & 0xF0) | log_color(p));
        while (*p && *p != '\n') term_putc(*p++);
        term_putc('\n');
        if (*p) p++;
    }
    term_color(term_base);
}

static void c_call(Args *a)
{
    if (!need(a, 2)) return;
    a->argc--;
    memmove(a->argv, a->argv + 1, a->argc * sizeof a->argv[0]);
    if (!run_batch(a->argv[0], a)) fail(E_NOTFOUND, a->argv[0]);
}

static bool run_script(const char *path, Args *a)
{
    char p[PATHMAX];
    int n = strlen(path);
    if (n > 100) return false;
    strlcpy(p, path, sizeof p);
    if (n < 3 || stricmp(p + n - 3, ".KS")) strlcpy(p + n, ".KS", 4);
    if (batch_depth >= 4) { kerr("Příliš mnoho vnořených skriptů\n"); return true; }
    batch_depth++;
    int r = script_run(p, a->argc, a->argv);
    batch_depth--;
    if (r == E_NOTFOUND || r == E_NOPATH || r == E_BADNAME) return false;
    if (r < 0) fail(r, p);
    return true;
}

static void c_run(Args *a)
{
    if (a->argc > 1) {
        a->argc--;
        memmove(a->argv, a->argv + 1, a->argc * sizeof a->argv[0]);
        if (!run_script(a->argv[0], a)) fail(E_NOTFOUND, a->argv[0]);
        return;
    }
    term_puts("KalashScript - skripty s příponou .KS. V editoru: F9 spustí, F6 otevře návod s příklady.\n\n"
        " x = 5   s = \"text\"   p = [1, 2, 3]   m = {jmeno: \"Eva\", vek: 30}      # poznámka\n"
        " p[0] = 9    m.vek += 1    m[\"klic\"] = 2    vysledek = x > 3 ? \"ano\" : \"ne\"\n"
        " if x > 3 { ... } else if x == 1 { ... } else { ... }\n"
        " while x < 9 { x += 1 }    break  continue\n"
        " for i = 1 to 10 step 2 { ... }     for v in p { ... }\n"
        " func soucet(a, b) { return a + b }\n"
        " try { ... } catch chyba { print(chyba) }\n"
        " Operátory: + - * / %  == != < <= > >=  and or not.  '...' = text bez \\ sekvencí\n\n");
    script_list();
}

static void c_help(Args *a)
{
    if (a->argc > 1) {
        for (const Cmd *c = cmds; c->name; c++)
            if (!stricmp(a->argv[1], c->name) || !stricmp(a->argv[1], c->alias)) {
                kprintf("%s\n\n  %s\n", c->desc, c->usage);
                if (c->alias[0]) kprintf("  Jiný název: %s\n", c->alias);
                return;
            }
        kerr("Neznámý příkaz: %s\n", a->argv[1]);
        return;
    }
    int n = 0;
    while (cmds[n].name) n++;
    int cols = term_cols >= 120 ? 3 : 2;                /* na male obrazovce po strankach */
    if (cols == 2) term_paging(true);
    for (int r = 0, half = (n + cols - 1) / cols; r < half; r++) {
        for (int i = r; i < n; i += half) {
            term_color((term_base & 0xF0) | 0x0E);
            kprintf(" %-9s", cmds[i].name);
            term_color(term_base);
            kprintf(i + half < n ? "%-30s" : "%s", cmds[i].desc);
        }
        kprintf("\n");
    }
    kprintf(" HELP <příkaz> = podrobnosti.  Přesměrování: > >> | MORE.  PgUp = zpět ve výpisu\n");
}

const Cmd cmds[] = {
    { "ABOUT", "", "ABOUT", "O systému", c_about },
    { "ATTRIB", "", "ATTRIB [+R|-R|+H|-H|+S|-S|+A|-A] [soubor]", "Atributy souborů", c_attrib },
    { "CALL", "", "CALL davka[.BAT] [parametry]", "Spustí dávkový soubor", c_call },
    { "CD", "CHDIR", "CD [adresář]    CD ..    CD \\    D: přepne na jinou jednotku", "Změna adresáře", c_cd },
    { "CLS", "", "CLS", "Smaže obrazovku", c_cls },
    { "COLOR", "", "COLOR [PT]   P = pozadí, T = text (0-F), např. COLOR 1F", "Barvy terminálu", c_color },
    { "COPY", "", "COPY zdroj [cíl] [/Y]    COPY CON soubor (psaní z klávesnice)", "Kopíruje soubory", c_copy },
    { "DATE", "", "DATE [DD.MM.RRRR]", "Zobrazí/nastaví datum", c_date },
    { "DEL", "ERASE", "DEL soubor|maska [/Y]", "Smaže soubory", c_del },
    { "DELTREE", "", "DELTREE adresář", "Smaže adresář i s obsahem", c_deltree },
    { "DMESG", "", "DMESG [| MORE]", "Záznam ze startu", c_dmesg },
    { "DISKS", "", "DISKS", "Disky v počítači a co na nich je", c_disks },
    { "DIR", "LS", "DIR [cesta|maska] [/W široký] [/P po stránkách] [/B jen názvy]", "Výpis adresáře", c_dir },
    { "DOMAIN", "", "DOMAIN    DOMAIN JOIN firma.local [účet] [řadič]    DOMAIN TEST účet    DOMAIN ADMINS skupina|-    DOMAIN LEAVE [účet]", "Active Directory", c_domain },
    { "ECHO", "", "ECHO text | ON | OFF    ECHO text > soubor", "Vypíše text", c_echo },
    { "EDIT", "", "EDIT [soubor] [/R jen pro čtení]", "Textový editor", c_edit },
    { "EXIT", "SHUTDOWN", "EXIT", "Vypne počítač", c_exit },
    { "FIND", "", "FIND \"text\" soubor|maska [/C rozlišovat velikost]", "Hledá text v souborech", c_find },
    { "GET", "WGET", "GET adresa [soubor] [/S jen vypsat] [/Y přepsat] [/K neověřovat certifikát]", "Stáhne z http/https", c_get },
    { "HELP", "?", "HELP [příkaz]", "Nápověda", c_help },
    { "INSTALL", "", "INSTALL", "Nainstaluje KalashOS na disk počítače", c_install },
    { "KC", "FM", "KC", "Kalash Commander", c_kc },
    { "KEYB", "", "KEYB [CZ|US]", "Rozložení klávesnice", c_keyb },
    { "LOCK", "", "LOCK", "Zamkne stanici", c_lock },
    { "LOG", "", "LOG [/A celý] [/C vymazat]", "Protokol událostí", c_log },
    { "MD", "MKDIR", "MD adresář", "Vytvoří adresář", c_md },
    { "MEM", "", "MEM", "Informace o paměti", c_mem },
    { "MORE", "", "MORE soubor    příkaz | MORE", "Výpis po stránkách", c_more },
    { "MOVE", "", "MOVE zdroj cíl [/Y]", "Přesune soubory", c_move },
    { "NET", "IPCONFIG", "NET [/R obnovit adresu]", "Stav sítě", c_net },
    { "NSLOOKUP", "", "NSLOOKUP server", "Zjistí adresu serveru", c_nslookup },
    { "PASSWD", "", "PASSWD [jméno]", "Změna hesla", c_passwd },
    { "PAUSE", "", "PAUSE", "Čeká na klávesu", c_pause },
    { "PERM", "", "PERM [složka]    PERM složka kdo R|RW|NIC    PERM složka [kdo] /D zruší    (kdo: jméno, @skupina, *)", "Práva ke složkám", c_perm },
    { "PING", "", "PING server [počet]", "Ověří spojení se serverem", c_ping },
    { "RD", "RMDIR", "RD adresář [/S i s obsahem]", "Smaže prázdný adresář", c_rd },
    { "REBOOT", "", "REBOOT   nebo Ctrl+Alt+Del", "Restartuje počítač", c_reboot },
    { "REM", "", "REM poznámka", "Poznámka v dávce", c_rem },
    { "REN", "RENAME", "REN starý nový    REN *.TXT *.BAK", "Přejmenuje soubory", c_ren },
    { "RUN", "KS", "RUN skript[.KS] [parametry]    RUN = přehled jazyka", "Spustí skript KalashScript", c_run },
    { "SERVE", "WWW", "SERVE složka|soubor [port] [/U i nahrávání] [/N bez obnovování]    SERVE = stav    SERVE /STOP", "HTTP server", c_serve },
    { "SETTINGS", "SETUP", "SETTINGS", "Nastavení systému", c_settings },
    { "SYSMON", "TOP", "SYSMON   (F5)", "Monitor systému", c_sysmon },
    { "TIME", "", "TIME [HH:MM[:SS]]", "Zobrazí/nastaví čas", c_time },
    { "TOUCH", "", "TOUCH soubor", "Vytvoří prázdný soubor", c_touch },
    { "TREE", "", "TREE [adresář] [/F i soubory]", "Strom adresářů", c_tree },
    { "TYPE", "CAT", "TYPE soubor", "Vypíše obsah souboru", c_type },
    { "UPDATE", "", "UPDATE [adresa|soubor]", "Aktualizuje systém, soubory zůstanou", c_update },
    { "USER", "", "USER    USER ADD jméno    USER DEL jméno    USER ADMIN jméno [/N odebrat práva správce]", "Uživatelské účty", c_user },
    { "VER", "", "VER", "Verze systému", c_ver },
    { "VOL", "", "VOL", "Jednotky C:, D: ... a volné místo", c_vol },
    { "XCOPY", "", "XCOPY adresář cíl", "Kopíruje celý adresář", c_xcopy },
    { NULL, NULL, NULL, NULL, NULL }
};

bool shell_cmd_info(int i, const char **name, const char **usage, const char **desc)
{
    if (!cmds[i].name) return false;
    *name = cmds[i].name;
    *usage = cmds[i].usage;
    *desc = cmds[i].desc;
    return true;
}

static const Cmd *find_cmd(const char *s, int len)
{
    char b[12];
    if (len >= (int)sizeof b) return NULL;
    memcpy(b, s, len);
    b[len] = 0;
    for (const Cmd *c = cmds; c->name; c++)
        if (!stricmp(b, c->name) || (b[0] && !stricmp(b, c->alias))) return c;
    return NULL;
}

/* ---- spousteni ---- */
/* Uvnitr systemu je "\X" vzdy na C:. Kdo to napise na D:, mysli D:\X. */
static const char *typed(const char *s, char *out, int size)
{
    if (s[0] != '\\' || !fs_drive(fs_cwd) || (s[1] && s[2] == ':')) return s;
    snprintf(out, size, "%c:%s", fs_cwd[1], s);
    return out;
}
static void parse(char *s, Args *a)
{
    int nsw = 0;
    for (;;) {
        while (*s == ' ' || *s == '\t') s++;
        if (!*s) break;
        if (*s == '/') {
            for (s++; *s && *s != ' ' && *s != '/'; s++) if (nsw < 15) a->sw[nsw++] = toup(*s);
            continue;
        }
        char end = ' ';
        if (*s == '"') { end = '"'; s++; }
        if (a->argc < MAXARG) a->argv[a->argc++] = s;
        while (*s && *s != end) s++;
        if (*s) *s++ = 0;
        char **last = &a->argv[a->argc - 1];
        const char *full = typed(*last, a->pool + a->used, sizeof a->pool - a->used);
        if (full != *last) { *last = a->pool + a->used; a->used += strlen(full) + 1; }
    }
    a->sw[nsw] = 0;
}

/* prikazy, ktere neco meni, se zapisuji do protokolu */
static bool audited(const Cmd *c)
{
    static void (*const list[])(Args *) = { c_attrib, c_copy, c_date, c_del, c_deltree, c_md, c_move, c_rd, c_ren,
                                            c_time, c_touch, c_xcopy };
    for (unsigned i = 0; i < sizeof list / sizeof *list; i++) if (c->fn == list[i]) return true;
    return false;
}

/* co smi jen spravce */
static bool admin_only(const Cmd *c, const Args *a)
{
    return c->fn == c_settings || c->fn == c_install || c->fn == c_update || ((c->fn == c_user || c->fn == c_domain) && a->argc > 1) || (c->fn == c_log && sw(a, 'C'))
        || ((c->fn == c_date || c->fn == c_time) && a->argc > 1) || (c->fn == c_perm && (a->argc > 2 || sw(a, 'D')))
        || (c->fn == c_passwd && a->argc > 1 && stricmp(a->argv[1], auth_user));
}

static bool run_batch(const char *path, Args *a)
{
    static char text[4][16384];
    char p[PATHMAX], line[LINE];
    if (strlen(path) > 100) return false;
    int n = E_NOTFOUND;
    snprintf(p, sizeof p, "%s", path);
    int plen = strlen(p);
    if (plen < 4 || stricmp(p + plen - 4, ".BAT")) strlcpy(p + plen, ".BAT", 5);
    if (batch_depth >= 4) { kerr("Příliš mnoho vnořených dávek\n"); return true; }
    char *t = text[batch_depth];
    n = load(p, t, sizeof text[0]);
    if (n < 0) {
        if (n != E_TOOBIG) return false;
        fail(n, p);
        return true;
    }
    bool old_echo = echo_on;
    batch_depth++;
    for (int i = 0; i < n && !kbd_break;) {
        int len = 0;
        for (; i < n && t[i] != '\n'; i++) {
            if (t[i] == '\r') continue;
            if (t[i] == '%' && i + 1 < n && isdig(t[i + 1])) {      /* %0..%9 */
                int k = t[++i] - '0';
                for (const char *v = k < a->argc ? a->argv[k] : ""; *v && len < LINE - 1; v++) line[len++] = *v;
            } else if (len < LINE - 1) line[len++] = t[i];
        }
        i++;
        line[len] = 0;
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        bool quiet = *s == '@';
        if (quiet) s++;
        if (!*s || *s == ':') continue;
        if (echo_on && !quiet) kprintf("%pP>%s\n", fs_cwd, s);
        exec(s);
    }
    batch_depth--;
    echo_on = old_echo;
    return true;
}

static void run(char *s)
{
    Args a = { 0 };
    while (*s == ' ') s++;
    if (!*s) return;
    if (toup(s[0]) >= 'A' && toup(s[0]) <= 'Z' && s[1] == ':' && (!s[2] || s[2] == ' ' || (s[2] == '\\' && !s[3]))) {
        int r = fs_chdrive(s[0]);
        if (r) fail(r, s);
        return;
    }

    int len = 0;
    while (s[len] && !strchr(" \t/\\.\"", s[len])) len++;
    const Cmd *c = len ? find_cmd(s, len) : NULL;
    static char names[5][LINE];                     /* jmeno prikazu pro argv[0] */
    char *nm = names[batch_depth];
    if (c && s[len] == '.' && c->fn != c_echo && c->fn != c_cd) c = NULL;   /* napr. TREE.BAT */
    if (!c) while (s[len] && s[len] != ' ' && s[len] != '/') len++;
    memcpy(nm, s, len);
    nm[len] = 0;
    a.argv[a.argc++] = nm;
    a.raw = s + len;
    if (c && (c->fn == c_echo || c->fn == c_rem)) { c->fn(&a); return; }
    if (c && audited(c)) log_event("AUDIT", "%s%s", c->name, a.raw);
    parse(s + len, &a);
    if (c) {
        if (sw(&a, '?')) kprintf("%s\n  %s\n", c->desc, c->usage);
        else {
            if (admin_only(c, &a) && !auth_admin(c->name)) { kerr("Příkaz %s smí jen správce.\n", c->name); return; }
            c->fn(&a);
            auth_drop();
        }
    } else if (!run_batch(nm, &a) && !run_script(nm, &a)) kerr("Neznámý příkaz nebo název souboru: %s   (nápověda: HELP)\n", nm);
}

/* oddeli "> soubor", ">> soubor" a "| MORE" a prikaz spusti */
static bool capturing;

static void exec(char *line)
{
    char *out = NULL, *p = line;
    bool append = false, quote = false, more = false;
    int e = strlen(line);
    while (e && (line[e - 1] == ' ' || line[e - 1] == '\t')) line[--e] = 0;
    for (; *p; p++) {
        if (*p == '"') quote = !quote;
        if (quote) continue;
        if (*p == '|') {
            *p++ = 0;
            while (*p == ' ') p++;
            if (stricmp(p, "MORE")) { kerr("Za | je podporováno jen MORE\n"); return; }
            more = true;
            break;
        }
        if (*p == '>') {
            *p++ = 0;
            if (*p == '>') { append = true; p++; }
            while (*p == ' ') p++;
            out = p;
            break;
        }
    }
    char target[PATHMAX];
    if (out) {
        char full[PATHMAX + 4];
        int r = *out ? fs_abspath(typed(out, full, sizeof full), target) : E_BADNAME, len = 0;
        if (r) { fail(r, out); return; }
        if (capturing) { kerr("Vnořené přesměrování není podporováno\n"); return; }
        if (append) {
            len = load(target, capbuf, CAPMAX);
            if (len == E_NOTFOUND) len = 0;
            if (len < 0) { fail(len, target); return; }
        }
        capturing = true;
        term_capture(capbuf, len, CAPMAX);
        run(line);
        len = term_capture_end();
        capturing = false;
        r = len < 0 ? E_TOOBIG : fs_write(target, capbuf, len);
        if (r) fail(r, target);
        return;
    }
    if (more) term_paging(true);
    run(line);
    if (more || !batch_depth) term_paging(false);
}

/* ---- rozhrani pro skripty, editor a Commander ---- */
void shell_exec(char *line) { exec(line); }

int shell_output(char *line, char *buf, int max)
{
    if (capturing) return -1;
    capturing = true;
    term_capture(buf, 0, max);
    run(line);
    int n = term_capture_end();
    capturing = false;
    return n < 0 ? max : n;
}

bool is_runnable(const char *name)
{
    int n = strlen(name);
    return (n > 3 && !stricmp(name + n - 3, ".KS")) || (n > 4 && !stricmp(name + n - 4, ".BAT"));
}

/* bezpecne provede radek: uklidi preruseni a strankovani */
static void run_clean(char *line)
{
    kbd_break = false;
    exec(line);
    term_paging(false);
    if (kbd_break) kbd_flush();
    kbd_break = false;
    term_color(term_base);
}

void shell_exec_line(char *line) { run_clean(line); }

void shell_run_file(const char *path)
{
    static Screen saved;
    static bool active;
    char line[PATHMAX + 4];
    if (active) { ui_msg("Spustit", "Jiný skript už běží.", true); return; }
    active = true;
    TermCtx here, full = { 0, 1, 1, SCR_H - 2, 0, SCR_W, 0, NULL };
    ui_full(&saved);
    term_get(&here);
    full.base = here.base;
    term_set(&full);
    term_clear();
    snprintf(line, sizeof line, "%pP", path);
    ui_title(line, " \x10 BĚŽÍ ");
    ui_footer("Ctrl+C Přerušit", "PRACUJI", 0x4F);
    run_clean(line);
    if (term_x) term_putc('\n');
    v_text(1, term_y, "\x10 Hotovo, stiskněte libovolnou klávesu \x11", (term_base & 0xF0) | 0x0E, BL_HIDE);
    ui_title(line, NULL);
    ui_footer("", "HOTOVO", 0x2F);
    v_cursor_show(false);
    getkey();
    kbd_break = false;
    term_set(&here);
    ui_full_end(&saved);
    active = false;
}

/* ---- cteni radku: historie, doplnovani ---- */
#define HIST 32
static char hist[HIST][LINE];
static int  hist_n;

static bool complete(LineEd *l, bool restart)
{
    static char head[LINE], pat[34];
    static int idx;
    if (restart) {
        char *s = l->b + l->pos;
        l->b[l->pos] = 0;
        while (s > l->b && s[-1] != ' ' && s[-1] != '>' && s[-1] != '"') s--;
        char *f = s + strlen(s);
        while (f > s && f[-1] != '\\' && f[-1] != '/' && f[-1] != ':') f--;
        if (strlen(f) > 30) return false;
        snprintf(pat, sizeof pat, "%s*", f);
        strupr(pat);
        *f = 0;
        strlcpy(head, l->b, sizeof head);
        idx = 0;
    }
    int skip = strlen(head);                        /* adresar, ve kterem hledame */
    while (skip && head[skip - 1] != ' ' && head[skip - 1] != '>' && head[skip - 1] != '"') skip--;
    int n = 0, total;
    if (!head[0] && pat[0] != '*')                  /* prvni slovo: i prikazy */
        for (const Cmd *c = cmds; c->name && n < 64; c++)
            if (wild_match(pat, c->name)) {
                memset(&files[n], 0, sizeof files[n]);
                strlcpy(files[n++].name, c->name, 13);
            }
    char full[LINE + 8];
    const char *dir = typed(head + skip, full, sizeof full);
    total = strlen(dir) < PATHMAX - 1 ? fs_list(dir, pat, files + n, MAXF - n) : 0;
    total = n + (total > 0 ? total : 0);
    for (int i = n; i < total; i++)                 /* bez "." a ".." */
        if (!is_dots(&files[i])) files[n++] = files[i];
    if (!n) { le_set(l, head); for (char *p = pat; *p && *p != '*'; p++) le_key(l, *p); return false; }
    Ent *e = &files[idx++ % n];
    char b[LINE + 16];
    snprintf(b, sizeof b, "%s%s", head, e->name);
    le_set(l, b);
    return true;
}

void line_init(Line *l)
{
    le_init(&l->l, l->b, LINE);
    l->hp = hist_n;
    l->tab = false;
}

void line_open(Line *l)
{
    if (term_x > term_cols - 24) term_putc('\n');
    l->b[0] = 0;
    line_init(l);
    l->x = term_x;
    l->open = true;
}

int line_edit(Line *ln, int mode)
{
    LineEd *l = &ln->l;
    bool shell = mode != RL_INPUT;
    int ret = -1;
    if (!ln->open) line_open(ln);
    v_cursor_show(true);
    while (ret < 0) {
        le_draw(l, term_left + ln->x, term_y, term_cols - ln->x, term_base);
        int k = getkey_mouse();
        if (k == KEY_PGUP || k == KEY_WHEELUP) k = term_history();
        if (k >= KEY_CLICK && k <= KEY_WHEELDN && (mode != RL_PANE || k == KEY_WHEELDN)) continue;     /* v editoru patri oknum okolo */
        if (k == KEY_TAB && shell) { ln->tab = complete(l, !ln->tab); continue; }
        ln->tab = false;
        if (k == KEY_ENTER) ret = 1;
        else if (k == CTRL('C')) ret = 0;
        else if (k == KEY_ESC && !l->len && mode == RL_PANE) ret = k;
        else if (k == KEY_ESC) le_set(l, "");
        else if (!shell) { if (k == CTRL('Z') || k == KEY_F6) ret = 2; else le_key(l, k); }
        else if (k == KEY_UP) { if (ln->hp > 0 && ln->hp > hist_n - HIST) le_set(l, hist[--ln->hp % HIST]); }
        else if (k == KEY_DOWN) { if (ln->hp < hist_n) le_set(l, ++ln->hp < hist_n ? hist[ln->hp % HIST] : ""); }
        else if (k == KEY_F3) { if (hist_n) le_set(l, hist[(hist_n - 1) % HIST]); }
        else if (k == KEY_F1) { le_set(l, "HELP"); ret = 1; }
        else if (k == KEY_F2) { le_set(l, "KC"); ret = 1; }
        else if (k == KEY_F4 && mode == RL_SHELL) { le_set(l, "EDIT"); ret = 1; }
        else if (k == KEY_F5) { le_set(l, "SYSMON"); ret = 1; }
        else if (!le_key(l, k) && k > 2) ret = k;   /* patri oknu okolo, radek zustane rozepsany */
    }
    if (ret > 2) { v_cursor_show(false); return ret; }
    ln->open = false;
    v_fill(term_left + ln->x, term_y, term_cols - ln->x, 1, ' ', term_base);
    term_puts(l->b);
    if (ret != 1) term_puts(ret ? "^Z" : "^C");
    term_putc('\n');
    v_cursor(term_left + term_x, term_y);
    if (shell && ret == 1 && l->b[0] && (!hist_n || strcmp(hist[(hist_n - 1) % HIST], l->b)))
        strlcpy(hist[hist_n++ % HIST], l->b, LINE);
    return ret;
}

int readline(char *buf, int max)
{
    Line l = { .open = false };
    int r = line_edit(&l, RL_INPUT);
    strlcpy(buf, l.b, max);
    return r;
}

/* v terminalu KalashScriptu: "DIR /W" je prikaz, "x = 5" a "date()" vyraz */
bool shell_is_command(const char *s)
{
    int n = 0;
    while (*s == ' ' || *s == '\t') s++;
    while (s[n] && !strchr(" \t/\\.\"=(+*<>!?%[,;:&|", s[n])) n++;
    const char *p = s + n;
    if (n && find_cmd(s, n)) {
        if (*p == '.' && p[1] != '.' && p[1] != '\\') return false;      /* CD.. ano, mapa.klic ne */
        while (*p == ' ') p++;
        return !*p || !strchr("=(+*<!?%[", *p) || (*p == '*' && p[-1] == ' ') || (*p == '?' && !p[1]);
    }
    char path[PATHMAX];                             /* soubor .KS nebo .BAT */
    for (n = 0; s[n] && s[n] != ' ' && n < PATHMAX - 5; n++) path[n] = s[n];
    path[n] = 0;
    Ent e;
    if (is_runnable(path)) return fs_stat(path, &e) == E_OK;
    if (!n || strchr(path, '(') || strchr(path, '"') || strchr(path, '=') || s[n]) return false;
    for (int i = 0; i < 2; i++) {
        strlcpy(path + n, i ? ".BAT" : ".KS", 5);
        if (fs_stat(path, &e) == E_OK) return true;
    }
    return false;
}

void shell_prompt(void)
{
    if (term_x) term_putc('\n');
    term_color((term_base & 0xF0) | 0x0B);
    if ((term_base >> 4) == 0x0B || (term_base >> 4) == 3) term_color(term_base);
    kprintf("%pP>", fs_cwd);
    term_color(term_base);
}

/* ---- hlavni obrazovka: terminaly v zalozkach ---- */
static TermSet mainset;

static void main_state(int st)
{
    char t[PATHMAX + 20];
    if (st) { ui_status("PRACUJI", 0x4F); return; }
    snprintf(t, sizeof t, "%s  %pP", auth_user, fs_cwd);
    ui_title(t, NULL);
    if (session_available()) ui_footer(SCR_W < 100 ? "F1 Pomoc|F2 Commander|F4 Editor|F5 Monitor|F6 Obnovit relaci"
                          : "F1 Pomoc|F2 Commander|F3 Poslední|F4 Editor|F5 Monitor|F6 Obnovit relaci|F12 CZ/US|Ctrl+T Nový terminál", "PŘIPRAVEN", 0x2F);
    else ui_footer(SCR_W < 100 ? "F1 Pomoc|F2 Commander|F4 Editor|F5 Monitor|Ctrl+T Terminál"
                          : "F1 Pomoc|F2 Commander|F3 Poslední|F4 Editor|F5 Monitor|F12 CZ/US|Ctrl+T Nový terminál|Ctrl+Mezera Další",
              "PŘIPRAVEN", 0x2F);
}

int shell_terms(void) { return mainset.n; }

void shell_session(Ses *s)
{
    int n = ses_int(s, hist_n < HIST ? hist_n : HIST, 0, HIST);
    for (int i = 0; i < n; i++) ses_str(s, hist[s->load ? i : (hist_n - n + i) % HIST], LINE);
    if (s->load) hist_n = n;
    terms_session(s, &mainset, SCR_W);
}

void shell_run(bool safe)
{
    Args none = { 0 };
    Ent e;
    TermSet *m = &mainset;
    m->mode = RL_SHELL;
    m->state = main_state;
    m->slot = SC_TTABS;
    terms_place(m, 0, 1, SCR_W, SCR_H - 2);
    terms_new(m, NULL, false);
    term_clear();
    main_state(0);
    if (cfg.autoexec && fs_stat("\\AUTOEXEC.BAT", &e) == E_OK) run_batch("\\AUTOEXEC.BAT", &none);
    if (cfg.keyb) kbd_cz = cfg.keyb == 1;           /* volba v SETTINGS ma prednost */
    if (safe) kerr("Nouzový start: platí výchozí nastavení, AUTOEXEC.BAT se nespustil. Opravu udělejte v SETTINGS.\n");
    if (auth_notice[0]) kerr("%s\n", auth_notice);
    session_start();
    session_offer();
    if (sys_media && !safe && ui_ask("Instalační médium", efi.ram ? "Systém běží z instalačního média.\nChcete ho nainstalovat na disk tohoto počítače?\n\n"
                                     "Později ho nainstaluje příkaz INSTALL. Bez instalace se\nzměny souborů po vypnutí ztratí."
                                   : "Systém běží z instalačního média.\nChcete ho nainstalovat na disk tohoto počítače?\n\n"
                                     "Později ho nainstaluje příkaz INSTALL.", "Nainstalovat|Jen vyzkoušet", false) == 0) install_run();
    echo_on = true;
    kbd_break = false;
    terms_adopt(m);                                 /* vypis ze startu patri prvnimu terminalu */
    bool resume = false;
    for (;;) {
        bool tabs = m->n > 1;
        terms_place(m, 0, 1 + tabs, SCR_W, SCR_H - 2 - tabs);
        ui_scroll_clear();
        if (tabs) {
            v_fill(0, 1, SCR_W, 1, ' ', 0x17);
            v_text(1, 1, "Tabs", 0x1E, BL_NONE);
            terms_tabs(m, 7, 1, SCR_W - 8, 0x17, 0x70);
        }
        terms_draw(m);
        if (resume) { resume = false; terms_inside(m, session_next); continue; }
        int k = terms_step(m);
        if (!k || terms_key(m, k)) continue;
        if (k == CTRL('T')) terms_new_ask(m);
        else if (k == CTRL('W') && m->n > 1) terms_close(m);
        else if (k == CTRL('R')) terms_rename(m);
        else if (k == KEY_F6) resume = session_load();
    }
}
