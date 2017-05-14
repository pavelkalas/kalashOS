/* Celoobrazovkovy textovy editor / prohlizec */
#include "kernel.h"

#define TMAX (512 * 1024)
#define ROWS (SCR_H - 3 - th)                       /* text od radku 1, predposledni = stav */
#define STAT (SCR_H - 2)
#define T_ATTR 0x17
#define S_ATTR 0x30

static char tb[TMAX + 1], clip[TMAX], io[2 * TMAX];
static int  th;                                     /* vyska terminalu dole vcetne nadpisu, 0 = zavreny */
static int  tlen, cur, anchor, top_line, left, want, cliplen;
static bool dirty, ovr, ro, crlf, hl_on;
static char fname[PATHMAX], needle[40];

static int bol(int p) { while (p > 0 && tb[p - 1] != '\n') p--; return p; }
static int eol(int p) { while (p < tlen && tb[p] != '\n') p++; return p; }

static int col_of(int p)
{
    int c = 0;
    for (int i = bol(p); i < p; i++) c = tb[i] == '\t' ? (c | 7) + 1 : c + 1;
    return c;
}

static int at_col(int line, int col)
{
    int c = 0;
    while (line < tlen && tb[line] != '\n') {
        c = tb[line] == '\t' ? (c | 7) + 1 : c + 1;
        if (c > col) break;
        line++;
    }
    return line;
}

static bool wordch(u8 c) { return isdig(c) || toup(c) != tolow(c) || c == '_'; }
static int line_no(int p) { int n = 0; for (int i = 0; i < p; i++) n += tb[i] == '\n'; return n; }

static bool selection(int *a, int *b)
{
    if (anchor < 0 || anchor == cur) return false;
    *a = anchor < cur ? anchor : cur;
    *b = anchor < cur ? cur : anchor;
    return true;
}

static void title(void)                             /* nahore uprostred klouze cela cesta */
{
    char p[PATHMAX + 2];
    snprintf(p, sizeof p, fname[0] ? "C:%s" : "(nový soubor)", fname);
    ui_title(p, dirty ? " \x07 NEULOŽENO " : NULL);
}

static void touch(void)
{
    if (!dirty) { dirty = true; title(); }
}

static void remove_range(int a, int b)
{
    memmove(tb + a, tb + b, tlen - b);
    tlen -= b - a;
    cur = a;
    anchor = -1;
    touch();
}

static bool insert(const char *s, int n)
{
    int a, b;
    if (selection(&a, &b)) remove_range(a, b);
    anchor = -1;
    if (tlen + n > TMAX) { ui_msg("Editor", "Soubor je příliš velký (max. 512 KB).", true); return false; }
    memmove(tb + cur + n, tb + cur, tlen - cur);
    memcpy(tb + cur, s, n);
    tlen += n;
    cur += n;
    touch();
    return true;
}

static bool docs, doc_focus;                        /* navod vpravo (F6) a jestli ma klavesnici */
static int width(void) { return docs ? SCR_W / 2 : SCR_W; }

static void draw(void)
{
    int ln = line_no(cur), col = col_of(cur), a = -1, b = -1;
    if (ln < top_line) top_line = ln;
    if (ln >= top_line + ROWS) top_line = ln - ROWS + 1;
    if (col < left) left = col;
    if (col >= left + width()) left = col - width() + 1;
    int p = 0;
    for (int n = top_line; n > 0; n--) p = eol(p) + 1;
    selection(&a, &b);

    bool past = false;
    for (int r = 0; r < ROWS; r++) {
        int c = 0;
        int start = p;
        if (!past)
            for (; p < tlen && tb[p] != '\n'; p++) {
                u8 at = hl_on ? code_color(tb + start, tlen - start, p - start) : T_ATTR;
                if (p >= a && p < b) at = 0x70;
                int e = tb[p] == '\t' ? (c | 7) + 1 : c + 1;
                for (; c < e; c++)
                    if (c >= left && c < left + width())
                        v_put(c - left, 1 + r, tb[p] == '\t' ? ' ' : tb[p], at, BL_NONE);
            }
        int x = c - left;
        if (x < 0) x = 0;
        if (!past && p < tlen && p >= a && p < b && x < width()) v_put(x++, 1 + r, ' ', 0x70, BL_NONE);
        for (; x < width(); x++) v_put(x, 1 + r, ' ', T_ATTR, BL_NONE);
        if (p >= tlen) past = true;
        p++;
    }
    if (docs) doc_draw(width(), SCR_W - width(), ROWS, doc_focus, hl_on);
    char s[MAX_W], num[16];
    v_fill(0, STAT, SCR_W, 1, ' ', S_ATTR);
    if (fname[0]) {                                 /* vlevo relativni cesta; dlouhe zustane konec */
        char rel[PATHMAX * 2];
        int w = SCR_W - (SCR_W > 100 ? 66 : 48), n;
        fs_relpath(fname, rel, sizeof rel);
        n = strlen(rel);
        v_text(1, STAT, n > w ? rel + n - w : rel, 0x3F, BL_NONE);
    }
    if (SCR_W > 100) {
        snprintf(s, sizeof s, "%s bajtů", fmt_num(tlen, num));
        v_text(SCR_W - 64, STAT, s, S_ATTR, BL_NONE);
    }
    snprintf(s, sizeof s, "Řádek %d/%d  Sloupec %d", ln + 1, line_no(tlen) + 1, col + 1);
    v_text(SCR_W - 46, STAT, s, S_ATTR, BL_NONE);
    v_text(SCR_W - 14, STAT, ro ? "JEN PRO ČTENÍ" : ovr ? "PŘEPISOVÁNÍ" : "VKLÁDÁNÍ", 0x31, BL_NONE);
    v_cursor_block(ovr);
    v_cursor(col - left, 1 + ln - top_line);
    v_cursor_show(!doc_focus);
}

static bool save(bool as)
{
    char path[PATHMAX], abs[PATHMAX];
    strlcpy(path, fname, sizeof path);
    if (as || !fname[0]) {
        Ent e;
        if (!ui_input("Uložit jako", "Název souboru:", path, 100)) return false;
        int r = fs_abspath(path, abs);
        if (r) { ui_msg("Chyba", fs_error(r), true); return false; }
        if (strcmp(abs, fname) && fs_stat(abs, &e) == E_OK &&
            ui_ask("Uložit jako", "Soubor už existuje. Přepsat?", "Ano|Ne", true) != 0) return false;
        strlcpy(path, abs, sizeof path);
    }
    int n = 0;
    for (int i = 0; i < tlen; i++) {
        if (tb[i] == '\n' && crlf) io[n++] = '\r';
        io[n++] = tb[i];
    }
    ui_status("UKLÁDÁM", 0x4F);
    int r = fs_write(path, io, n);
    ui_status(r ? "CHYBA" : "ULOŽENO", r ? 0x4F : 0x2F);
    if (r) { ui_msg("Soubor nelze uložit", fs_error(r), true); return false; }
    strlcpy(fname, path, sizeof fname);
    hl_on = strlen(fname) > 3 && !strcmp(fname + strlen(fname) - 3, ".KS");
    dirty = false;
    log_event("AUDIT", "uložen soubor C:%s", fname);
    title();
    return true;
}

static void find(bool again)
{
    if ((!again || !needle[0]) && !ui_input("Hledat", "Hledaný text:", needle, sizeof needle)) return;
    int n = strlen(needle);
    for (int i = 1; i <= tlen; i++) {               /* od kurzoru dokola */
        int p = (cur + i) % (tlen + 1), j = 0;
        while (j < n && p + j < tlen && toup(tb[p + j]) == toup(needle[j])) j++;
        if (j == n) { cur = p; want = col_of(cur); anchor = -1; return; }
    }
    ui_msg("Hledat", "Text nebyl nalezen.", false);
}

static void help(void)
{
    ui_msg("Nápověda editoru",
        "F2, Ctrl+S      uložit             F5   uložit jako\n"
        "F3, Ctrl+F      hledat             F4   hledat další\n"
        "Shift+šipky     označit text       Ctrl+A  označit vše\n"
        "Ctrl+C / X / V  kopírovat, vyjmout, vložit\n"
        "Ctrl+Y          smazat řádek       Ins  vkládání/přepis\n"
        "Ctrl+Home/End   začátek/konec      Ctrl+\x1b/\x1a  po slovech\n"
        "F6              návod a příklady vedle textu\n"
        "F7              terminál dole (Esc zpět, F7 zavřít)\n"
        "F9              uložit a spustit skript v terminálu dole\n"
        "Shift+F9        spustit na celé obrazovce\n"
        "F12             klávesnice CZ/US   Esc, F10  konec", false);
}

static bool navigate(int k)
{
    int base = k & ~(K_SHIFT | K_CTRL), old = cur;
    bool ctrl = k & K_CTRL, vertical = false;
    switch (base) {
    case KEY_LEFT:
        if (cur) cur--;
        if (ctrl) {
            while (cur && !wordch(tb[cur])) cur--;
            while (cur && wordch(tb[cur - 1])) cur--;
        }
        break;
    case KEY_RIGHT:
        if (ctrl) {
            while (cur < tlen && wordch(tb[cur])) cur++;
            while (cur < tlen && !wordch(tb[cur])) cur++;
        } else if (cur < tlen) cur++;
        break;
    case KEY_HOME: cur = ctrl ? 0 : bol(cur); break;
    case KEY_END:  cur = ctrl ? tlen : eol(cur); break;
    case KEY_UP: case KEY_DOWN: case KEY_PGUP: case KEY_PGDN: {
        int n = base == KEY_UP || base == KEY_DOWN ? 1 : ROWS - 1, p = bol(cur);
        vertical = true;
        for (; n; n--) {
            if (base == KEY_UP || base == KEY_PGUP) { if (!p) break; p = bol(p - 1); }
            else { int e = eol(p); if (e >= tlen) break; p = e + 1; }
        }
        cur = at_col(p, want);
        break;
    }
    default: return false;
    }
    if (k & K_SHIFT) { if (anchor < 0) anchor = old; }
    else anchor = -1;
    if (!vertical) want = col_of(cur);
    return true;
}

static void footer(void)
{
    if (doc_focus) {
        ui_footer("\x18\x19 Výběr|\x1b\x1a Skupina|Enter Vložit příklad|Tab Do editoru|F6 Zavřít", "NÁVOD", 0x2F);
        return;
    }
    ui_footer(ro ? "F1 Pomoc|F3 Hledat|F4 Další|F6 Návod|F7 Term.|F10 Konec"
                 : SCR_W < 100 ? "F1 Pomoc|F2 Uložit|F3 Hledat|F6 Návod|F7 Term.|F9 Spusť|F10 Konec"
                 : "F1 Pomoc|F2 Uložit|F3 Hledat|F4 Další|F5 Uložit jako|F6 Návod|F7 Terminál|F9 Spustit|F10 Konec",
              ro ? "PROHLÍŽENÍ" : "EDITOR", 0x2F);
}

/* ---- terminal pod textem ---- */
static int pane_x, pane_y;                          /* kurzor terminalu, kdyz v nem zrovna nejsme */
enum { P_IDLE, P_RUN, P_WAIT, P_SHELL };

static void pane_title(int state)
{
    int y = 1 + ROWS;
    u8 a = state == P_IDLE ? 0x70 : state == P_RUN ? 0x4F : 0x2F;
    v_fill(0, y, SCR_W, 1, ' ', a);
    int x = v_text(2, y, "TERMINÁL", a, BL_NONE) + 3;
    if (state == P_RUN) v_text(x, y, "\x10 skript běží, Ctrl+C ho přeruší", a, BL_NONE);
    else if (state == P_WAIT) v_text(v_text(x, y, "\x10\x10 ", a, BL_HIDE), y, "čeká na vstup, pište", a, BL_NONE);
    else if (state == P_SHELL) v_text(x, y, "Esc = do editoru, F7 = zavřít", a, BL_NONE);
    else v_text(x, y, "F7 = psát příkazy, F9 = spustit", a, BL_NONE);
}

static void pane_wait(bool waiting) { pane_title(waiting ? P_WAIT : P_RUN); }

static void pane_open(void)
{
    if (th) return;
    th = SCR_H / 3;
    pane_x = 0;
    pane_y = 2 + ROWS;
    v_fill(0, pane_y, SCR_W, th - 1, ' ', term_base);
    pane_title(P_IDLE);
}

/* F9: skript v terminalu; F7: rucni prikazy. Vrati true, kdyz se ma terminal zavrit. */
static bool pane_use(bool run)
{
    int x = term_x, y = term_y, top = term_top, bot = term_bot;
    bool close = false;
    pane_open();
    draw();
    term_window(2 + ROWS, SCR_H - 3);
    term_x = pane_x;
    term_y = pane_y;
    v_cursor_block(false);
    if (run) {
        ui_status("PRACUJI", 0x4F);
        pane_title(P_RUN);
        key_wait_hook = pane_wait;                  /* input() a key() = klavesnice patri terminalu */
        shell_run_here(fname);
        key_wait_hook = NULL;
    } else for (;;) {
        char line[200];
        ui_footer("Esc Do editoru|F7 Zavřít terminál|Tab Doplnit|\x18\x19 Historie", "TERMINÁL", 0x2F);
        pane_title(P_SHELL);
        shell_prompt();
        int r = readline(line, sizeof line, RL_PANE);
        if (r >= 3) { close = r == 4; break; }
        if (r != 1) continue;
        ui_status("PRACUJI", 0x4F);
        pane_title(P_RUN);
        key_wait_hook = pane_wait;
        shell_exec_line(line);
        key_wait_hook = NULL;
        title();
    }
    if (term_x) term_putc('\n');
    pane_x = term_x;
    pane_y = term_y;
    term_window(top, bot);
    term_x = x;
    term_y = y;
    pane_title(P_IDLE);
    return close;
}

/* F6: otevrit navod u slova pod kurzorem */
static void docs_open(void)
{
    int a = cur, b = cur;
    while (a > 0 && wordch(tb[a - 1])) a--;
    while (b < tlen && wordch(tb[b])) b++;
    doc_find(tb + a, b - a);
    docs = doc_focus = true;
    footer();
}

static void docs_close(void)
{
    docs = doc_focus = false;
    ui_scroll_clear();
    footer();
}

static void docs_key(int k)
{
    if (k == KEY_F6 || k == KEY_ESC) docs_close();
    else if (k == KEY_TAB) { doc_focus = false; footer(); }
    else if (k == KEY_ENTER) {
        if (ro) { ui_msg("Návod", "Soubor je otevřený jen pro čtení.", false); return; }
        const char *s = doc_example(hl_on);
        int n = strlen(s);
        anchor = -1;
        cur = eol(cur);                             /* na prazdny radek, jinak pod aktualni */
        if (bol(cur) != cur && !insert("\n", 1)) return;
        if (insert(s, n) && s[n - 1] != '\n') insert("\n", 1);
        want = col_of(cur);
        doc_focus = false;
        footer();
    } else doc_key(k);
}

static bool load(const char *path)
{
    Ent e;
    tlen = 0;
    crlf = true;
    fname[0] = 0;
    if (!path || !path[0]) return true;
    int r = fs_abspath(path, fname);
    if (!r) r = fs_stat(fname, &e);
    if (r == E_NOTFOUND && !ro) return true;        /* novy soubor */
    if (!r && (e.attr & A_DIR)) r = E_ISDIR;
    if (!r && e.size > TMAX) r = E_TOOBIG;
    if (!r) { r = fs_read(&e, 0, io, e.size); if (r >= 0) r = 0; }
    if (r) { ui_msg("Soubor nelze otevřít", fs_error(r), true); return false; }
    int n = e.size;
    for (int i = 0; i < n; i++)
        if (io[i] == '\n') { crlf = i && io[i - 1] == '\r'; break; }
    for (int i = 0; i < n; i++)
        if (!(crlf && io[i] == '\r' && i + 1 < n && io[i + 1] == '\n')) tb[tlen++] = io[i];
    return true;
}

void edit_run(const char *path, bool readonly)
{
    static Screen saved;
    static bool active;
    if (active) { ui_msg("Editor", "Editor už je otevřený.", true); return; }
    active = true;
    v_save(&saved);
    ui_scroll_clear();
    ro = readonly;
    cur = top_line = left = want = 0;
    anchor = -1;
    dirty = ovr = docs = doc_focus = false;
    th = 0;
    if (!load(path)) goto out;
    hl_on = strlen(fname) > 3 && !strcmp(fname + strlen(fname) - 3, ".KS");
    title();
    footer();
    v_cursor_show(true);
    for (;;) {
        int a, b;
        draw();
        int k = getkey();
        if (doc_focus && k != KEY_F9 && k != KEY_F7 && k != KEY_F2 && k != KEY_F1 && k != KEY_F10) { docs_key(k); continue; }
        if (navigate(k)) continue;
        if (k == KEY_F6) { docs_open(); continue; }
        if (k == KEY_F7) {
            if (pane_use(false)) { th = 0; ui_scroll_clear(); }
            title();
            footer();
            continue;
        }
        if (k == KEY_ESC || k == KEY_F10 || k == CTRL('Q')) {
            if (!dirty) break;
            int r = ui_ask("Neuložené změny", "Soubor byl změněn. Uložit před ukončením?", "Ano|Ne|Zpět", true);
            if (r == 1 || (r == 0 && save(false))) break;
            continue;
        }
        if (k == KEY_F1) { help(); continue; }
        if (k == KEY_F3 || k == CTRL('F')) { find(false); continue; }
        if (k == KEY_F4) { find(true); continue; }
        if (k == CTRL('A')) { anchor = 0; cur = tlen; continue; }
        if (k == CTRL('C') || (k == CTRL('X') && !ro)) {
            if (selection(&a, &b)) {
                memcpy(clip, tb + a, cliplen = b - a);
                if (k == CTRL('X')) remove_range(a, b);
            }
            want = col_of(cur);
            continue;
        }
        if (ro) continue;
        if (k == KEY_F2 || k == CTRL('S')) { save(false); continue; }
        if (k == KEY_F5) { save(true); continue; }
        if (k == KEY_F9 || k == (KEY_F9 | K_SHIFT)) {
            bool full = k != KEY_F9;
            if (!is_runnable(fname)) { ui_msg("Spustit", "Spustit lze jen soubory .KS a .BAT.", true); continue; }
            if (dirty && !save(false)) continue;
            script_error_line = 0;
            if (full) shell_run_file(fname); else pane_use(true);
            if (script_error_line && !script_stopped) {     /* skocit na chybu */
                cur = 0;
                for (int n = script_error_line; n > 1; n--) cur = eol(cur) < tlen ? eol(cur) + 1 : tlen;
                anchor = -1;
                want = 0;
            }
            title();
            footer();
            continue;
        }
        if (k == KEY_INS) { ovr = !ovr; continue; }

        if (k == CTRL('V')) { if (cliplen) insert(clip, cliplen); }
        else if (k == CTRL('Y')) {
            a = bol(cur);
            b = eol(cur);
            if (b < tlen) b++;
            if (b > a) remove_range(a, b);
        } else if (k == KEY_BS || k == KEY_DEL) {
            if (selection(&a, &b)) remove_range(a, b);
            else if (k == KEY_BS && cur) remove_range(cur - 1, cur);
            else if (k == KEY_DEL && cur < tlen) remove_range(cur, cur + 1);
        } else if (k == KEY_ENTER) insert("\n", 1);
        else if (k == KEY_TAB || (k >= 32 && k < 256)) {
            char c = k;
            if (ovr && !selection(&a, &b) && cur < tlen && tb[cur] != '\n' && k != KEY_TAB)
                remove_range(cur, cur + 1);
            insert(&c, 1);
        }
        want = col_of(cur);
    }
out:
    ui_scroll_clear();
    v_cursor_block(false);
    v_restore(&saved);
    active = false;
    kbd_break = false;                              /* Ctrl+C tu znamena kopirovat */
}
