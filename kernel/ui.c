/* Hlavicka, paticka, dialogy a radkovy editor */
#include "kernel.h"

/* ---- editace jednoho radku ---- */
void le_init(LineEd *l, char *buf, int max) { l->b = buf; l->max = max; l->scr = 0; l->mask = false; l->len = l->pos = strlen(buf); }

void le_set(LineEd *l, const char *s) { strlcpy(l->b, s, l->max); le_init(l, l->b, l->max); }

bool le_key(LineEd *l, int k)
{
    switch (k) {
    case KEY_LEFT:  if (l->pos) l->pos--; return true;
    case KEY_RIGHT: if (l->pos < l->len) l->pos++; return true;
    case KEY_HOME:  l->pos = 0; return true;
    case KEY_END:   l->pos = l->len; return true;
    case KEY_BS:
        if (!l->pos) return true;
        l->pos--;                                   /* a pokracovat jako Delete */
        /* fallthrough */
    case KEY_DEL:
        if (l->pos < l->len) {
            memmove(l->b + l->pos, l->b + l->pos + 1, l->len - l->pos);
            l->len--;
        }
        return true;
    }
    if (k < 32 || k > 255 || k == 127) return false;
    if (l->len + 1 < l->max) {
        memmove(l->b + l->pos + 1, l->b + l->pos, l->len - l->pos + 1);
        l->b[l->pos++] = k;
        l->len++;
    }
    return true;
}

void le_draw(LineEd *l, int x, int y, int w, u8 attr)
{
    if (l->pos < l->scr) l->scr = l->pos;
    if (l->pos - l->scr >= w) l->scr = l->pos - w + 1;
    for (int i = 0; i < w; i++)
        v_put(x + i, y, l->scr + i >= l->len ? ' ' : l->mask ? '*' : l->b[l->scr + i], attr, BL_NONE);
    v_cursor(x + l->pos - l->scr, y);
}

/* ---- rolovani dlouhych textu ---- */
#define SC_GAP 7                                    /* mezera s kosoctvercem mezi koncem a zacatkem */
static struct { int x, y, w, len, pos, home; u8 attr; u32 next; char s[320]; } sc[SC_MAX];

/* delka jednoho kolecka: dlouhy text ma mezeru, kratky vyjede vlevo a pak zprava zase vjede */
static int period(int i) { return sc[i].len + (sc[i].len >= sc[i].w ? SC_GAP : sc[i].w); }

static void scroll_draw(int i)
{
    int p = period(i);
    for (int k = 0; k < sc[i].w; k++) {
        int j = (sc[i].pos + k) % p;
        u8 c = j < sc[i].len ? sc[i].s[j] : sc[i].len >= sc[i].w && j == sc[i].len + SC_GAP / 2 ? 0x04 : ' ';
        v_put(sc[i].x + k, sc[i].y, c, sc[i].attr, BL_NONE);
    }
}

void ui_slide(int i, int x, int y, int w, const char *text, u8 attr)
{
    bool same = sc[i].w == w && sc[i].x == x && sc[i].y == y && !strncmp(sc[i].s, text, sizeof sc[i].s - 1);
    sc[i].attr = attr;
    if (!same) {
        sc[i].x = x; sc[i].y = y; sc[i].w = w;
        sc[i].next = ticks + 150;                   /* nejdriv nechat precist zacatek */
        strlcpy(sc[i].s, text, sizeof sc[i].s);
        sc[i].len = strlen(sc[i].s);
        sc[i].home = sc[i].len < w ? period(i) - (w - sc[i].len) / 2 : 0;       /* zacina uprostred */
        sc[i].pos = sc[i].home;
    }
    scroll_draw(i);
}

void ui_scroll(int i, int x, int y, int w, const char *text, u8 attr)
{
    int len = strlen(text);
    if (len > w) { ui_slide(i, x, y, w, text, attr); return; }
    sc[i].w = 0;                                    /* vejde se: stoji */
    for (int k = 0; k < w; k++) v_put(x + k, y, k < len ? text[k] : ' ', attr, BL_NONE);
}

void ui_scroll_clear(void) { for (int i = SC_TITLE + 1; i < SC_MAX; i++) sc[i].w = 0; }

static void scroll_tick(void)
{
    for (int i = 0; i < SC_MAX; i++) {
        if (!sc[i].w || (int)(ticks - sc[i].next) < 0) continue;
        sc[i].pos = (sc[i].pos + 1) % period(i);
        sc[i].next = ticks + (sc[i].pos == sc[i].home ? 150 : 10);
        scroll_draw(i);
    }
}

/* ---- hlavicka ---- */
#define H_ATTR 0x1F
static char h_title[PATHMAX + 24], h_flag[24];

static void header_clock(void)
{
    DateTime t;
    char b[32];
    rtc_read(&t);
    if (SCR_W > 108) v_text(SCR_W - 31, 0, web_running() ? "WWW" : "   ", 0x1A, BL_NONE);     /* server bezi */
    v_text(SCR_W - 26, 0, kbd_caps ? "CAPS" : "    ", 0x1E, BL_NONE);
    v_text(SCR_W - 21, 0, kbd_cz ? "CZ" : "US", 0x1B, BL_NONE);
    snprintf(b, sizeof b, " %02d.%02d.%d ", t.day, t.mon, t.year);
    v_text(SCR_W - 18, 0, b, 0x17, BL_NONE);
    snprintf(b, sizeof b, " %02d:%02d", t.hour, t.min);
    v_text(SCR_W - 6, 0, b, 0x30, BL_NONE);
    v_put(SCR_W - 3, 0, ':', 0x30, BL_HIDE);               /* blikajici dvojtecka */
}

static void header_draw(void)
{
    v_fill(0, 0, SCR_W, 1, ' ', H_ATTR);
    v_put(1, 0, 0x04, 0x1C, BL_HIDE);               /* blikajici kosoctverec */
    v_text(3, 0, OS_NAME, 0x1E, BL_NONE);
    v_put(12, 0, '│', 0x19, BL_NONE);
    if (h_flag[0]) v_text(14, 0, h_flag, 0x4F, BL_SWAP);
    int w = SCR_W > 108 ? 50 : SCR_W - 58;          /* aby nezasahl do znacky a hodin */
    ui_slide(SC_TITLE, (SCR_W - w) / 2, 0, w, h_title, H_ATTR);     /* nadpis klouze uprostred */
    header_clock();
}

void ui_title(const char *title, const char *flag)
{
    strlcpy(h_title, title, sizeof h_title);
    strlcpy(h_flag, flag ? flag : "", sizeof h_flag);
    header_draw();
}

void ui_header_get(char *title, char *flag) { strlcpy(title, h_title, sizeof h_title); strlcpy(flag, h_flag, sizeof h_flag); }

/* ---- paticka ---- */
int ui_bar;                                         /* 0 = dole */
void ui_status(const char *status, u8 attr)
{
    int w = strlen(status) + 6, x = SCR_W - w, y = ui_bar ? ui_bar : FOOT;
    static int last;                                /* uklidit po delsim predchozim stavu */
    if (last > w) v_fill(SCR_W - last, y, last - w, 1, ' ', 0x30);
    last = w;
    v_put(x, y, ' ', attr, BL_NONE);
    v_put(x + 1, y, 0x10, attr, BL_HIDE);          /* blikajici sipky */
    v_put(x + 2, y, ' ', attr, BL_NONE);
    int e = v_text(x + 3, y, status, attr, BL_NONE);
    v_put(e, y, ' ', attr, BL_NONE);
    v_put(e + 1, y, 0x11, attr, BL_HIDE);
    v_put(e + 2, y, ' ', attr, BL_NONE);
}

void ui_footer(const char *keys, const char *status, u8 attr)
{
    int y = ui_bar ? ui_bar : FOOT;
    v_fill(0, y, SCR_W, 1, ' ', 0x30);
    int x = 0;
    while (*keys) {
        while (*keys && *keys != ' ') v_put(x++, y, *keys++, 0x0F, BL_NONE);
        if (*keys) keys++;
        while (*keys && *keys != '|') v_put(x++, y, *keys++, 0x30, BL_NONE);
        if (*keys) { keys++; v_put(x++, y, ' ', 0x30, BL_NONE); }
    }
    if (status) ui_status(status, attr);
}

/* Napoveda se precte rovnou z obrazovky: klavesa je bila, popis za ni cerny na azurove. */
int ui_footer_key(int x, int y)
{
    static const struct { const char *s; int k; } t[] = {
        { "Esc", KEY_ESC }, { "Enter", KEY_ENTER }, { "Tab", KEY_TAB }, { "Ins", KEY_INS }, { "Del", KEY_DEL }, { "Alt+T", KEY_NEXTWIN }, { "Ctrl+Mezera", KEY_NEXTTAB } };
    u16 c[MAX_W];
    char b[16];
    int n = 0;
    if (y != (ui_bar ? ui_bar : FOOT)) return 0;
    v_read(0, y, SCR_W, 1, c);
    if ((c[x] & 0xFF) == ' ' && (x + 1 == SCR_W || (c[x + 1] & 0xFF) == ' ')) return 0;     /* prazdno za posledni polozkou */
    while (x > 0 && c[x] >> 8 == 0x30) x--;
    if (c[x] >> 8 != 0x0F) return 0;
    while (x > 0 && c[x - 1] >> 8 == 0x0F) x--;
    while (x < SCR_W && c[x] >> 8 == 0x0F && n < 15) b[n++] = c[x++];
    b[n] = 0;
    if (b[0] == 'F' && isdig(b[1])) { const char *p = b + 1; int f = parse_int(&p); return !*p && f >= 1 && f <= 11 ? KEY_F1 + f - 1 : 0; }
    for (unsigned i = 0; i < sizeof t / sizeof *t; i++) if (!strcmp(b, t[i].s)) return t[i].k;
    if (!strncmp(b, "Ctrl+", 5) && b[5] >= 'A' && b[5] <= 'Z' && !b[6]) return CTRL(b[5]);
    return 0;
}

void (*ui_idle_hook)(void);

void ui_idle(void)
{
    net_poll();
    xhci_poll();
    if (ui_idle_hook) { ui_idle_hook(); return; }
    mouse_draw();
    static u32 last;
    static bool cz, caps;
    v_blink_tick();
    if (ticks - last >= 50 || cz != kbd_cz || caps != kbd_caps) {
        last = ticks;
        cz = kbd_cz;
        caps = kbd_caps;
        if (h_title[0]) header_clock();
    }
    scroll_tick();
}

bool ui_sleep(u32 t)
{
    u32 s = ticks;
    while (ticks - s < t) {
        if (kbd_hit()) return true;
        ui_idle();
        cpu_idle();
    }
    return false;
}

/* ---- programy pres celou obrazovku ---- */
static struct { int bar; void (*hook)(bool); bool keys; } around[8];
static int nfull;

void ui_full(Screen *s)
{
    terms_cover(true);
    v_save(s);
    around[nfull].bar = ui_bar;
    around[nfull].hook = key_wait_hook;
    around[nfull++].keys = kbd_full;
    ui_bar = 0;
    key_wait_hook = NULL;
    kbd_full = false;
    ui_scroll_clear();
}

void ui_full_end(const Screen *s)
{
    ui_scroll_clear();
    v_restore(s);
    ui_bar = around[--nfull].bar;
    key_wait_hook = around[nfull].hook;
    kbd_full = around[nfull].keys;
    terms_cover(false);
}

/* ---- okna ---- */
static Screen stack[6];
static int depth;
void ui_push(void) { v_save(&stack[depth++]); }
void ui_pop(void)  { v_restore(&stack[--depth]); }
int  ui_windows(void) { return depth; }

void ui_frame(int x, int y, int w, int h, u8 a, const char *title, u8 ta, bool dbl)
{
    const char *g = dbl ? "╔╗╚╝═║" : "┌┐└┘─│";
    v_put(x, y, g[0], a, 0);
    v_put(x + w - 1, y, g[1], a, 0);
    v_put(x, y + h - 1, g[2], a, 0);
    v_put(x + w - 1, y + h - 1, g[3], a, 0);
    for (int i = 1; i < w - 1; i++) { v_put(x + i, y, g[4], a, 0); v_put(x + i, y + h - 1, g[4], a, 0); }
    for (int j = 1; j < h - 1; j++) { v_put(x, y + j, g[5], a, 0); v_put(x + w - 1, y + j, g[5], a, 0); }
    if (title) {
        char t[80];
        int len = strlen(title), max = w - 6;
        snprintf(t, sizeof t, " %s ", len > max ? title + len - max : title);
        v_text(x + (w - (int)strlen(t)) / 2, y, t, ta, BL_NONE);
    }
}

void ui_border(int x, int y, int w, int h, u8 a, bool blink)        /* okraj okna; aktivni blika */
{
    static const char g[] = "╔╗╚╝═║";
    u8 b = blink ? BL_DIM : BL_NONE;
    for (int i = 0; i < w; i++) {
        v_put(x + i, y, i ? i < w - 1 ? g[4] : g[1] : g[0], a, b);
        v_put(x + i, y + h - 1, i ? i < w - 1 ? g[4] : g[3] : g[2], a, b);
    }
    for (int j = 1; j < h - 1; j++) { v_put(x, y + j, g[5], a, b); v_put(x + w - 1, y + j, g[5], a, b); }
}

#define TAB_NAME 12
static struct { u8 x[9], w[9]; int y; } tabs[2];    /* kde jsou zalozky editoru a terminalu */
static int tab_w(const char *s) { int n = strlen(s); return (n > TAB_NAME ? TAB_NAME : n) + 4; }

void ui_tabs(int slot, int x, int y, int w, const char *const *names, int n, int cur, u8 attr, u8 on)
{
    int from = 0, sum = 0, end = x + w, set = slot != SC_ETABS;
    memset(&tabs[set], 0, sizeof tabs[set]);
    tabs[set].y = y;
    for (int i = 0; i <= cur; i++) sum += tab_w(names[i]);
    while (from < cur && sum > w - 2) sum -= tab_w(names[from++]);      /* aktivni musi byt videt */
    for (int i = 0; i < n; i++) if (i < from) ui_scroll(slot + i, 0, -1, TAB_NAME, "", attr);
    if (from) v_put(x - 1, y, 0x11, attr, BL_NONE);
    for (int i = from; i < n; i++) {
        int tw = tab_w(names[i]);
        u8 a = i == cur ? on : attr;
        if (x + tw > end) { ui_scroll(slot + i, 0, -1, TAB_NAME, "", attr); v_put(end - 1, y, 0x10, attr, BL_NONE); continue; }
        v_put(x, y, ' ', a, BL_NONE);
        v_put(x + 1, y, '1' + i, a, BL_NONE);
        v_put(x + 2, y, ' ', a, BL_NONE);
        ui_scroll(slot + i, x + 3, y, tw - 4, names[i], a);             /* delsi nez 12 znaku roluje */
        v_put(x + tw - 1, y, ' ', a, BL_NONE);
        tabs[set].x[i] = x;
        tabs[set].w[i] = tw;
        x += tw;
    }
}

int ui_tab_at(int slot, int x, int y)
{
    int s = slot != SC_ETABS;
    for (int i = 0; i < 9; i++) if (y == tabs[s].y && x >= tabs[s].x[i] && x < tabs[s].x[i] + tabs[s].w[i]) return i;
    return -1;
}

void ui_window(int x, int y, int w, int h, u8 a, const char *title, bool warn)
{
    for (int j = 1; j <= h; j++) v_attr(x + 2, y + j, w, 0x08);     /* stin */
    v_fill(x, y, w, h, ' ', a);
    ui_frame(x, y, w, h, a, title, a, true);
    if (warn) {
        v_put(x + 2, y, '!', 0xCF, BL_SWAP);
        v_put(x + w - 3, y, '!', 0xCF, BL_SWAP);
    }
}

#define MSG_W 70                                    /* dialog ma nejvys 76 sloupcu */
static const char *msg_line(const char **m, int *n)     /* dalsi radek zpravy, dlouhy se zalomi v mezere */
{
    const char *s = *m, *cut = NULL;
    int i = 0;
    while (s[i] && s[i] != '\n' && i < MSG_W) { if (s[i] == ' ' && i) cut = s + i; i++; }
    if (i == MSG_W && s[i] && s[i] != '\n' && s[i] != ' ' && cut) i = cut - s;
    *n = i;
    *m = !s[i] ? NULL : s[i] == '\n' || s[i] == ' ' ? s + i + 1 : s + i;
    return s;
}

static int msg_size(const char *m, int *w)
{
    int lines = 0, n;
    while (m) { msg_line(&m, &n); if (n > *w) *w = n; lines++; }
    return lines;
}

static void msg_draw(int x, int y, const char *m, u8 a)
{
    for (int n; m; y++) {
        const char *s = msg_line(&m, &n);
        for (int i = 0; i < n; i++) v_put(x + i, y, s[i], a, BL_NONE);
    }
}

int ui_ask(const char *title, const char *msg, const char *buttons, bool warn)
{
    int w = strlen(title) + 6, nb = 1, bw = 0, sel = 0, k, pos[9];
    int lines = msg_size(msg, &w);
    for (const char *p = buttons; *p; p++) if (*p == '|') nb++;
    bw = strlen(buttons) - (nb - 1) + nb * 4 + (nb - 1) * 2;
    if (bw > w) w = bw;
    w += 6;
    if (w > 76) w = 76;
    int h = lines + 6, x = (SCR_W - w) / 2, y = (SCR_H - h) / 2;
    u8 a = warn ? 0x4F : 0x70;
    ui_push();
    v_cursor_show(false);
    ui_window(x, y, w, h, a, title, warn);
    msg_draw(x + 3, y + 2, msg, a);
    for (;;) {
        int bx = x + (w - bw) / 2, i = 0;
        for (const char *p = buttons; *p; i++) {
            char b[24];
            int n = 0;
            while (*p && *p != '|') b[n++] = *p++;
            b[n] = 0;
            if (*p) p++;
            u8 ba = i == sel ? 0x2F : 0x07;
            v_put(bx, y + h - 3, i == sel ? 0x10 : ' ', ba, i == sel ? BL_HIDE : 0);
            v_put(bx + 1, y + h - 3, ' ', ba, 0);
            int e = v_text(bx + 2, y + h - 3, b, ba, BL_NONE);
            v_put(e, y + h - 3, ' ', ba, 0);
            v_put(e + 1, y + h - 3, i == sel ? 0x11 : ' ', ba, i == sel ? BL_HIDE : 0);
            pos[i] = bx;
            bx = e + 4;
            pos[i + 1] = bx;
        }
        k = getkey_mouse();
        if (k == KEY_CLICK || k == KEY_DBLCLICK) {
            for (i = 0; i < nb; i++) if (mouse_y == y + h - 3 && mouse_x >= pos[i] && mouse_x < pos[i + 1] - 2) { sel = i; k = KEY_ENTER; }
            if (k == KEY_ENTER) break;
        }
        else if (k == KEY_LEFT) sel = (sel + nb - 1) % nb;
        else if (k == KEY_RIGHT || k == KEY_TAB) sel = (sel + 1) % nb;
        else if (k == KEY_ENTER || k == KEY_ESC) break;
        else if (k < 256) {                         /* prvni pismeno tlacitka */
            bool hit = false;
            i = 0;
            for (const char *p = buttons; *p; p++) {
                if ((p == buttons || p[-1] == '|') && toup(*p) == toup(k)) { hit = true; sel = i; break; }
                if (*p == '|') i++;
            }
            if (hit) { k = KEY_ENTER; break; }
        }
    }
    ui_pop();
    return k == KEY_ESC ? -1 : sel;
}

void ui_msg(const char *title, const char *msg, bool warn) { ui_ask(title, msg, "OK", warn); }

static bool input(const char *title, const char *label, char *buf, int max, bool mask, bool empty)
{
    int w = 60, h = 6, x = (SCR_W - w) / 2, y = (SCR_H - h) / 2, k;
    LineEd l;
    ui_push();
    ui_window(x, y, w, h, 0x70, title, false);
    v_text(x + 3, y + 1, label, 0x70, BL_NONE);
    v_text(x + 3, y + 4, "Enter = potvrdit   Esc = zrušit", 0x78, BL_NONE);
    v_cursor_show(true);
    le_init(&l, buf, max);
    l.mask = mask;
    do {
        le_draw(&l, x + 3, y + 2, w - 6, 0x1F);
        k = getkey();
        le_key(&l, k);
    } while (k != KEY_ENTER && k != KEY_ESC);
    ui_pop();
    return k == KEY_ENTER && (empty || buf[0]);
}

bool ui_input(const char *t, const char *l, char *b, int max)    { return input(t, l, b, max, false, false); }
bool ui_input_any(const char *t, const char *l, char *b, int max) { return input(t, l, b, max, false, true); }
bool ui_password(const char *t, const char *l, char *b, int max) { return input(t, l, b, max, true, false); }

int ui_menu(const char *title, const char **items, int n, int sel)
{
    int w = strlen(title) + 8, top = 0, k, rows = n < SCR_H - 10 ? n : SCR_H - 10;
    for (int i = 0; i < n; i++) if ((int)strlen(items[i]) + 6 > w) w = strlen(items[i]) + 6;
    if (w < 20) w = 20;
    if (w > SCR_W - 10) w = SCR_W - 10;
    int x = (SCR_W - w) / 2, y = (SCR_H - rows - 2) / 2;
    if (sel < 0 || sel >= n) sel = 0;
    ui_push();
    v_cursor_show(false);
    ui_window(x, y, w, rows + 2, 0x70, title, false);
    do {
        if (sel < top) top = sel;
        if (sel >= top + rows) top = sel - rows + 1;
        for (int i = 0; i < rows; i++) {
            const char *s = items[top + i];
            u8 c = top + i == sel ? 0x2F : 0x70;
            v_fill(x + 1, y + 1 + i, w - 2, 1, ' ', c);
            for (int j = 0; s[j] && j < w - 6; j++) v_put(x + 3 + j, y + 1 + i, s[j], c, BL_NONE);
        }
        if (top) v_put(x + w - 2, y + 1, 0x18, 0x70, BL_NONE);
        if (top + rows < n) v_put(x + w - 2, y + rows, 0x19, 0x70, BL_NONE);
        k = getkey_mouse();
        if ((k == KEY_CLICK || k == KEY_DBLCLICK) && mouse_x > x && mouse_x < x + w - 1 && mouse_y > y && mouse_y <= y + rows) { sel = top + mouse_y - y - 1; k = KEY_ENTER; }
        else if (k == KEY_WHEELUP) sel = sel ? sel - 1 : 0;
        else if (k == KEY_WHEELDN) sel = sel + 1 < n ? sel + 1 : sel;
        else if (k == KEY_UP) sel = sel ? sel - 1 : n - 1;
        else if (k == KEY_DOWN) sel = (sel + 1) % n;
        else if (k == KEY_HOME) sel = 0;
        else if (k == KEY_END) sel = n - 1;
        else if (k == KEY_PGUP) sel = sel > rows ? sel - rows : 0;
        else if (k == KEY_PGDN) sel = sel + rows < n ? sel + rows : n - 1;
    } while (k != KEY_ENTER && k != KEY_ESC && !kbd_break);
    ui_pop();
    return k == KEY_ENTER ? sel : -1;
}
