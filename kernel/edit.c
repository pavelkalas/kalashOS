/* Editor: soubory v zalozkach, vpravo panel (F8), dole terminaly (F7), vse najednou na obrazovce */
#include "edit.h"

static Doc docs[MAXDOC];
static u8  ord[MAXDOC];
static int ndoc, curdoc;
Doc *D = docs;
static char clip[TMAX], io[2 * TMAX];
static int  cliplen;
static char needle[40], swap[40];
#define CLIP_KEEP (64 * 1024)                        /* vetsi schranka se do relace neuklada */

static TermSet ts;
static int  th;                                     /* vyska okna terminalu, 0 = zavreny */
static bool panel;                                  /* panel vpravo je videt */
enum { F_EDIT, F_TERM, F_PANEL };
static int  focus, lastwin;                         /* lastwin: ke kteremu oknu patri "zavrit zalozku" */
static bool active, quit;
static const char *note;                            /* stav po posledni klavese, napr. ULOZENO */
static u8   note_attr;

/* ---- rozmery: radek 0 hlavicka, 1 napoveda, pak okna, posledni radek pozice ---- */
#define TOP 2
#define WIN_H (FOOT - TOP - th)                     /* okno editoru i s okrajem */
#define ROWS (WIN_H - 2)
static int panel_w(void) { return !panel ? 0 : SCR_W < 100 ? SCR_W / 2 : SCR_W * 2 / 5; }
static int cols(void) { return SCR_W - panel_w() - 2; }

Doc *doc_at(int i) { return i < ndoc ? &docs[ord[i]] : NULL; }
int bol(int p) { while (p > 0 && D->t[p - 1] != '\n') p--; return p; }
int eol(int p) { while (p < D->len && D->t[p] != '\n') p++; return p; }

static int col_of(int p)
{
    int c = 0;
    for (int i = bol(p); i < p; i++) c = D->t[i] == '\t' ? (c | 7) + 1 : c + 1;
    return c;
}

static int at_col(int line, int col)
{
    int c = 0;
    while (line < D->len && D->t[line] != '\n') {
        c = D->t[line] == '\t' ? (c | 7) + 1 : c + 1;
        if (c > col) break;
        line++;
    }
    return line;
}

static int line_no(int p) { int n = 0; for (int i = 0; i < p; i++) n += D->t[i] == '\n'; return n; }
static int line_pos(int n) { int p = 0; while (--n > 0 && eol(p) < D->len) p = eol(p) + 1; return p; }

static bool selection(int *a, int *b)
{
    if (D->anchor < 0 || D->anchor == D->cur) return false;
    *a = D->anchor < D->cur ? D->anchor : D->cur;
    *b = D->anchor < D->cur ? D->cur : D->anchor;
    return true;
}

static const char *base_name(const char *path)
{
    const char *s = path;
    for (const char *p = path; *p; p++) if (*p == '\\') s = p + 1;
    return s;
}

static void title(void)                             /* nahore uprostred klouze cela cesta */
{
    char p[PATHMAX + 2];
    snprintf(p, sizeof p, D->path[0] ? "%pP" : "(nový soubor)", D->path);
    ui_title(p, D->dirty ? " \x07 NEULOŽENO " : NULL);
}

static void set_path(const char *path)
{
    strlcpy(D->path, path, sizeof D->path);
    strlcpy(D->name, base_name(path), sizeof D->name);
    D->lang = lang_of(path);
    D->lpos = 0;
}

/* ---- zmeny textu a jejich zaznam: { misto, smazano, vlozeno, skupina } smazane vlozene delka ---- */
typedef struct { int pos, del, ins, group; } Rec;

static void set_dirty(void)
{
    bool d = D->upos != D->usaved;
    if (d != D->dirty) { D->dirty = d; title(); }
}

static void raw_put(int a, int b, const char *s, int n)
{
    memmove(D->t + a + n, D->t + b, D->len - b);
    memcpy(D->t + a, s, n);
    D->len += n - (b - a);
    D->t[D->len] = 0;
    if (a < D->lpos) { D->lpos = 0; memset(&D->lx, 0, sizeof D->lx); D->lx.lang = D->lang; }
}

static void log_change(int a, int b, const char *s, int n)
{
    Rec r = { a, b - a, n, D->ugroup };
    int size = sizeof r + r.del + r.ins + 4;
    if (D->usaved > D->upos) D->usaved = -1;        /* stav na disku uz nejde vratit dopredu */
    D->uend = D->upos;
    if (D->typing && !r.del && n == 1 && D->upos > 0 && D->upos != D->usaved) {     /* psani slova = jeden krok */
        int last, at;
        Rec p;
        memcpy(&last, D->ulog + D->upos - 4, 4);
        at = D->upos - last;
        memcpy(&p, D->ulog + at, sizeof p);
        if (!p.del && p.pos + p.ins == a && p.group == r.group && D->upos < ULOG) {
            p.ins++;
            last++;
            memcpy(D->ulog + at, &p, sizeof p);
            D->ulog[D->upos - 4] = s[0];
            memcpy(D->ulog + D->upos - 3, &last, 4);
            D->uend = ++D->upos;
            return;
        }
    }
    if (size > ULOG) { D->uend = D->upos = 0; D->usaved = -1; return; }     /* tak velka zmena vratit nejde */
    if (D->upos + size > ULOG) {                    /* plno: zahodit nejstarsi */
        int cut = 0;
        while (cut < D->upos && (D->upos - cut + size > ULOG || cut < ULOG / 4)) {
            Rec o;
            memcpy(&o, D->ulog + cut, sizeof o);
            cut += sizeof o + o.del + o.ins + 4;
        }
        memmove(D->ulog, D->ulog + cut, D->upos - cut);
        D->upos -= cut;
        D->usaved = D->usaved >= cut ? D->usaved - cut : -1;
    }
    u8 *p = D->ulog + D->upos;
    memcpy(p, &r, sizeof r);
    memcpy(p + sizeof r, D->t + a, r.del);
    memcpy(p + sizeof r + r.del, s, n);
    memcpy(p + size - 4, &size, 4);
    D->uend = D->upos += size;
}

bool doc_put(int a, int b, const char *s, int n)
{
    if (D->len - (b - a) + n > TMAX) { ui_msg("Editor", "Soubor je příliš velký (max. 512 KB).", true); return false; }
    if (a == b && !n) return true;
    bool one = a == b && n == 1 && s[0] != '\n' && s[0] != ' ';
    log_change(a, b, s, n);
    raw_put(a, b, s, n);
    D->typing = one;
    D->cur = a + n;
    D->anchor = -1;
    set_dirty();
    return true;
}

static void undo(bool redo)
{
    int group = 0;
    bool any = false;
    for (;;) {
        Rec r;
        int size, at = D->upos;
        if (redo) { if (D->upos >= D->uend) break; }
        else {
            if (D->upos <= 0) break;
            memcpy(&size, D->ulog + D->upos - 4, 4);
            at -= size;
        }
        memcpy(&r, D->ulog + at, sizeof r);
        if (any && (!group || r.group != group)) break;
        group = r.group;
        const char *del = (char *)D->ulog + at + sizeof r, *ins = del + r.del;
        if (redo) raw_put(r.pos, r.pos + r.del, ins, r.ins); else raw_put(r.pos, r.pos + r.ins, del, r.del);
        D->cur = r.pos + (redo ? r.ins : r.del);
        D->upos = redo ? at + (int)sizeof r + r.del + r.ins + 4 : at;
        any = true;
    }
    D->typing = false;
    D->anchor = -1;
    if (!any) { note = redo ? "NENÍ CO OPAKOVAT" : "NENÍ CO VRÁTIT"; note_attr = 0x4F; }
    set_dirty();
}

static void group(bool on) { static int n; D->ugroup = on ? ++n : 0; }      /* vic zmen = jeden krok zpet */

static bool insert(const char *s, int n)
{
    int a, b;
    if (!selection(&a, &b)) a = b = D->cur;
    return doc_put(a, b, s, n);
}

/* nahradi rozsah jinym textem, ale zapise jen to, co se opravdu lisi */
static bool replace_text(int a, int b, const char *s, int n)
{
    int cur = D->cur, line = line_no(cur), col = col_of(cur);
    while (a < b && n && D->t[a] == *s) { a++; s++; n--; }
    while (a < b && n && D->t[b - 1] == s[n - 1]) { b--; n--; }
    if (a == b && !n) return false;
    if (!doc_put(a, b, s, n)) return false;
    D->cur = at_col(line_pos(line + 1), col);
    return true;
}

/* ---- jazyk v miste ---- */
static Lx lx_line(int start)                        /* stav na zacatku radku */
{
    if (start < D->lpos || !D->lpos) { D->lpos = 0; memset(&D->lx, 0, sizeof D->lx); D->lx.lang = D->lang; }
    Lx s = D->lx;
    int kind;
    for (int p = D->lpos; p < start;) p = lx_next(&s, D->t, D->len, p, &kind);
    return s;
}

/* Stav pred usekem, do ktereho kurzor prave pise; za hotovym usekem (mezera, uvozovka) stav za nim */
Lx doc_lx(int c, int *start)
{
    int p = bol(c), kind;
    Lx s = lx_line(p);
    while (p < c) {
        Lx b = s;
        const char *t = D->t;
        int e = lx_next(&s, t, D->len, p, &kind);
        bool done = e == c && !wordch(t[e - 1]) && t[e - 1] != '-';
        if (done && kind == K_COMMENT && !(e - p >= 2 && ((t[e - 1] == '/' && t[e - 2] == '*') || (t[e - 1] == '>' && t[e - 2] == '-')))) done = false;
        if (done && kind == K_STR && s.lang != L_HTML && (e - p < 2 || t[e - 1] != t[p])) done = false;
        if (e > c || (e == c && !done)) { *start = p; return b; }
        p = e;
    }
    *start = c;
    return s;
}

static int lang_here(void) { int s; return doc_lx(D->cur, &s).lang; }

/* ---- kresleni ---- */
static void draw_text(void)
{
    int w = cols(), rows = ROWS, x0 = 1, y0 = TOP + 1;
    int ln = line_no(D->cur), col = col_of(D->cur), a = -1, b = -1;
    if (ln < D->top) D->top = ln;
    if (ln >= D->top + rows) D->top = ln - rows + 1;
    if (col < D->left) D->left = col;
    if (col >= D->left + w) D->left = col - w + 1;
    int p = line_pos(D->top + 1), left = D->left;
    Lx s = lx_line(p);
    D->lpos = p;                                    /* priste uz jen odsud */
    D->lx = s;
    selection(&a, &b);

    bool past = false;
    for (int r = 0; r < rows; r++) {
        int c = 0;
        while (!past && p < D->len && D->t[p] != '\n') {
            int kind, end = lx_next(&s, D->t, D->len, p, &kind);
            u8 color = lx_color(kind);
            for (; p < end; p++) {
                u8 at = p >= a && p < b ? 0x70 : color;
                int e = D->t[p] == '\t' ? (c | 7) + 1 : c + 1;
                for (; c < e; c++)
                    if (c >= left && c < left + w) v_put(x0 + c - left, y0 + r, D->t[p] == '\t' ? ' ' : D->t[p], at, BL_NONE);
            }
        }
        int x = c - left;
        if (x < 0) x = 0;
        if (!past && p < D->len) {
            int kind;
            if (p >= a && p < b && x < w) v_put(x0 + x++, y0 + r, ' ', 0x70, BL_NONE);
            lx_next(&s, D->t, D->len, p, &kind);
        }
        for (; x < w; x++) v_put(x0 + x, y0 + r, ' ', 0x17, BL_NONE);
        if (p >= D->len) past = true;
        p++;
    }
    int cx = x0 + col - left, cy = y0 + ln - D->top;
    if (focus == F_EDIT) intel_draw(cx, cy, x0, y0, x0 + w - 1, y0 + rows - 1);

    char m[60];                                     /* dole jen misto v souboru */
    v_fill(0, FOOT, SCR_W, 1, ' ', 0x30);
    snprintf(m, sizeof m, "Řádek %d/%d  Sloupec %d", ln + 1, line_no(D->len) + 1, col + 1);
    v_text(1, FOOT, m, 0x30, BL_NONE);
    v_cursor_block(D->ovr);
    v_cursor(cx, cy);
    v_cursor_show(focus == F_EDIT);
}

static void draw_editor(void)
{
    const char *n[MAXDOC];
    static char names[MAXDOC][36];
    bool on = focus == F_EDIT;
    int w = SCR_W - panel_w();
    ui_border(0, TOP, w, WIN_H, on ? 0x1F : 0x13, on);
    for (int i = 0; i < ndoc; i++) {
        Doc *d = doc_at(i);
        snprintf(names[i], sizeof names[i], "%s%s", d->dirty ? "*" : "", d->name[0] ? d->name : "Nový");
        n[i] = names[i];
    }
    v_text(2, TOP, " Tabs ", on ? 0x1E : 0x17, BL_NONE);
    ui_tabs(SC_ETABS, 9, TOP, w - 11, n, ndoc, curdoc, 0x17, on ? 0x30 : 0x70);
    draw_text();
}

static void draw_panel(void)
{
    int w = panel_w(), x = SCR_W - w, tw = w > 40 ? 26 : 20;
    bool on = focus == F_PANEL;
    if (!w) return;
    ui_border(x, TOP, w, WIN_H, on ? 0x0F : 0x08, on);
    ui_slide(SC_PANEL, x + (w - tw) / 2, TOP, tw, panel_title(), on ? 0x30 : 0x70);    /* nadpis klouze uprostred */
    panel_draw(x + 1, TOP + 1, w - 2, ROWS, on);
}

static void draw_term_frame(int state)
{
    static const char *const info[] = { "", " \x10 běží, Ctrl+C přeruší ", " \x10 čeká na vstup, pište " };
    bool on = focus == F_TERM || state;
    if (!th) return;
    u8 bg = terms_cur(&ts)->base & 0xF0, a = bg | (on ? 0x0F : bg == 0x40 ? 0x0C : 0x08);
    int y = FOOT - th;
    ui_border(0, y, SCR_W, th, a, on);
    v_text(2, y, " Tabs ", bg | (on ? 0x0E : 0x07), BL_NONE);
    terms_tabs(&ts, 9, y, SCR_W - 11 - 26, bg | 0x07, on ? 0x30 : 0x70);
    if (state) v_text(SCR_W - 2 - strlen(info[state]), y, info[state], state == 1 ? 0x4E : 0x2F, state == 2 ? BL_SWAP : BL_NONE);
    else if (!on) v_text(SCR_W - 17, y, " F7 = terminál ", a, BL_NONE);
}

static void hints(void)
{
    if (focus == F_PANEL) { ui_footer(panel_hint(), "MENU", 0x2F); return; }
    if (focus == F_TERM) {
        ui_footer(SCR_W < 100 ? "Esc Editor|F7 Zavřít|F8 Menu|Alt+T Okno|Ctrl+Mezera Další"
                              : "Esc Do editoru|F7 Zavřít terminál|F8 Menu|Alt+T Další okno|Ctrl+Mezera Další terminál|Ctrl+T Nový", "TERMINÁL", 0x2F);
        return;
    }
    const char *st = note ? note : D->ro ? "JEN PRO ČTENÍ" : D->ovr ? "PŘEPISOVÁNÍ" : "VKLÁDÁNÍ";
    ui_footer(SCR_W < 100 ? "F2 Uložit|F7 Terminál|F8 Menu|F9 Spustit|F10 Konec"
                          : "F1 Pomoc|F2 Uložit|F3 Hledat|F6 Docs|F7 Terminál|F8 Menu|F9 Spustit|Alt+T Další okno|F10 Konec",
              st, note ? note_attr : 0x2F);
}

static void term_state(int s)                       /* vola terms.c: 0 ceka na prikaz, 1 pracuje, 2 ceka na vstup */
{
    draw_term_frame(s);
    if (s == 1) ui_status("PRACUJI", 0x4F);
    else if (s == 2) ui_status("ČEKÁ NA VSTUP", 0x2F);
    else hints();
}

static void draw(void)
{
    title();
    hints();
    draw_editor();
    draw_panel();
    if (th) { draw_term_frame(0); terms_draw(&ts); }
}

/* ---- soubory ---- */
static bool save(bool as)
{
    char path[PATHMAX], abs[PATHMAX];
    strlcpy(path, D->path, sizeof path);
    if (as || !D->path[0]) {
        Ent e;
        if (!ui_input("Uložit jako", "Název souboru:", path, 100)) return false;
        int r = fs_abspath(path, abs);
        if (r) { ui_msg("Chyba", fs_error(r), true); return false; }
        if (strcmp(abs, D->path) && fs_stat(abs, &e) == E_OK &&
            ui_ask("Uložit jako", "Soubor už existuje. Přepsat?", "Ano|Ne", true) != 0) return false;
        strlcpy(path, abs, sizeof path);
    }
    int n = 0;
    for (int i = 0; i < D->len; i++) {
        if (D->t[i] == '\n' && D->crlf) io[n++] = '\r';
        io[n++] = D->t[i];
    }
    ui_status("UKLÁDÁM", 0x4F);
    int r = fs_write(path, io, n);
    note = r ? "CHYBA" : "ULOŽENO";
    note_attr = r ? 0x4F : 0x2F;
    ui_status(note, note_attr);
    if (r) { ui_msg("Soubor nelze uložit", fs_error(r), true); return false; }
    if (strcmp(path, D->path)) set_path(path);
    D->usaved = D->upos;
    D->typing = false;
    D->dirty = false;
    log_event("AUDIT", "uložen soubor %pP", D->path);
    title();
    return true;
}

static int load(const char *path, bool must)        /* do D; 0 = OK, jinak chyba */
{
    Ent e;
    char abs[PATHMAX];
    int r = fs_abspath(path, abs);
    if (!r) r = fs_stat(abs, &e);
    if (r == E_NOTFOUND && !must) { set_path(abs); return 0; }     /* novy soubor */
    if (!r && (e.attr & A_DIR)) r = E_ISDIR;
    if (!r && e.size > TMAX) r = E_TOOBIG;
    if (!r) { r = fs_read(&e, 0, io, e.size); if (r >= 0) r = 0; }
    if (r) return r;
    int n = e.size;
    D->crlf = true;
    for (int i = 0; i < n; i++)
        if (io[i] == '\n') { D->crlf = i && io[i - 1] == '\r'; break; }
    D->len = 0;
    for (int i = 0; i < n; i++)
        if (!(D->crlf && io[i] == '\r' && i + 1 < n && io[i + 1] == '\n')) D->t[D->len++] = io[i];
    D->t[D->len] = 0;
    set_path(abs);
    return 0;
}

static void select_doc(int i) { intel_hide(); curdoc = i; D = &docs[ord[i]]; }

static void reset(void)                             /* prazdny dokument v D */
{
    int size = offsetof(Doc, t);
    memset(D, 0, size);
    D->t[0] = 0;
    D->used = D->crlf = true;
    D->anchor = -1;
}

static bool new_doc(void)
{
    int i = 0;
    if (ndoc == MAXDOC) { ui_msg("Editor", "Otevřených souborů může být nejvýš 9.", false); return false; }
    while (docs[i].used) i++;
    ord[ndoc++] = i;
    select_doc(ndoc - 1);
    reset();
    return true;
}

static void drop_doc(void)
{
    D->used = false;
    for (int i = curdoc; i < ndoc - 1; i++) ord[i] = ord[i + 1];
    ndoc--;
    if (ndoc) select_doc(curdoc < ndoc ? curdoc : ndoc - 1);
}

/* otevre soubor v zalozce; here = v aktivni, pokud v ni nic neni */
static bool open_doc(const char *path, bool ro, bool must, bool here)
{
    char abs[PATHMAX];
    int back = curdoc;
    if (path && path[0] && !fs_abspath(path, abs))
        for (int i = 0; i < ndoc; i++) if (!strcmp(doc_at(i)->path, abs)) { select_doc(i); return true; }     /* uz je otevreny */
    here = here && ndoc && !D->path[0] && !D->len && !D->dirty;
    if (here) reset(); else if (!new_doc()) return false;
    D->ro = ro;
    int r = path && path[0] ? load(path, must || ro) : 0;
    if (!r) return true;
    if (!here) { drop_doc(); if (ndoc) select_doc(back); }
    ui_msg("Soubor nelze otevřít", fs_error(r), true);
    return false;
}

static bool keep_changes(void)                      /* false = uzivatel si to rozmyslel */
{
    if (!D->dirty) return true;
    char m[120];
    snprintf(m, sizeof m, "Soubor %s byl změněn. Uložit před zavřením?", D->name[0] ? D->name : "bez názvu");
    int r = ui_ask("Neuložené změny", m, "Ano|Ne|Zpět", true);
    return r == 1 || (r == 0 && save(false));
}

static void leave(bool esc)
{
    int was = curdoc;
    char m[80];
    if (esc && ndoc > 1) {
        snprintf(m, sizeof m, "Zavřít editor i se všemi záložkami (%d)?", ndoc);
        if (ui_ask("Konec", m, "Ano|Ne", false) != 0) return;
    }
    for (int i = 0; i < ndoc; i++) {
        if (!doc_at(i)->dirty) continue;
        select_doc(i);
        draw();
        if (!keep_changes()) { select_doc(was); return; }
    }
    quit = true;
}

static void close_doc(void)
{
    if (!keep_changes()) return;
    if (ndoc == 1) { quit = true; return; }
    drop_doc();
}

static void folder(char *dir)                       /* slozka otevreneho souboru */
{
    strlcpy(dir, D->path, PATHMAX);
    int n = base_name(dir) - dir;
    dir[n > 1 ? n - 1 : 1] = 0;
}

/* Ctrl+O: v nove zalozce je napsane jmeno souboru -> otevrit ho; jinak vyber v Commanderu */
static void open_file(void)
{
    char path[PATHMAX], name[PATHMAX];
    Ent e;
    if (!D->path[0] && D->len) {
        int a = 0, b = D->len;
        while (a < b && (u8)D->t[a] <= ' ') a++;
        while (b > a && (u8)D->t[b - 1] <= ' ') b--;
        bool line = b > a && b - a < 100;
        for (int i = a; i < b; i++) if (D->t[i] == '\n') line = false;
        if (line) {
            strlcpy(name, D->t + a, b - a + 1);
            int r = fs_abspath(name, path);
            if (!r) r = fs_stat(path, &e);
            if (!r && !(e.attr & A_DIR)) {
                for (int i = 0; i < ndoc; i++)      /* uz je v jine zalozce: tahle se zavre */
                    if (!strcmp(doc_at(i)->path, path)) { Doc *want = doc_at(i); drop_doc(); for (i = 0; doc_at(i) != want; i++) { } select_doc(i); return; }
                char keep[100];
                strlcpy(keep, name, sizeof keep);
                reset();
                r = load(path, true);
                if (r) { ui_msg("Soubor nelze otevřít", fs_error(r), true); doc_put(0, 0, keep, strlen(keep)); }
                return;
            }
            if (r == E_NOTFOUND) {
                char m[PATHMAX + 60];
                snprintf(m, sizeof m, "Soubor zatím neexistuje. Vytvořit ho?\n\n%pP", path);
                if (ui_ask("Otevřít soubor", m, "Ano|Ne", false) == 0) { reset(); set_path(path); }
                return;
            }
            if (r) { ui_msg("Otevřít soubor", fs_error(r), true); return; }
            if (kc_pick(path, name)) { reset(); r = load(name, true); if (r) ui_msg("Soubor nelze otevřít", fs_error(r), true); }
            return;                                 /* napsana byla slozka */
        }
    }
    strlcpy(name, fs_cwd, sizeof name);
    if (D->path[0]) folder(name);                   /* zacit ve slozce otevreneho souboru */
    if (kc_pick(name, path)) open_doc(path, false, true, true);
}

/* ---- hledani ---- */
static int find_from(int from)                      /* dokola, -1 = neni */
{
    int n = strlen(needle);
    for (int i = 0; i <= D->len; i++) {
        int p = (from + i) % (D->len + 1), j = 0;
        while (j < n && p + j < D->len && tolow(D->t[p + j]) == tolow(needle[j])) j++;
        if (j == n) return p;
    }
    return -1;
}

static void find(bool again)
{
    if ((!again || !needle[0]) && !ui_input("Hledat", "Hledaný text:", needle, sizeof needle)) return;
    int p = find_from(D->cur + 1);
    if (p < 0) { ui_msg("Hledat", "Text nebyl nalezen.", false); return; }
    D->cur = p;
    D->anchor = -1;
}

static void replace(void)
{
    char m[60];
    int n = 0, count = 0;
    if (!ui_input("Najít a nahradit", "Hledaný text:", needle, sizeof needle)) return;
    if (!ui_input_any("Najít a nahradit", "Nahradit za (může být prázdné):", swap, sizeof swap)) return;
    n = strlen(needle);
    int first = find_from(D->cur);
    if (first < 0) { ui_msg("Najít a nahradit", "Text nebyl nalezen.", false); return; }
    group(true);
    bool all = false;
    for (int p = first, left = D->len; p >= 0 && left >= 0;) {
        int r = 0;
        if (!all) {
            D->cur = p + n;
            D->anchor = p;
            draw();
            r = ui_ask("Najít a nahradit", "Nahradit označený text?", "Ano|Další|Vše|Konec", false);
            if (r < 0 || r == 3) break;
            all = r == 2;
        }
        int next = p + n;
        if (r != 1) { if (!doc_put(p, p + n, swap, strlen(swap))) break; next = D->cur; count++; }
        int q = find_from(next), step = q >= next ? q - next + n : D->len - next + q + n + 1;
        left -= step;                               /* kazde misto jen jednou */
        p = q;
    }
    group(false);
    D->anchor = -1;
    snprintf(m, sizeof m, "Nahrazeno: %d", count);
    ui_msg("Najít a nahradit", m, false);
}

static void go_line(void)
{
    char b[8] = "";
    if (!ui_input("Přejít na řádek", "Číslo řádku:", b, sizeof b)) return;
    const char *p = b;
    int n = parse_int(&p);
    if (n < 1) return;
    D->cur = line_pos(n);
    D->anchor = -1;
    D->want = 0;
}

/* ---- vyvojarske pomucky ---- */
static void lines(int *a, int *b)                   /* cele radky vyberu, b = konec posledniho bez \n */
{
    if (!selection(a, b)) *a = *b = D->cur;
    else if (*b > *a && D->t[*b - 1] == '\n') --*b;
    *a = bol(*a);
    *b = eol(*b);
}

static void change_lines(int (*f)(const char *l, int n, char *out))     /* prepise vybrane radky */
{
    int a, b, o = 0;
    bool sel = selection(&a, &b);
    int col = D->cur - bol(D->cur), old = eol(D->cur) - bol(D->cur);
    lines(&a, &b);
    if (b - a > TMAX / 2) return;
    for (int p = a; p <= b; p++) {
        int e = eol(p);
        o += f(D->t + p, e - p, io + o);
        p = e;
        if (p < b) io[o++] = '\n';
    }
    if (!doc_put(a, b, io, o)) return;
    if (sel) { D->anchor = a; D->cur = a + o; }
    else { col += (eol(a) - a) - old; D->cur = a + (col < 0 ? 0 : col > o ? o : col); }
}

static const char *cm_open, *cm_close;
static bool cm_off;
static int skip_ws(const char *l, int n) { int i = 0; while (i < n && (l[i] == ' ' || l[i] == '\t')) i++; return i; }

static int comment_line(const char *l, int n, char *out)
{
    int i = skip_ws(l, n), o = i, k = strlen(cm_open), c = strlen(cm_close);
    memcpy(out, l, i);
    if (i == n) return n;
    if (cm_off) {
        i += k;
        if (i < n && l[i] == ' ') i++;
        if (c && n - i >= c && !strncmp(l + n - c, cm_close, c)) { n -= c; if (n > i && l[n - 1] == ' ') n--; }
    } else { memcpy(out + o, cm_open, k); o += k; out[o++] = ' '; }
    memcpy(out + o, l + i, n - i);
    o += n - i;
    if (!cm_off && c) { out[o++] = ' '; memcpy(out + o, cm_close, c); o += c; }
    return o;
}

static void comment(void)
{
    int a, b, s;
    lines(&a, &b);
    switch (doc_lx(a + skip_ws(D->t + a, b - a), &s).lang) {
    case L_HTML: cm_open = "<!--"; cm_close = "-->"; break;
    case L_CSS: cm_open = "/*"; cm_close = "*/"; break;
    case L_JS: cm_open = "//"; cm_close = ""; break;
    default: cm_open = D->path[0] && is_runnable(D->path) && D->lang != L_KS ? "REM" : "#"; cm_close = "";
    }
    cm_off = true;                                  /* odkomentovat, jen kdyz jsou zakomentovane vsechny */
    for (int p = a; p <= b; p = eol(p) + 1) {
        int e = eol(p), i = p + skip_ws(D->t + p, e - p);
        if (i < e && strncmp(D->t + i, cm_open, strlen(cm_open))) cm_off = false;
    }
    change_lines(comment_line);
}

static int step(void) { return D->lang == L_KS || D->lang == L_TEXT ? 4 : 2; }
static int indent_line(const char *l, int n, char *out)
{
    int k = n ? step() : 0;
    memset(out, ' ', k);
    memcpy(out + k, l, n);
    return n + k;
}
static int unindent_line(const char *l, int n, char *out)
{
    int k = 0;
    if (n && l[0] == '\t') k = 1; else while (k < n && k < step() && l[k] == ' ') k++;
    memcpy(out, l + k, n - k);
    return n - k;
}

static void move_lines(bool down)
{
    int a, b, off;
    bool sel = selection(&a, &b);
    lines(&a, &b);
    if (down ? b >= D->len : !a) return;
    int from = down ? a : bol(a - 1), to = down ? eol(b + 1) : b, n = to - from, k = b - a, other = n - k - 1;
    off = D->cur - a;
    if (n > TMAX) return;
    if (down) { memcpy(io, D->t + b + 1, other); io[other] = '\n'; memcpy(io + other + 1, D->t + a, k); a = from + other + 1; }
    else { memcpy(io, D->t + a, k); io[k] = '\n'; memcpy(io + k + 1, D->t + from, other); a = from; }
    if (!doc_put(from, to, io, n)) return;
    if (sel) { D->anchor = a; D->cur = a + k; } else D->cur = a + off;
}

static void duplicate(void)
{
    int a, b, off;
    lines(&a, &b);
    off = D->cur - a;
    int n = b - a;
    if (n >= TMAX) return;
    io[0] = '\n';
    memcpy(io + 1, D->t + a, n);
    if (doc_put(b, b, io, n + 1)) D->cur = b + 1 + off;
}

static void check(void)
{
    char err[160], m[220];
    if (D->lang == L_TEXT) { ui_msg("Kontrola kódu", "Kontrola umí HTML, CSS, JavaScript a KalashScript.\nJazyk se pozná podle přípony souboru.", false); return; }
    int p = lang_check(D->t, D->len, D->lang, err, sizeof err);
    if (p < 0) {
        snprintf(m, sizeof m, "%s: žádná chyba nenalezena.", lang_name(D->lang));
        ui_msg("Kontrola kódu", m, false);
        return;
    }
    D->cur = p;
    D->anchor = -1;
    focus = F_EDIT;
    draw();
    snprintf(m, sizeof m, "Řádek %d: %s", line_no(p) + 1, err);
    ui_msg("Kontrola kódu", m, true);
}

static void format(void)
{
    if (D->lang == L_TEXT) { ui_msg("Zformátovat kód", "Umí HTML, CSS, JavaScript a KalashScript.\nJazyk se pozná podle přípony souboru.", false); return; }
    int n = lang_format(D->t, D->len, D->lang, io, TMAX);
    if (n < 0) { ui_msg("Zformátovat kód", "Výsledek by byl příliš velký.", true); return; }
    note = replace_text(0, D->len, io, n) ? "ZFORMÁTOVÁNO" : "BEZ ZMĚNY";
    note_attr = 0x2F;
}

/* text pod kurzorem se stejnym odsazenim dalsich radku; at = kam v nem dat kurzor, -1 = na konec */
static bool insert_block(int a, int b, const char *s, int n, int at)
{
    int l = bol(a), ws = skip_ws(D->t + l, a - l), o = 0, cur = -1;
    for (int i = 0; i < n && o + ws + 1 < TMAX; i++) {
        if (i == at) cur = o;
        io[o++] = s[i];
        if (s[i] == '\n' && i + 1 < n && s[i + 1] != '\n') { memcpy(io + o, D->t + l, ws); o += ws; }
    }
    if (at == n) cur = o;
    if (!doc_put(a, b, io, o)) return false;
    if (cur >= 0) D->cur = a + cur;
    return true;
}

/* zkratka pred kurzorem; tab = jen kdyz je to bezpecne poznat */
static bool expand(bool tab)
{
    static char out[32 * 1024];
    int start, at, b = D->cur, l = bol(b), a = b, deep = 0;
    Lx s = doc_lx(b, &start);
    if (s.lang == L_TEXT && !D->path[0]) s.lang = L_HTML;
    if (s.lang != L_HTML && s.lang != L_CSS) return false;
    if (s.lang == L_HTML && s.in != H_TEXT) return false;
    if (s.lang == L_CSS && (s.in == C_COMMENT || s.in == C_VAL || s.in == C_SEL)) return false;
    while (a > l) {                                 /* mezera a > jsou soucasti jen uvnitr [] a {} */
        char c = D->t[a - 1];
        if (c == ']' || c == '}') deep++;
        else if (c == '[' || c == '{') { if (!deep) break; deep--; }
        else if (!deep && (c == ' ' || c == '\t' || c == ';' || c == '<')) break;
        a--;
    }
    int tags = a;                                   /* za hotovou znackou: <li>a|  */
    if (a > l && D->t[a - 1] == '<') { while (tags < b && D->t[tags] != '>') tags++; a = tags < b ? tags + 1 : b; }
    if (a == b || (tab && skip_ws(D->t + l, a - l) != a - l && D->t[a - 1] != '>')) return false;
    int n = lang_expand(D->t + a, b - a, s.lang, out, sizeof out - 1, &at);
    return n > 0 && insert_block(a, b, out, n, at);
}

static void preview(void)                           /* slozka souboru pres HTTP server */
{
    static char served[PATHMAX];
    char dir[PATHMAX], url[80], m[260], ip[16];
    if (!D->path[0] || D->dirty) if (!save(false)) return;
    folder(dir);
    if (!web_running() || strcmp(served, dir)) {
        ui_status("PRACUJI", 0x4F);
        const char *e = web_start(dir, cfg.web_port, true, cfg.web_list, "");
        if (e) { ui_msg("Náhled v prohlížeči", e, true); return; }
        strlcpy(served, dir, sizeof served);
    }
    bool pc = web_pc_url(url, sizeof url);
    if (!pc) snprintf(url, sizeof url, cfg.web_port == 80 ? "http://%s/" : "http://%s:%d/", net_ipstr(net.ip, ip), cfg.web_port);
    snprintf(m, sizeof m, "Otevřete v prohlížeči%s:\n\n  %s%s\n\nPo každém uložení (F2) se stránka sama obnoví.\nServer zastaví příkaz SERVE /STOP.",
             pc ? " na PC" : "", url, D->lang == L_HTML ? base_name(D->path) : "");
    draw();
    ui_msg("Náhled v prohlížeči", m, false);
}

/* ---- okna ---- */
static bool opened;                                 /* terminal se prave otevrel */

static void term_open(void)
{
    if (th) return;
    th = SCR_H / 3;
    terms_place(&ts, 1, FOOT - th + 1, SCR_W - 2, th - 2);
    if (!ts.n) terms_new(&ts, NULL, false);
    opened = true;
}

/* aktivni terminal do slozky otevreneho souboru; kdo si v nem dal CD, zustane tam do dalsiho otevreni */
static void term_follow(void)
{
    char dir[PATHMAX];
    if (D->path[0]) { folder(dir); terms_go(&ts, dir, opened); }
    opened = false;
}

static void term_close(void)                        /* jen schovat, terminaly bezi dal */
{
    th = 0;
    ui_scroll_clear();
    if (focus == F_TERM) focus = F_EDIT;
}

static void set_focus(int f)
{
    if (focus != F_PANEL) lastwin = focus;
    focus = f;
    note = NULL;
    intel_hide();
}

static void next_window(void)                       /* Alt+T: editor, terminal, panel */
{
    int f = focus;
    do f = (f + 1) % 3; while ((f == F_TERM && !th) || (f == F_PANEL && !panel));
    set_focus(f);
}

static void new_term(void)
{
    if (!ts.n) terms_place(&ts, 1, FOOT - SCR_H / 3 + 1, SCR_W - 2, SCR_H / 3 - 2);
    if (!terms_new_ask(&ts)) return;
    term_open();
    set_focus(F_TERM);
}

static void close_tab(int win)
{
    if (win != F_TERM) { close_doc(); return; }
    terms_close(&ts);
    if (!ts.n) term_close();
}

static void rename_tab(int win)
{
    if (win == F_TERM && ts.n) { terms_rename(&ts); return; }
    char n[33];
    strlcpy(n, D->name, sizeof n);
    if (ui_input("Přejmenovat záložku", "Jméno záložky (soubor na disku se nezmění):", n, sizeof n)) strlcpy(D->name, n, sizeof D->name);
}

static bool script_failed(void) { return script_error_line && !script_stopped; }

static void run_pane(void)                          /* skript v terminalu dole */
{
    script_error_line = 0;
    term_open();
    draw();
    term_follow();
    terms_run(&ts, D->path);
}

static void run_file(bool full)
{
    if (D->lang == L_HTML || D->lang == L_CSS || D->lang == L_JS) { preview(); return; }
    if (!is_runnable(D->path)) { ui_msg("Spustit", "Spustit lze skripty .KS a .BAT.\nSoubory HTML, CSS a JS otevře F9 v prohlížeči.", true); return; }
    if (D->dirty && !save(false)) return;
    Doc *d = D;
    script_error_line = 0;
    if (full) shell_run_file(D->path); else run_pane();
    if (script_failed() && D == d) {       /* skocit na chybu */
        D->cur = line_pos(script_error_line);
        D->anchor = -1;
        D->want = 0;
        focus = F_EDIT;
    }
}

static bool read_only(void)
{
    if (D->ro) ui_msg("Editor", "Soubor je otevřený jen pro čtení.", false);
    return D->ro;
}

/* F2, F5: ulozit a s Autorunem i spustit; kurzor a okno zustanou, kde jsou */
static void save_key(bool as)
{
    static char err[32];
    if (read_only() || !save(as) || !cfg.autorun) return;
    if (D->lang == L_HTML) { if (!web_serves(D->path)) preview(); return; }     /* pak se stranka obnovuje sama */
    if (!is_runnable(D->path)) return;
    run_pane();
    if (!script_failed()) return;
    snprintf(err, sizeof err, "CHYBA, ŘÁDEK %d", script_error_line);
    note = err;
    note_attr = 0x4F;
}

static void docs_here(void)                         /* F6: dokumentace slova pod kurzorem */
{
    static const u8 book[] = { BOOK_HTML, BOOK_HTML, BOOK_CSS, BOOK_JS, BOOK_KS };
    int a = D->cur, b = D->cur, l = lang_here();
    bool dash = l == L_CSS || l == L_HTML;
    while (a > 0 && (wordch(D->t[a - 1]) || (dash && D->t[a - 1] == '-'))) a--;
    while (b < D->len && (wordch(D->t[b]) || (dash && D->t[b] == '-'))) b++;
    panel_doc(l == L_TEXT && D->path[0] && is_runnable(D->path) ? BOOK_KS : book[l]);
    doc_find(D->t + a, b - a);
    panel = true;
    set_focus(F_PANEL);
}

static void action(int a)
{
    switch (a) {
    case A_EDITOR: set_focus(F_EDIT); return;
    case A_WORD: {
        const char *w = panel_word();
        if (!w || read_only()) return;
        group(true);
        int x, y;
        if (!selection(&x, &y) && D->cur && wordch(D->t[D->cur - 1])) insert(" ", 1);
        insert(w, strlen(w));
        group(false);
        D->want = col_of(D->cur);
        return;
    }
    case A_EXAMPLE: {
        const char *s = doc_example(D->lang == L_KS);
        int n = strlen(s), l = bol(D->cur), e = eol(D->cur);
        if (!n || read_only()) return;
        group(true);
        D->anchor = -1;
        if (skip_ws(D->t + l, e - l) != e - l) {    /* radek neni prazdny: pod nej se stejnym odsazenim */
            int ws = skip_ws(D->t + l, e - l);
            io[0] = '\n';
            memcpy(io + 1, D->t + l, ws);
            if (!doc_put(e, e, io, ws + 1)) { group(false); return; }
        }
        insert_block(D->cur, D->cur, s, n, -1);
        group(false);
        D->want = col_of(D->cur);
        set_focus(F_EDIT);
        return;
    }
    case A_NEWED: if (new_doc()) set_focus(F_EDIT); return;
    case A_NEWTERM: new_term(); return;
    case A_OPEN: open_file(); set_focus(F_EDIT); return;
    case A_RENAME: rename_tab(lastwin); return;
    case A_CLOSETAB: close_tab(lastwin); return;
    case A_INTEL: cfg.intel = !cfg.intel; settings_editor(); return;
    case A_AUTORUN: cfg.autorun = !cfg.autorun; settings_editor(); return;
    case A_CHECK: check(); return;
    case A_PREVIEW: preview(); return;
    case A_GOTO: go_line(); set_focus(F_EDIT); return;
    }
    if (a == A_NONE || read_only()) return;
    if (a == A_FORMAT) format();
    else if (a == A_COMMENT) comment();
    else if (a == A_REPLACE) { set_focus(F_EDIT); replace(); }
    else if (a == A_EXPAND) {
        if (expand(false)) set_focus(F_EDIT);
        else ui_msg("Rozbalit zkratku", "Kurzor patří za zkratku, například:\n\n  !                    celá stránka\n  ul>li.bod*3>a        seznam s odkazy\n"
                    "  .karta>h2{Nadpis}+p  blok s nadpisem\n  m10-20  df  jcc      v CSS", false);
    }
    D->want = col_of(D->cur);
}

static void help(void)
{
    ui_msg("Nápověda editoru",
        "F2 uložit   F5 uložit jako   Ctrl+O otevřít   Ctrl+N nová záložka\n"
        "Ctrl+W zavřít záložku   Ctrl+Mezera, Ctrl+1 až 9 přepnout záložku\n"
        "Alt+T nebo Ctrl+Tab    další okno: editor, terminál, menu\n"
        "F6 dokumentace slova   F7 terminál   F8 menu   Ctrl+T nový terminál\n"
        "F9 spustit skript nebo náhled webu   Shift+F9 na celé obrazovce\n"
        "F3 hledat   F4 další   Ctrl+L nahradit   Ctrl+G na řádek\n"
        "Ctrl+Z zpět   Ctrl+R znovu   Ctrl+C / X / V schránka   Ctrl+A vše\n"
        "Ctrl+D zdvojit řádek   Ctrl+Y smazat řádek   Alt+\x18\x19 posunout řádek\n"
        "Ctrl+K komentář   Tab / Shift+Tab odsadit výběr\n"
        "Ctrl+B zkontrolovat   Ctrl+P zformátovat   Ctrl+E rozbalit zkratku\n"
        "Inteligence: Tab doplní, Ctrl+\x18\x19 vybere, Esc skryje\n"
        "Autorun (F8): každé uložení soubor hned spustí\n"
        "Myš: tažení označí text, dvojklik slovo, funguje i na záložky a menu\n"
        "F12 klávesnice CZ/US   F10 konec", false);
}

/* ---- klavesy ---- */
static bool navigate(int k)
{
    int base = k & ~(K_SHIFT | K_CTRL), old = D->cur, cur = old, len = D->len;
    const char *t = D->t;
    bool ctrl = k & K_CTRL, vertical = false;
    switch (base) {
    case KEY_LEFT:
        if (cur) cur--;
        if (ctrl) {
            while (cur && !wordch(t[cur])) cur--;
            while (cur && wordch(t[cur - 1])) cur--;
        }
        break;
    case KEY_RIGHT:
        if (ctrl) {
            while (cur < len && wordch(t[cur])) cur++;
            while (cur < len && !wordch(t[cur])) cur++;
        } else if (cur < len) cur++;
        break;
    case KEY_HOME: cur = ctrl ? 0 : bol(cur); break;
    case KEY_END:  cur = ctrl ? len : eol(cur); break;
    case KEY_UP: case KEY_DOWN: case KEY_PGUP: case KEY_PGDN: {
        int n = base == KEY_UP || base == KEY_DOWN ? 1 : ROWS - 1, p = bol(cur);
        vertical = true;
        for (; n; n--) {
            if (base == KEY_UP || base == KEY_PGUP) { if (!p) break; p = bol(p - 1); }
            else { int e = eol(p); if (e >= len) break; p = e + 1; }
        }
        cur = at_col(p, D->want);
        break;
    }
    default: return false;
    }
    if (k & K_SHIFT) { if (D->anchor < 0) D->anchor = old; }
    else D->anchor = -1;
    D->cur = cur;
    D->typing = false;
    if (!vertical) D->want = col_of(cur);
    return true;
}

static void type(int k)                             /* zapsat znak */
{
    int a, b;
    char c = k;
    bool sel = selection(&a, &b);
    if (D->ovr && !sel && D->cur < D->len && D->t[D->cur] != '\n' && k != '\n') { doc_put(D->cur, D->cur + 1, &c, 1); return; }
    if (sel || !intel_typed(k)) insert(&c, 1);
    intel_update();
}

static void edit_key(int k)
{
    int a, b;
    if (intel_active()) {
        if (k == KEY_ESC) { intel_hide(); return; }
        if (k == KEY_TAB) { intel_accept(); D->want = col_of(D->cur); return; }
        if (k == (KEY_UP | K_CTRL) || k == (KEY_DOWN | K_CTRL)) { intel_move(k == (KEY_UP | K_CTRL) ? -1 : 1); return; }
    }
    if (navigate(k)) { intel_hide(); return; }
    switch (k) {
    case KEY_ESC: leave(true); return;
    case KEY_F3: case CTRL('F'): intel_hide(); find(false); return;
    case KEY_F4: intel_hide(); find(true); return;
    case CTRL('G'): intel_hide(); action(A_GOTO); return;
    case CTRL('A'): intel_hide(); D->anchor = 0; D->cur = D->len; return;
    case CTRL('C'): case CTRL('X'):
        kbd_break = false;                          /* Ctrl+C tu znamena kopirovat */
        if (selection(&a, &b)) {
            memcpy(clip, D->t + a, cliplen = b - a);
            if (k == CTRL('X') && !read_only()) { doc_put(a, b, "", 0); intel_hide(); }
        }
        D->want = col_of(D->cur);
        return;
    }
    if (k == KEY_INS) { D->ovr = !D->ovr; return; }
    bool change = k == KEY_BS || k == KEY_DEL || k == KEY_ENTER || (k & ~K_SHIFT) == KEY_TAB || (k >= 32 && k < 256) || k == (KEY_UP | K_ALT) || k == (KEY_DOWN | K_ALT) ||
                  k == CTRL('Z') || k == CTRL('R') || k == CTRL('V') || k == CTRL('Y') || k == CTRL('D') || k == CTRL('K') || k == CTRL('E') || k == CTRL('P') || k == CTRL('L');
    if (!change || read_only()) return;
    bool sel = selection(&a, &b);
    if (k == KEY_BS && !sel && D->cur) {
        char c = D->t[D->cur - 1], n = D->cur < D->len ? D->t[D->cur] : 0;
        static const char op[] = "([{\"'`", cl[] = ")]}\"'`";
        const char *p = strchr(op, c);
        bool pair = cfg.intel && p && n && n == cl[p - op];     /* prazdna dvojice najednou */
        doc_put(D->cur - 1, D->cur + pair, "", 0);
        intel_update();
        D->want = col_of(D->cur);
        return;
    }
    if (k == KEY_ENTER) k = '\n';
    if (k == '\n' || (k >= 32 && k < 256 && k != 127)) { type(k); D->want = col_of(D->cur); return; }
    intel_hide();
    switch (k) {
    case CTRL('Z'): undo(false); break;
    case CTRL('R'): undo(true); break;
    case CTRL('V'): if (cliplen) insert(clip, cliplen); break;
    case CTRL('Y'): a = bol(D->cur); b = eol(D->cur); if (b < D->len) b++; doc_put(a, b, "", 0); break;
    case CTRL('D'): duplicate(); break;
    case CTRL('K'): comment(); break;
    case CTRL('E'): action(A_EXPAND); break;
    case CTRL('P'): format(); break;
    case CTRL('L'): replace(); break;
    case KEY_UP | K_ALT: case KEY_DOWN | K_ALT: move_lines(k == (KEY_DOWN | K_ALT)); break;
    case KEY_BS: case KEY_DEL:
        if (sel) doc_put(a, b, "", 0);
        else if (k == KEY_DEL && D->cur < D->len) doc_put(D->cur, D->cur + 1, "", 0);
        break;
    case KEY_TAB | K_SHIFT: change_lines(unindent_line); break;
    case KEY_TAB:
        if (sel && line_no(a) != line_no(b)) change_lines(indent_line);
        else if (sel || !expand(true)) insert("\t", 1);
        break;
    }
    D->want = col_of(D->cur);
}

/* klavesy spolecne vsem oknum */
static bool window_key(int k)
{
    switch (k) {
    case KEY_NEXTWIN: next_window(); return true;
    case KEY_F1: if (focus == F_TERM) return false; help(); return true;
    case KEY_F2: case CTRL('S'): save_key(false); return true;
    case KEY_F5: save_key(true); return true;
    case KEY_F6: if (focus == F_PANEL) { panel = false; set_focus(F_EDIT); ui_scroll_clear(); } else docs_here(); return true;
    case KEY_F7:
        if (th && focus == F_TERM) { term_close(); set_focus(F_EDIT); lastwin = F_EDIT; }
        else { term_open(); set_focus(F_TERM); }
        return true;
    case KEY_F8:
        if (focus == F_PANEL && panel_is_menu()) { panel = false; set_focus(F_EDIT); ui_scroll_clear(); }
        else { panel = true; panel_menu(); if (focus != F_PANEL) set_focus(F_PANEL); }
        return true;
    case KEY_F9: run_file(false); return true;
    case KEY_F9 | K_SHIFT: run_file(true); return true;
    case KEY_F10: case CTRL('Q'): leave(false); return true;
    case CTRL('N'): action(A_NEWED); return true;
    case CTRL('T'): new_term(); return true;
    case CTRL('W'): close_tab(focus == F_PANEL ? lastwin : focus); return true;
    case CTRL('O'): action(A_OPEN); return true;
    case CTRL('B'): check(); return true;
    }
    if (focus == F_TERM) return terms_key(&ts, k);
    if (k == KEY_NEXTTAB) { select_doc((curdoc + 1) % ndoc); return true; }
    if (k >= KEY_TAB1 && k < KEY_TAB1 + MAXDOC) { if (k - KEY_TAB1 < ndoc) select_doc(k - KEY_TAB1); return true; }
    return false;
}

static bool same_word(char a, char b) { return a != '\n' && b != '\n' && wordch(a) == wordch(b) && (a == ' ') == (b == ' '); }

static bool mouse(int k)                            /* false = klavesa to neni */
{
    static bool grab;                               /* tahne se vyber v textu */
    static int from;
    int x = mouse_x, y = mouse_y, i;
    if (k < KEY_CLICK || k > KEY_WHEELDN) return false;
    bool wheel = k == KEY_WHEELUP || k == KEY_WHEELDN, up = k == KEY_WHEELUP;
    if (k == KEY_DRAG && !grab) return true;
    if (!wheel && k != KEY_DRAG) {
        grab = false;
        if ((i = ui_tab_at(SC_ETABS, x, y)) >= 0) { set_focus(F_EDIT); select_doc(i); return true; }
        if (th && (i = ui_tab_at(SC_TTABS, x, y)) >= 0) { set_focus(F_TERM); terms_key(&ts, KEY_TAB1 + i); return true; }
    }
    if (th && y >= FOOT - th && k != KEY_DRAG) { if (!wheel && y < FOOT) set_focus(F_TERM); return true; }
    if (x >= SCR_W - panel_w() && k != KEY_DRAG) {
        if (!wheel && focus != F_PANEL) set_focus(F_PANEL);
        action(panel_mouse(k, y - TOP - 1));
        return true;
    }
    int ln = line_no(D->cur), last = line_no(D->len);
    if (wheel) {                                    /* posune se text i kurzor, ten tak zustane videt */
        int n = up ? (D->top < 3 ? D->top : 3) : (last - D->top < 3 ? last - D->top : 3), to = ln;
        if (!n) return true;
        D->top += up ? -n : n;
        if (to < D->top) to = D->top;
        if (to >= D->top + ROWS) to = D->top + ROWS - 1;
        if (to != ln) { D->cur = at_col(line_pos(to + 1), D->want); D->anchor = -1; }
        intel_hide();
        return true;
    }
    if (k != KEY_DRAG && (y <= TOP || y > TOP + ROWS || x < 1 || x > cols())) { if (y >= TOP && y < FOOT) set_focus(F_EDIT); return true; }
    int row = D->top + y - TOP - 1, col = D->left + x - 1;
    int p = at_col(line_pos((row < 0 ? 0 : row > last ? last : row) + 1), col < 0 ? 0 : col);
    if (k == KEY_DRAG) { D->anchor = from; D->cur = p; }
    else {
        set_focus(F_EDIT);
        D->anchor = -1;
        D->cur = from = p;
        grab = true;
        if (k == KEY_DBLCLICK && p < D->len && D->t[p] != '\n') {      /* cele slovo */
            int a = p, b = p + 1;
            while (a > 0 && same_word(D->t[a - 1], D->t[p])) a--;
            while (b < D->len && same_word(D->t[b], D->t[p])) b++;
            D->anchor = from = a;
            D->cur = b;
        }
    }
    D->typing = false;
    D->want = col_of(D->cur);
    return true;
}

int edit_count(void) { return ndoc; }

/* neulozeny text jde do relace cely, ulozeny se znovu precte z disku */
static void ses_doc(Ses *s, bool *gone)
{
    char path[PATHMAX], name[33];
    Doc *d = D;
    strlcpy(path, d->path, sizeof path);
    strlcpy(name, d->name, sizeof name);
    ses_str(s, path, sizeof path);
    ses_str(s, name, sizeof name);
    int len = ses_int(s, d->len, 0, TMAX), draft = ses_int(s, d->dirty, 0, 1), crlf = ses_int(s, d->crlf, 0, 1);
    if (s->load && path[0] && !draft) *gone = load(path, len > 0) != 0;
    if (s->load && path[0]) set_path(path);
    if (draft) {
        d->len = ses_blob(s, d->t, d->len, TMAX);
        d->t[d->len] = 0;
        if (s->load) { d->crlf = crlf; d->dirty = true; d->usaved = -1; }
    }
    strlcpy(d->name, name, sizeof d->name);
    d->ovr = ses_int(s, d->ovr, 0, 1);
    d->ro = ses_int(s, d->ro, 0, 1);
    d->cur = ses_int(s, d->cur, 0, d->len);
    d->anchor = ses_int(s, d->anchor, -1, d->len);
    d->top = ses_int(s, d->top, 0, TMAX);
    d->left = ses_int(s, d->left, 0, TMAX);
    d->want = ses_int(s, d->want, 0, TMAX);
    if (s->load && d->top > line_no(d->len)) d->top = 0;            /* soubor se mezitim zkratil */
}

void edit_session(Ses *s, char *lost, int size)
{
    int n = ses_int(s, ndoc, 0, MAXDOC), cur = ses_int(s, curdoc, 0, MAXDOC - 1), was = curdoc, orig = cur;
    bool first = true;
    if (s->load) { for (int i = 0; i < MAXDOC; i++) docs[i].used = false; ndoc = 0; }
    for (int i = 0; i < n && !s->bad; i++) {
        bool gone = false;
        if (s->load) { ord[ndoc] = ndoc; D = &docs[ndoc++]; reset(); }
        else D = doc_at(i);
        ses_doc(s, &gone);
        if (!gone) continue;                        /* soubor uz na disku neni */
        snprintf(lost + strlen(lost), size - strlen(lost), "%s%pP\n", first ? "Tyto soubory nejdou otevřít, asi už na disku nejsou:\n" : "", D->path);
        first = false;
        D->used = false;
        ndoc--;
        if (orig > i) cur--;
    }
    if (s->load && !ndoc) { ndoc = 1; ord[0] = 0; D = docs; reset(); }
    select_doc(!s->load ? was : cur < ndoc ? cur : ndoc - 1);
    th = ses_int(s, th > 0, 0, 1) ? s->load ? SCR_H / 3 : th : 0;
    panel = ses_int(s, panel, 0, 1);
    focus = ses_int(s, focus, F_EDIT, F_PANEL);
    lastwin = ses_int(s, lastwin, F_EDIT, F_TERM);
    ses_str(s, needle, sizeof needle);
    ses_str(s, swap, sizeof swap);
    cliplen = s->load || cliplen <= CLIP_KEEP ? ses_blob(s, clip, cliplen, CLIP_KEEP) : (ses_blob(s, clip, 0, 0), cliplen);
    panel_session(s);
    terms_session(s, &ts, SCR_W - 2);
    if (!ts.n) th = 0;
    if ((focus == F_TERM && !th) || (focus == F_PANEL && !panel)) focus = F_EDIT;
}

/* true = editor uz bezi (treba EDIT z jeho terminalu), soubor se otevrel jako dalsi zalozka */
bool edit_run(const char *path, bool readonly)
{
    static Screen saved;
    if (active) { if (open_doc(path, readonly, false, true)) focus = F_EDIT; return true; }
    active = true;
    ui_full(&saved);
    bool back = session_resuming();                 /* stav uz nacetla edit_session() */
    if (!back) {
        ndoc = curdoc = th = 0;
        for (int i = 0; i < MAXDOC; i++) docs[i].used = false;
        D = docs;
        memset(&ts, 0, sizeof ts);
        panel = false;
        focus = lastwin = F_EDIT;
    } else if (ts.n) terms_place(&ts, 1, FOOT - SCR_H / 3 + 1, SCR_W - 2, SCR_H / 3 - 2);
    ts.mode = RL_PANE;
    ts.state = term_state;
    ts.slot = SC_TTABS;
    quit = false;
    note = NULL;
    intel_hide();
    v_fill(0, 1, SCR_W, SCR_H - 1, ' ', 0x17);
    if (back || open_doc(path, readonly, false, false)) {
        session_push('E');
        ui_bar = 1;                                 /* napoveda klaves je nahore */
        kbd_full = true;
        draw();
        session_next();
        while (!quit) {
            draw();
            int k;
            if (focus == F_TERM) {
                term_follow();
                k = terms_step(&ts);
                note = NULL;
                if (k == KEY_ESC) set_focus(F_EDIT);
                else if (k && !mouse(k)) window_key(k);
                continue;
            }
            k = getkey_mouse();
            note = NULL;
            if (mouse(k) || window_key(k)) continue;
            if (focus == F_PANEL) action(panel_key(k)); else edit_key(k);
        }
        session_pop();
    }
    while (ts.n) terms_close(&ts);
    v_cursor_block(false);
    ui_full_end(&saved);
    active = false;
    kbd_break = false;
    return false;
}
