/* Terminaly v zalozkach: kazdy ma svuj obraz, historii, adresar a rozepsany radek.
 * Pouziva je hlavni obrazovka (shell.c) i okno pod editorem (edit.c). */
#include "kernel.h"

#define KS_BASE 0x4F                                /* KalashScript je cerveny */

Term *terms_cur(TermSet *s) { return &s->t[s->ord[s->cur]]; }

static void blank(TermSet *s, Term *t, int from, int rows)
{
    for (int i = from * s->w; i < (from + rows) * s->w; i++) t->cell[i] = t->base << 8 | ' ';
}

void terms_place(TermSet *s, int x, int y, int w, int h)
{
    for (int i = 0; i < s->n && h != s->h; i++) {
        Term *t = &s->t[s->ord[i]];
        int up = t->y - (h - 1);                    /* radky, ktere se uz nevejdou, do historie */
        for (int r = 0; r < up; r++) {
            ScrollBack *b = &t->back;
            memcpy(b->line[b->head], t->cell + r * w, w * 2);
            b->head = (b->head + 1) % SB_LINES;
            if (b->n < SB_LINES) b->n++;
        }
        if (up > 0) { memmove(t->cell, t->cell + up * w, h * w * 2); t->y -= up; }
        if (h > s->h) blank(s, t, s->h, h - s->h);
    }
    s->x = x; s->y = y; s->w = w; s->h = h;
}

static TermSet *live[12];                            /* terminaly prave v praci, NULL = prekryte programem */
static int nlive;

void terms_sync(void) { if (nlive && live[nlive - 1]) terms_adopt(live[nlive - 1]); }
void terms_cover(bool on)
{
    if (on) { terms_sync(); live[nlive++] = NULL; } else nlive--;
}

static void enter(TermSet *s)
{
    live[nlive++] = s;
    Term *t = terms_cur(s);
    Ent e;
    TermCtx c = { t->x, s->y + t->y, s->y, s->y + s->h - 1, s->x, s->w, t->base, &t->back };
    term_get(&s->outer);
    strlcpy(s->cwd, fs_cwd, PATHMAX);
    term_set(&c);
    if (t->cwd[1] && fs_stat(t->cwd, &e)) strlcpy(t->cwd, "\\", PATHMAX);     /* adresar mezitim zmizel */
    strlcpy(fs_cwd, t->cwd, PATHMAX);
}

void terms_adopt(TermSet *s)
{
    Term *t = terms_cur(s);
    t->x = term_x;
    t->y = term_y - s->y;
    t->base = term_base;                            /* prikaz COLOR */
    strlcpy(t->cwd, fs_cwd, PATHMAX);
    v_read(s->x, s->y, s->w, s->h, t->cell);
}

static void leave(TermSet *s)
{
    terms_adopt(s);
    nlive--;
    term_set(&s->outer);
    strlcpy(fs_cwd, s->cwd, PATHMAX);
}

/* vypise vyzvu, pokud uz na ni nekdo nepise */
static void ready(Term *t)
{
    if (t->line.open) return;
    if (t->more[0]) kprintf(">> ");
    else if (t->ks) {
        if (term_x) term_putc('\n');
        term_color((term_base & 0xF0) | 0x0E);
        kprintf("KS C:%s>", fs_cwd);
        term_color(term_base);
    } else shell_prompt();
    line_open(&t->line);
}

int terms_new(TermSet *s, const char *name, bool ks)
{
    int i = 0;
    if (s->n == MAXTERM) return -1;
    while (s->t[i].used) i++;
    Term *t = &s->t[i];
    Repl *r = ks ? repl_new() : NULL;
    if (ks && !r) return -2;
    memset(t, 0, sizeof *t);
    t->used = true;
    t->ks = ks;
    t->repl = r;
    t->base = ks ? KS_BASE : cfg.color;
    strlcpy(t->cwd, s->n ? terms_cur(s)->cwd : fs_cwd, PATHMAX);        /* tam, kde je ten aktivni */
    strlcpy(t->home, t->cwd, PATHMAX);
    if (name) strlcpy(t->name, name, sizeof t->name);
    else snprintf(t->name, sizeof t->name, ks ? "KScript %d" : "Terminál %d", s->n + 1);
    blank(s, t, 0, s->h);
    s->ord[s->cur = s->n++] = i;
    if (ks) {
        for (int k = 0; k < s->w * s->h; k++) t->cell[k] = t->base << 8 | ' ';
        const char *m = "KalashScript " OS_VER "  -  výrazy a příkazy, proměnné zůstávají. RUN = přehled funkcí";
        for (int k = 0; m[k] && k < s->w; k++) t->cell[k] = 0x4E00 | (u8)m[k];
        t->y = 1;
    }
    return s->cur;
}

bool terms_new_ask(TermSet *s)
{
    static const char *kind[] = { "Příkazový řádek (černý)", "KalashScript (červený)" };
    char name[33];
    if (s->n == MAXTERM) { ui_msg("Nový terminál", "Terminálů může být nejvýš 5.", false); return false; }
    int k = ui_menu("Nový terminál", kind, 2, 0);
    if (k < 0) return false;
    snprintf(name, sizeof name, k ? "KScript %d" : "Terminál %d", s->n + 1);
    if (!ui_input("Nový terminál", "Jméno záložky:", name, sizeof name)) return false;
    int r = terms_new(s, name, k);
    if (r == -2) ui_msg("Nový terminál", "Terminálů KalashScript může být dohromady nejvýš 5.", true);
    return r >= 0;
}

bool terms_rename(TermSet *s)
{
    Term *t = terms_cur(s);
    char name[33];
    strlcpy(name, t->name, sizeof name);
    if (!ui_input("Přejmenovat terminál", "Jméno záložky:", name, sizeof name)) return false;
    strlcpy(t->name, name, sizeof t->name);
    return true;
}

void terms_close(TermSet *s)
{
    Term *t = terms_cur(s);
    repl_free(t->repl);
    t->repl = NULL;
    t->used = false;
    for (int i = s->cur; i < s->n - 1; i++) s->ord[i] = s->ord[i + 1];
    s->n--;
    if (s->cur >= s->n) s->cur = s->n ? s->n - 1 : 0;
}

bool terms_key(TermSet *s, int k)
{
    if (k == KEY_NEXTTAB) s->cur = (s->cur + 1) % s->n;
    else if (k >= KEY_TAB1 && k < KEY_TAB1 + 9) { if (k - KEY_TAB1 < s->n) s->cur = k - KEY_TAB1; }
    else return false;
    return true;
}

void terms_tabs(TermSet *s, int x, int y, int w, u8 attr, u8 on)
{
    const char *n[MAXTERM];
    for (int i = 0; i < s->n; i++) n[i] = s->t[s->ord[i]].name;
    ui_tabs(s->slot, x, y, w, n, s->n, s->cur, attr, on);
}

void terms_draw(TermSet *s) { v_write(s->x, s->y, s->w, s->h, terms_cur(s)->cell); }

/* kolik slozenych, hranatych a kulatych zavorek zustalo otevrenych */
static int nesting(const char *p)
{
    int n = 0;
    for (; *p; p++) {
        if (*p == '#' || (*p == '/' && p[1] == '/')) { while (p[1] && p[1] != '\n') p++; }
        else if (*p == '"' || *p == '\'') {
            char q = *p++;
            while (*p && *p != q && *p != '\n') p += *p == '\\' && q == '"' && p[1] ? 2 : 1;
            if (!*p) break;
        } else if (strchr("([{", *p)) n++;
        else if (strchr(")]}", *p)) n--;
    }
    return n;
}

static TermSet *running;
static void waiting(bool on) { running->state(on ? 2 : 1); }

static void begin_run(TermSet *s)
{
    if (s->state) s->state(1);
    running = s;
    if (s->mode == RL_PANE && s->state) key_wait_hook = waiting;    /* input() a key() = klavesnice patri programu */
}

static void end_run(void)
{
    key_wait_hook = NULL;
    if (term_x) term_putc('\n');
}

static void run_line(TermSet *s, Term *t)
{
    char *l = t->line.b;
    if (!t->ks || (!t->more[0] && shell_is_command(l))) {
        begin_run(s);
        shell_exec_line(l);
        end_run();
        return;
    }
    int n = strlen(t->more);
    if (n + strlen(l) + 2 > sizeof t->more) { kerr("Příkaz je příliš dlouhý, uložte ho jako skript .KS\n"); t->more[0] = 0; return; }
    snprintf(t->more + n, sizeof t->more - n, "%s\n", l);
    if (l[0] && nesting(t->more) > 0) return;       /* blok pokracuje, prazdny radek ho ukonci */
    begin_run(s);
    repl_run(t->repl, t->more);
    end_run();
    t->more[0] = 0;
}

/* presune aktivni terminal do slozky; prazdnou vyzvu prepise na miste, rozepsany prikaz necha byt */
void terms_go(TermSet *s, const char *dir, bool force)
{
    Term *t = terms_cur(s);
    Ent e;
    if (!strcmp(t->home, dir) || (!force && strcmp(t->home, t->cwd))) return;
    if (t->more[0] || (t->line.open && t->line.l.len)) return;
    if (dir[1] && (fs_stat(dir, &e) || !(e.attr & A_DIR))) return;          /* soubor v nove, jeste neulozene slozce */
    bool prompt = t->line.open;
    enter(s);
    strlcpy(t->home, dir, PATHMAX);
    if (prompt) {
        int n = strlen(fs_cwd) + (t->ks ? 6 : 3), up = n / s->w;            /* "KS C:\...>" muze mit vic radku */
        if (n % s->w > s->w - 24) up++;             /* line_open zacal na dalsim */
        if (up > term_y - s->y) up = term_y - s->y;
        term_y -= up;
        term_x = 0;
        v_fill(s->x, term_y, s->w, up + 1, ' ', t->base);
        t->line.open = false;
    }
    strlcpy(fs_cwd, dir, PATHMAX);
    if (prompt) ready(t);
    leave(s);
}

int terms_step(TermSet *s)
{
    Term *t = terms_cur(s);
    bool full = kbd_full;
    kbd_full = false;
    enter(s);
    ready(t);
    if (s->state) s->state(0);
    int r = line_edit(&t->line, s->mode);
    if (r == 1) run_line(s, t);
    else if (r <= 2) t->more[0] = 0;
    if (r <= 2) {
        r = 0;
        kbd_break = false;
        ready(t);
    }
    leave(s);
    kbd_full = full;
    return r;
}

void terms_inside(TermSet *s, void (*f)(void))
{
    enter(s);
    f();
    leave(s);
}

/* ---- relace ---- */
#define KEEP_LINES 200                              /* radku historie, ktere se ukladaji */
static void ses_row(Ses *s, u16 *c, int w, u16 blank)       /* bez prazdneho konce radku */
{
    int n = w;
    while (n && c[n - 1] == blank) n--;
    n = ses_blob(s, c, n * 2, w * 2) / 2;
    if (s->load) for (; n < w; n++) c[n] = blank;
}

static void ses_term(Ses *s, Term *t, int ow, int oh, int w)
{
    static u16 row[MAX_W];
    t->ks = ses_int(s, t->ks, 0, 1);
    ses_str(s, t->name, sizeof t->name);
    ses_str(s, t->cwd, PATHMAX);
    ses_str(s, t->home, PATHMAX);
    ses_str(s, t->more, sizeof t->more);
    t->base = ses_int(s, t->base, 0, 255);
    t->x = ses_int(s, t->x, 0, w - 1);
    t->y = ses_int(s, t->y, 0, oh - 1);
    u16 blank = t->base << 8 | ' ';
    for (int r = 0; r < oh; r++) {                  /* pri jinem rozliseni se radky zkrati nebo doplni */
        if (!s->load) { ses_row(s, t->cell + r * ow, ow, blank); continue; }
        ses_row(s, row, ow, blank);
        for (int i = 0; i < w; i++) t->cell[r * w + i] = i < ow ? row[i] : blank;
    }
    int n = ses_int(s, t->back.n < KEEP_LINES ? t->back.n : KEEP_LINES, 0, KEEP_LINES);
    for (int i = 0; i < n; i++) {
        u16 *l = t->back.line[s->load ? i : (t->back.head - n + i + SB_LINES) % SB_LINES];
        ses_row(s, l, ow, blank);
        if (s->load) for (int k = ow; k < w; k++) l[k] = blank;
    }
    if (s->load) t->back.n = t->back.head = n;
    Line *l = &t->line;
    int open = ses_int(s, l->open, 0, 1), pos = ses_int(s, l->l.pos, 0, LINE - 1), x = ses_int(s, l->x, 0, MAX_W);
    ses_str(s, l->b, LINE);
    if (s->load) {
        line_init(l);
        l->open = open && w >= ow;
        l->x = x;
        l->l.pos = pos < l->l.len ? pos : l->l.len;
    }
}

void terms_session(Ses *s, TermSet *t, int w)
{
    int n = ses_int(s, t->n, 0, MAXTERM), cur = ses_int(s, t->cur, 0, MAXTERM - 1);
    int ow = ses_int(s, t->w, 0, MAX_W), oh = ses_int(s, t->h, 0, MAX_H);
    if (s->load) {
        while (t->n) terms_close(t);
        t->w = w;
        t->h = oh;
    }
    for (int i = 0; i < n && !s->bad; i++) {
        if (s->load) { memset(&t->t[i], 0, sizeof t->t[i]); t->ord[i] = i; t->t[i].used = true; t->n++; }
        Term *m = &t->t[t->ord[i]];
        ses_term(s, m, ow, oh, w);
        if (!m->ks) continue;
        if (s->load && !(m->repl = repl_new())) { s->bad = true; break; }
        repl_session(s, m->repl);
    }
    t->cur = cur < t->n ? cur : 0;
}

void terms_run(TermSet *s, const char *path)
{
    Term *t = terms_cur(s);
    char line[PATHMAX + 4], rel[PATHMAX * 2];
    bool full = kbd_full;
    kbd_full = false;
    enter(s);
    ready(t);
    if (t->line.l.len || t->more[0]) {              /* rozepsany prikaz nechat byt a zacit na novem radku */
        term_putc('\n');
        t->line.open = false;
        t->more[0] = 0;
        ready(t);
    }
    fs_relpath(path, rel, sizeof rel);
    kprintf("%s\n", rel);
    t->line.open = false;
    snprintf(line, sizeof line, "C:%s", path);
    begin_run(s);
    shell_exec_line(line);
    end_run();
    ready(t);
    if (s->state) s->state(0);
    v_cursor_show(false);
    leave(s);
    kbd_full = full;
}
