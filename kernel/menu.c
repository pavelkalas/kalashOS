/* Panel vpravo v editoru (F8): nabidka, slovniky a dokumentace */
#include "edit.h"

enum { P_MENU, P_WORDS, P_DOC };
static int panel, row, first;                       /* co je videt, vybrany radek nabidky a posun */
static int list, wsel, wtop;                        /* slovnik, vybrane slovo mezi vyhovujicimi, posun */
static char filter[24];

/* prvni cisla jsou panely, od 100 akce editoru; cara = oddelovac */
enum { G_WORDS = 1, G_DOC = 10, G_ACT = 100 };
static const struct { int go; const char *text, *key; } items[] = {
    { G_WORDS, "Slova", "" },
    { G_DOC + BOOK_HTML, "HTML Docs", "F6" }, { G_DOC + BOOK_CSS, "CSS Docs", "F6" }, { G_DOC + BOOK_JS, "JS Docs", "F6" },
    { G_DOC + BOOK_KS, "KalashScript Docs", "F6" }, { G_DOC + BOOK_SNIP, "Šablony", "" }, { 0, NULL, NULL },
    { G_ACT + A_NEWED, "Nový editor", "Ctrl+N" }, { G_ACT + A_NEWTERM, "Nový terminál", "Ctrl+T" },
    { G_ACT + A_OPEN, "Otevřít soubor", "Ctrl+O" }, { G_ACT + A_RENAME, "Přejmenovat záložku", "" },
    { G_ACT + A_CLOSETAB, "Zavřít záložku", "Ctrl+W" }, { 0, NULL, NULL },
    { G_ACT + A_INTEL, "Inteligence", NULL }, { G_ACT + A_AUTORUN, "Autorun", NULL },
    { G_ACT + A_CHECK, "Zkontrolovat kód", "Ctrl+B" }, { G_ACT + A_FORMAT, "Zformátovat kód", "Ctrl+P" },
    { G_ACT + A_COMMENT, "Zakomentovat řádky", "Ctrl+K" }, { G_ACT + A_EXPAND, "Rozbalit zkratku", "Ctrl+E" },
    { G_ACT + A_REPLACE, "Najít a nahradit", "Ctrl+L" }, { G_ACT + A_GOTO, "Přejít na řádek", "Ctrl+G" },
    { G_ACT + A_PREVIEW, "Náhled v prohlížeči", "F9" },
};
#define NITEM ((int)(sizeof items / sizeof *items))

void panel_menu(void) { panel = P_MENU; ui_scroll_clear(); }
void panel_doc(int book) { panel = P_DOC; doc_open(book); ui_scroll_clear(); }
bool panel_is_menu(void) { return panel == P_MENU; }
const char *panel_title(void) { return panel == P_MENU ? "Menu" : panel == P_WORDS ? "Slova" : doc_title(); }

const char *panel_hint(void)
{
    if (panel == P_MENU) return "\x18\x19 Výběr|Enter Potvrdit|Alt+T Okno|Esc Do editoru|F8 Zavřít";
    if (panel == P_WORDS) return "\x18\x19 Výběr|\x1b\x1a Slovník|Enter Vložit|Alt+T Okno|Esc Menu";
    return "\x18\x19 Výběr|\x1b\x1a Skupina|Enter Vložit příklad|Alt+T Okno|Esc Menu";
}

/* ---- slova ---- */
static bool fits(const char *w)
{
    for (int i = 0; filter[i]; i++) if (!w[i] || fold(w[i]) != fold(filter[i])) return false;
    return true;
}

static int found(void)
{
    int n = 0;
    for (int i = 0; i < words_count(list); i++) n += fits(words_get(list, i));
    return n;
}

const char *panel_word(void)
{
    int k = wsel;
    for (int i = 0; i < words_count(list); i++) if (fits(words_get(list, i)) && !k--) return words_get(list, i);
    return NULL;
}

static void draw_words(int x, int y, int w, int h, bool focus)
{
    char b[60], num[16];
    int n = words_lists(), total, rows = h - 4;
    v_fill(x, y, w, h, ' ', 0x07);
    if (!n) { v_text(x + 1, y + 1, "Slovníky nejsou na disku.", 0x0C, BL_NONE); return; }
    if (list >= n) list = 0;
    total = found();
    v_put(x + 1, y, 0x11, 0x0E, BL_NONE);
    int e = v_text(x + 3, y, words_title(list), 0x0F, BL_NONE);
    v_put(e + 1, y, 0x10, 0x0E, BL_NONE);
    snprintf(b, sizeof b, "%s slov", fmt_num(total, num));
    v_text(x + w - 1 - strlen(b), y, b, 0x08, BL_NONE);
    e = v_text(x + 1, y + 1, "Začíná na: ", 0x07, BL_NONE);
    e = v_text(e, y + 1, filter, 0x0F, BL_NONE);
    if (focus) v_put(e, y + 1, '_', 0x0F, BL_HIDE);
    v_fill(x, y + 2, w, 1, '─', 0x08);
    if (wsel >= total) wsel = total ? total - 1 : 0;
    if (wsel < wtop) wtop = wsel;
    if (wsel >= wtop + rows) wtop = wsel - rows + 1;
    for (int i = 0, k = 0; i < words_count(list) && k < wtop + rows; i++) {
        const char *s = words_get(list, i);
        if (!fits(s)) continue;
        if (k >= wtop) {
            u8 a = k != wsel ? 0x07 : focus ? 0x30 : 0x70;
            v_fill(x, y + 3 + k - wtop, w, 1, ' ', a);
            for (int j = 0; s[j] && j < w - 4; j++) v_put(x + 3 + j, y + 3 + k - wtop, s[j], a, BL_NONE);
            if (k == wsel && focus) v_put(x + 1, y + 3 + k - wtop, 0x10, a, BL_HIDE);
        }
        k++;
    }
    v_text(x + 1, y + h - 1, w > 40 ? "Pište začátek slova, Enter ho vloží" : "Enter = vložit", 0x08, BL_NONE);
}

static int key_words(int k)
{
    int n = strlen(filter), page = 10, lists = words_lists();
    switch (k) {
    case KEY_ESC: if (n) { filter[0] = 0; wsel = 0; } else panel_menu(); break;
    case KEY_UP: if (wsel) wsel--; break;
    case KEY_DOWN: wsel++; break;                   /* konec hlida kresleni */
    case KEY_PGUP: wsel = wsel > page ? wsel - page : 0; break;
    case KEY_PGDN: wsel += page; break;
    case KEY_HOME: wsel = 0; break;
    case KEY_END: wsel = words_count(list); break;
    case KEY_LEFT: case KEY_RIGHT:
        if (lists) list = (list + (k == KEY_LEFT ? lists - 1 : 1)) % lists;
        wsel = wtop = 0;
        break;
    case KEY_BS: if (n) filter[n - 1] = 0; wsel = 0; break;
    case KEY_ENTER: return panel_word() ? A_WORD : A_NONE;
    default:
        if (k > 32 && k < 256 && n < (int)sizeof filter - 1) { filter[n] = k; filter[n + 1] = 0; wsel = 0; }
    }
    return A_NONE;
}

/* ---- nabidka ---- */
static void draw_menu(int x, int y, int w, int h, bool focus)
{
    v_fill(x, y, w, h, ' ', 0x07);
    if (row < first) first = row;
    if (row >= first + h) first = row - h + 1;
    if (first && first + h > NITEM) first = NITEM > h ? NITEM - h : 0;
    for (int r = 0; r < h && first + r < NITEM; r++) {
        int i = first + r;
        if (!items[i].go) { v_fill(x + 1, y + r, w - 2, 1, '─', 0x08); continue; }
        u8 a = i != row ? 0x07 : focus ? 0x30 : 0x70;
        const char *key = items[i].key;
        u8 ka = i == row ? a : 0x08;
        if (!key) {                                 /* prepinac */
            bool on = items[i].go == G_ACT + A_INTEL ? cfg.intel : cfg.autorun;
            key = on ? "ZAPNUTO" : "VYPNUTO";
            if (i != row) ka = on ? 0x0A : 0x0C;
        }
        v_fill(x, y + r, w, 1, ' ', a);
        if (i == row && focus) v_put(x + 1, y + r, 0x10, a, BL_HIDE);
        v_text(x + 3, y + r, items[i].text, a, BL_NONE);
        v_text(x + w - 2 - strlen(key), y + r, key, ka, BL_NONE);
    }
    if (first) v_put(x + w - 1, y, 0x18, 0x0E, BL_NONE);
    if (first + h < NITEM) v_put(x + w - 1, y + h - 1, 0x19, 0x0E, BL_NONE);
}

static int key_menu(int k)
{
    int d = 0;
    switch (k) {
    case KEY_UP: d = NITEM - 1; break;
    case KEY_DOWN: d = 1; break;
    case KEY_HOME: case KEY_PGUP: row = 0; break;
    case KEY_END: case KEY_PGDN: row = NITEM - 1; break;
    case KEY_ESC: return A_EDITOR;
    case KEY_ENTER: {
        int go = items[row].go;
        if (go >= G_ACT) return go - G_ACT;
        if (go >= G_DOC) panel_doc(go - G_DOC);
        else { panel = P_WORDS; filter[0] = 0; wsel = wtop = 0; }
        ui_scroll_clear();
        break;
    }
    default:
        for (int i = 1; k > 32 && k < 256 && i <= NITEM; i++) {     /* prvni pismeno */
            int r = (row + i) % NITEM;
            if (items[r].go && fold(items[r].text[0]) == fold(k)) { row = r; break; }
        }
    }
    if (d) do row = (row + d) % NITEM; while (!items[row].go);
    return A_NONE;
}

void panel_draw(int x, int y, int w, int h, bool focus)
{
    if (panel == P_MENU) draw_menu(x, y, w, h, focus);
    else if (panel == P_WORDS) draw_words(x, y, w, h, focus);
    else doc_draw(x, y, w, h, focus);
}

int panel_key(int k)
{
    if (panel == P_MENU) return key_menu(k);
    if (panel == P_WORDS) return key_words(k);
    if (k == KEY_ESC) panel_menu();
    else if (k == KEY_ENTER) return A_EXAMPLE;
    else doc_key(k);
    return A_NONE;
}

int panel_mouse(int k, int r)                       /* r = radek uvnitr panelu */
{
    if (k == KEY_WHEELUP || k == KEY_WHEELDN) return panel_key(k == KEY_WHEELUP ? KEY_UP : KEY_DOWN);
    if (panel == P_MENU) {
        if (r < 0 || first + r >= NITEM || !items[first + r].go) return A_NONE;
        row = first + r;
        return key_menu(KEY_ENTER);
    }
    if (panel == P_DOC) { doc_click(r); return k == KEY_DBLCLICK ? A_EXAMPLE : A_NONE; }
    if (r < 3 || wtop + r - 3 >= found()) return A_NONE;
    wsel = wtop + r - 3;
    return k == KEY_DBLCLICK ? A_WORD : A_NONE;
}

void panel_session(Ses *s)
{
    panel = ses_int(s, panel, P_MENU, P_DOC);
    row = ses_int(s, row, 0, NITEM - 1);
    first = ses_int(s, first, 0, NITEM - 1);
    list = ses_int(s, list, 0, 99);
    wsel = ses_int(s, wsel, 0, 1 << 20);
    wtop = ses_int(s, wtop, 0, 1 << 20);
    ses_str(s, filter, sizeof filter);
    if (!items[row].go) row = 0;
    doc_session(s);
}
