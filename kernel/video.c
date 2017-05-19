/* Obraz: volitelne rozliseni (Bochs/QEMU VBE) s vlastnim vykreslovanim pisma, nebo VGA text
 * 80x25. K tomu softwarove blikani, ceske znaky (CP852) a terminal. */
#include "kernel.h"

#define N (SCR_W * SCR_H)
#define MAXN (MAX_W * MAX_H)
static const u8 font_rom[256][16] = {
#include "font.inc"
};
static int fb_w, fb_h, fb_s;                /* rozmery a skutecna delka radku v bodech */
const char *v_kind = "VGA";
int scr_w = 80, scr_h = 25;
static volatile u16 *const vram = (u16 *)0xB8000;
u16 cell[MAXN], shown[MAXN];                 /* obsah; co je prave videt (cte i test) */
static u8  blinkm[MAXN];
static volatile u32 *fb;                    /* NULL = textovy rezim */
static u8  font[256][16];
static u32 pal32[16];
static bool phase;                          /* true = "zhasnuto" */
static int  cur_x, cur_y;
static bool cur_on, cur_block, cur_vis = true;

/* ---- ceska pismena: poskladana z BIOS fontu a hacku/carek ---- */
static void font_open(void)
{
    outw(0x3C4, 0x0402); outw(0x3C4, 0x0704);
    outw(0x3CE, 0x0204); outw(0x3CE, 0x0005); outw(0x3CE, 0x0406);
}
static void font_close(void)
{
    outw(0x3C4, 0x0302); outw(0x3C4, 0x0304);
    outw(0x3CE, 0x0004); outw(0x3CE, 0x1005); outw(0x3CE, 0x0E06);
}

enum { ACUTE, CARON, RING };

static void glyph(u8 dst, u8 base, int accent)
{
    static const u8 low[3][3] = { { 0x0C, 0x18, 0x30 }, { 0x6C, 0x38, 0x10 }, { 0x38, 0x6C, 0x38 } };
    static const u8 cap[3][3] = { { 0x18, 0x30, 0 }, { 0x6C, 0x38, 0 }, { 0x38, 0x6C, 0x38 } };
    volatile u8 *vfont = (u8 *)0xA0000;
    u8 g[16];
    for (int i = 0; i < 16; i++) g[i] = vfont[base * 32 + i];
    if (base == 'd' || base == 't') {       /* d' t' */
        u8 bit = base == 'd' ? 0x03 : 0x06;
        g[1] |= bit; g[2] |= bit; g[3] |= bit & 0x05 ? bit & 0x05 : bit;
    } else if (base >= 'a') {
        for (int i = 0; i < 3; i++) g[1 + i] = low[accent][i];
    } else {                                /* velke pismeno snizit o 1 radek */
        int cut = 5;
        for (int i = 3; i < 11; i++) if (g[i] == g[i + 1]) { cut = i; break; }
        for (int i = cut; i > 2; i--) g[i] = g[i - 1];
        for (int i = 0; i < 3; i++) g[i] = cap[accent][i];
    }
    for (int i = 0; i < 16; i++) vfont[dst * 32 + i] = g[i];
}

static void font_init(void)
{
    if (efi.magic) { memcpy(font, font_rom, sizeof font); return; }     /* karta neni v rezimu VGA */
    static const struct { const char *dst, *base; int acc; } sets[] = {
        { "ýÁÍÓÚÝ", "yAIOUY", ACUTE },
        { "čďěňřšťžČĎĚŇŘŠŤŽ", "cdenrstzCDENRSTZ", CARON },
        { "ůŮ", "uU", RING },
    };
    volatile u8 *vfont = (u8 *)0xA0000;
    font_open();
    for (int s = 0; s < 3; s++)
        for (int i = 0; sets[s].dst[i]; i++) glyph(sets[s].dst[i], sets[s].base[i], sets[s].acc);
    static const struct { char ch; u8 row, bits[7]; } extra[] = {
        { '´', 1, { 0x0C, 0x18, 0x30 } }, { 'ˇ', 1, { 0x6C, 0x38, 0x10 } }, { '¨', 1, { 0x6C, 0x6C } },
        { '×', 4, { 0, 0xC6, 0x6C, 0x38, 0x6C, 0xC6, 0 } },
    };
    for (int e = 0; e < 4; e++)
        for (int i = 0; i < 16; i++) {
            int r = i - extra[e].row;
            vfont[(u8)extra[e].ch * 32 + i] = r >= 0 && r < 7 ? extra[e].bits[r] : 0;
        }
    for (int i = 0; i < 16; i++) vfont[(u8)'§' * 32 + i] = vfont[0x15 * 32 + i];
    for (int c = 0; c < 256; c++) for (int i = 0; i < 16; i++) font[c][i] = vfont[c * 32 + i];
    font_close();
}

/* tlumenejsi "firemni" paleta misto ostrych barev CGA */
static void palette_init(void)
{
    static const u8 rgb[16][3] = {
        { 3, 4, 7 },    { 4, 12, 27 },  { 7, 33, 20 },  { 14, 37, 47 }, { 42, 8, 11 },  { 32, 16, 38 }, { 44, 28, 8 },  { 45, 47, 51 },
        { 21, 26, 33 }, { 25, 39, 60 }, { 28, 54, 33 }, { 35, 56, 62 }, { 62, 28, 27 }, { 54, 36, 60 }, { 62, 54, 24 }, { 63, 63, 63 } };
    for (int i = 0; i < 16; i++) {
        outb(0x3C8, i == 6 ? 0x14 : i < 8 ? i : 0x30 + i);      /* mapovani barev v rezimu 3 */
        for (int c = 0; c < 3; c++) outb(0x3C9, rgb[i][c]);
        pal32[i] = v_rgb(rgb[i][0] * 255 / 63 << 16 | rgb[i][1] * 255 / 63 << 8 | rgb[i][2] * 255 / 63);
    }
}

/* ---- znakovy buffer ---- */
static void draw_cell(int i)
{
    const u8 *g = font[shown[i] & 0xFF];
    u32 fg = pal32[shown[i] >> 8 & 15], bg = pal32[shown[i] >> 12];
    volatile u32 *p = fb + (fb_h % 16 / 2 + i / scr_w * 16) * fb_s + i % scr_w * 8;
    int from = cur_on && cur_vis && i == cur_y * scr_w + cur_x ? (cur_block ? 0 : 13) : 16;
    for (int y = 0; y < 16; y++, p += fb_s) {
        u8 bits = y >= from ? 0xFF : g[y];
        for (int x = 0; x < 8; x++) p[x] = bits & (0x80 >> x) ? fg : bg;
    }
}

static u16 vbe(u16 reg) { outw(0x1CE, reg); return inw(0x1CF); }
static void vbe_set(u16 reg, u16 v) { outw(0x1CE, reg); outw(0x1CF, v); }

static void gfx_start(u32 base, int w, int h, int stride)
{
    fb_w = w;
    fb_h = h;
    fb_s = stride;
    fb = (u32 *)base;
    for (int i = 0; i < stride * h; i++) fb[i] = 0;
    scr_w = w / 8;
    scr_h = h / 16;
}

static void gfx_bochs(int w, int h)                 /* QEMU, Bochs, VirtualBox: libovolne rozliseni */
{
    u16 id = vbe(0);
    u32 base = 0;
    if (id < 0xB0C2 || id > 0xB0CF) return;
    for (int i = 0; i < npci && !base; i++) if (pci[i].cls >> 8 == 3) base = pci_bar(&pci[i], 0);
    if (!base) return;
    vbe_set(4, 0);
    vbe_set(1, w);
    vbe_set(2, h);
    vbe_set(3, 32);
    vbe_set(4, 0x41);                               /* zapnout, linearni framebuffer */
    if (vbe(1) != w || vbe(2) != h || vbe(3) != 32) {
        if (w != 1024 || h != 768) gfx_bochs(1024, 768); else vbe_set(4, 0);
        return;
    }
    gfx_start(base, w, h, w);
    v_kind = "Bochs VBE";
}

u32 v_rgb(u32 c)                                    /* nektere karty pod UEFI maji prohozenou cervenou a modrou */
{
    return efi.stride >> 31 ? (c & 0xFF00) | (c >> 16 & 255) | (c & 255) << 16 : c;
}

static void gfx_init(int w, int h)
{
    int s;
    fb = NULL;
    if (efi.magic) {                                /* rozliseni uz nastavil zavadec */
        s = efi.stride & 0x7FFFFFFF;
        w = (int)efi.w > MAX_W * 8 ? MAX_W * 8 : (int)efi.w;
        h = (int)efi.h > MAX_H * 16 ? MAX_H * 16 : (int)efi.h;
        static u32 at;
        if (!at) at = map_device(efi.fb, efi.fb_hi, efi.h * s * 4, true);
        if (!at) return;
        gfx_start(at, efi.w, efi.h, s);             /* smazat cely, kreslit doprostred */
        gfx_start(at + ((efi.h - h) / 2 * s + (efi.w - w) / 2) * 4, w, h, s);
        v_kind = "UEFI";
        return;
    }
    gfx_bochs(w, h);
    if (fb) return;
    u32 base = bios_video(&w, &h, &s);              /* skutecne karty: VESA BIOS; kdyz neumi ani to, zustane text */
    if (!base) { scr_w = 80; scr_h = 25; return; }
    base = map_device(base, 0, s * h * 4, true);    /* skutecna karta: rychlejsi zapis */
    gfx_start(base, w, h, s);
    v_kind = "VESA BIOS";
}

static int  mcell = -1;                         /* znak pod ukazatelem mysi */
static bool held;                               /* v_hold(): menit jen cell[], na obrazovku nic */

static void flush(int i)
{
    if (held) return;
    u16 c = cell[i];
    if (phase && blinkm[i]) {
        u8 a = c >> 8;
        a = blinkm[i] == BL_DIM ? a ^ 0x08 : blinkm[i] == BL_HIDE ? (a & 0xF0) | a >> 4 : (u8)(a << 4 | a >> 4);
        c = a << 8 | (c & 0xFF);
    }
    if (i == mcell) c = (c & 0xFF) | (u16)((c >> 8 & 15) << 12 | (c >> 12) << 8);
    if (shown[i] == c) return;
    shown[i] = c;
    if (fb) draw_cell(i); else vram[i] = c;
}

void v_mouse(int at)
{
    int was = mcell;
    if (at >= N) at = -1;
    if (at == was) return;
    mcell = at;
    if (was >= 0 && was < N) flush(was);
    if (at >= 0) flush(at);
}

void v_put(int x, int y, u8 ch, u8 attr, u8 blink)
{
    if (x < 0 || y < 0 || x >= SCR_W || y >= SCR_H) return;
    int i = y * SCR_W + x;
    cell[i] = attr << 8 | ch;
    blinkm[i] = blink;
    flush(i);
}

int v_text(int x, int y, const char *s, u8 attr, u8 blink)
{
    for (; *s; s++) v_put(x++, y, *s, attr, blink);
    return x;
}

void v_fill(int x, int y, int w, int h, u8 ch, u8 attr)
{
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) v_put(x + i, y + j, ch, attr, BL_NONE);
}

void v_attr(int x, int y, int w, u8 attr)
{
    for (int i = 0; i < w; i++)
        if (x + i < SCR_W && y < SCR_H) v_put(x + i, y, cell[y * SCR_W + x + i], attr, BL_NONE);
}

void v_read(int x, int y, int w, int h, u16 *to)
{
    for (int j = 0; j < h; j++) memcpy(to + j * w, &cell[(y + j) * SCR_W + x], w * 2);
}

void v_write(int x, int y, int w, int h, const u16 *from)
{
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) v_put(x + i, y + j, from[j * w + i], from[j * w + i] >> 8, BL_NONE);
}

static void crtc(u8 reg, u8 v) { outb(0x3D4, reg); outb(0x3D5, v); }

static int old;                             /* kde byl kurzor nakresleny */
static void cursor_hw(void)
{
    if (fb) {
        int now = cur_y * scr_w + cur_x;
        cur_vis = true;                             /* po pohybu hned videt */
        if (old != now) draw_cell(old);
        draw_cell(now);
        old = now;
        return;
    }
    crtc(0x0A, cur_on ? (cur_block ? 0 : 13) : 0x20);
    crtc(0x0B, 15);
    u16 p = cur_y * SCR_W + cur_x;
    crtc(0x0E, p >> 8);
    crtc(0x0F, p);
}

void v_cursor(int x, int y) { cur_x = x < SCR_W ? x : SCR_W - 1; cur_y = y; cursor_hw(); }
void v_cursor_show(bool on) { cur_on = on; cursor_hw(); }
void v_cursor_block(bool b) { cur_block = b; cursor_hw(); }

void v_save(Screen *s)
{
    memcpy(s->cell, cell, N * 2);
    memcpy(s->blink, blinkm, N);
    s->cx = cur_x; s->cy = cur_y; s->cur = cur_on;
}

void v_restore(const Screen *s)
{
    memcpy(cell, s->cell, N * 2);
    memcpy(blinkm, s->blink, N);
    for (int i = 0; i < N; i++) flush(i);
    cur_x = s->cx; cur_y = s->cy; cur_on = s->cur;
    cursor_hw();
}

void v_blink_tick(void)
{
    static u32 last, cur_last;
    if (fb && cur_on && ticks - cur_last >= 30) {
        cur_last = ticks;
        cur_vis = !cur_vis;
        draw_cell(cur_y * scr_w + cur_x);
    }
    if (ticks - last < 50) return;
    last = ticks;
    phase = !phase;
    for (int i = 0; i < N; i++) if (blinkm[i]) flush(i);
}

/* pristup primo k bodum pro uvodni obrazovku; NULL v textovem rezimu */
volatile u32 *v_pixels(int *w, int *h, int *stride, u32 *black) { *w = fb_w; *h = fb_h; *stride = fb_s; *black = pal32[0]; return fb; }

void v_hold(bool on)
{
    bool was = held;
    held = on;
    if (was && !on) for (int i = 0; i < N; i++) flush(i);
}

void v_redraw(void)                         /* znovu vykreslit vsechny znaky pres grafiku */
{
    for (int i = 0; i < N; i++) { shown[i] = 0xFFFF; flush(i); }
}

void v_init(int w, int h)                   /* lze volat i opakovane s jinym rozlisenim */
{
    static bool ready;
    if (!ready) { font_init(); palette_init(); }
    ready = true;
    cur_x = cur_y = old = 0;
    gfx_init(w, h);
    term_window(0, 1, scr_w, scr_h - 2);
    for (int i = 0; i < N; i++) shown[i] = 0xFFFF;
    v_fill(0, 0, SCR_W, SCR_H, ' ', 0x07);
    v_cursor_show(false);
}

/* ---- terminal (radky TERM_TOP..TERM_BOT) ---- */
static ScrollBack main_back, *sb = &main_back;      /* kruhova historie odrolovanych radku */

int term_top = 1, term_bot = 23, term_left, term_cols = 80;
int term_x, term_y = 1;
u8  term_base = 0x07;
static u8 tattr = 0x07;
static bool paging;
static int  page_lines;
static char *cap;
static u32  cap_len, cap_max;
static bool cap_over;

void term_window(int left, int top, int cols, int bot) { term_left = left; term_top = top; term_cols = cols; term_bot = bot; }
void term_get(TermCtx *c) { *c = (TermCtx){ term_x, term_y, term_top, term_bot, term_left, term_cols, term_base, sb }; }
void term_set(const TermCtx *c)
{
    term_window(c->left, c->top, c->cols, c->bot);
    term_x = c->x;
    term_y = c->y;
    term_base = tattr = c->base;
    sb = c->back ? c->back : &main_back;
}

void term_color(u8 a) { tattr = a; }

void term_clear(void)
{
    v_fill(term_left, TERM_TOP, term_cols, TERM_ROWS, ' ', term_base);
    term_x = 0;
    term_y = TERM_TOP;
    tattr = term_base;
}

static void scroll(void)
{
    memcpy(sb->line[sb->head], &cell[TERM_TOP * SCR_W + term_left], term_cols * 2);
    sb->head = (sb->head + 1) % SB_LINES;
    if (sb->n < SB_LINES) sb->n++;
    for (int y = TERM_TOP; y < TERM_BOT; y++)
        for (int i = y * SCR_W + term_left, e = i + term_cols; i < e; i++) {
            cell[i] = cell[i + SCR_W];
            blinkm[i] = blinkm[i + SCR_W];
            flush(i);
        }
    v_fill(term_left, TERM_BOT, term_cols, 1, ' ', term_base);
}

static void page_wait(void)
{
    int x = v_text(term_left, term_y, " \x10\x10 Další stránka: libovolná klávesa ", 0x1E, BL_SWAP);
    v_text(x, term_y, "  Esc = konec ", 0x17, BL_NONE);
    v_cursor_show(false);
    int k = getkey();
    v_fill(term_left, term_y, term_cols, 1, ' ', term_base);
    v_cursor_show(true);
    page_lines = 0;
    if (k == KEY_ESC || k == 'q' || k == CTRL('C')) kbd_break = true;
}

static void newline(void)
{
    term_x = 0;
    if (term_y < TERM_BOT) term_y++;
    else scroll();
    if (paging && ++page_lines >= TERM_ROWS - 1 && !kbd_break) page_wait();
}

static void screen_putc(u8 c)
{
    if (paging && kbd_break) return;
    if (c == '\n') newline();
    else if (c == '\r') { }
    else if (c == '\t') do screen_putc(' '); while (term_x % 8);
    else {
        v_put(term_left + term_x, term_y, c, tattr, BL_NONE);
        if (++term_x >= term_cols) newline();
    }
}

static void cap_putc(u8 c)
{
    if (cap_len >= cap_max) cap_over = true;
    else cap[cap_len++] = c;
}

void term_putc(u8 c)
{
    if (!cap) { screen_putc(c); return; }
    if (c == '\r') return;                  /* do souboru vzdy CR LF */
    if (c == '\n') cap_putc('\r');
    cap_putc(c);
}

void term_puts(const char *s) { while (*s) term_putc(*s++); }

static char fmtbuf[1024];

void kprintf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(fmtbuf, sizeof fmtbuf, fmt, ap);
    va_end(ap);
    term_puts(fmtbuf);
}

void kerr(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(fmtbuf, sizeof fmtbuf, fmt, ap);
    va_end(ap);
    u8 old = tattr;
    tattr = (term_base & 0xF0) | (term_base >> 4 == 4 ? 0x0E : 0x0C);     /* na cervene zlute */
    for (char *s = fmtbuf; *s; s++) screen_putc(*s);
    tattr = old;
}

void term_paging(bool on) { paging = on; page_lines = 0; }

void term_capture(char *buf, u32 len, u32 max) { cap = buf; cap_len = len; cap_max = max; cap_over = false; }
int  term_capture_end(void) { cap = NULL; return cap_over ? -1 : (int)cap_len; }

int term_history(void)
{
    static Screen live;
    int off = TERM_ROWS - 1, k;
    if (!sb->n) return 0;
    v_save(&live);
    v_cursor_show(false);
    for (;;) {
        if (off > sb->n) off = sb->n;
        if (off <= 0) { k = 0; break; }
        for (int r = 0; r < TERM_ROWS; r++) {
            int ln = sb->n - off + r;
            const u16 *src = ln < sb->n
                ? sb->line[(sb->head - sb->n + ln + SB_LINES) % SB_LINES]
                : &live.cell[(TERM_TOP + ln - sb->n) * SCR_W + term_left];
            for (int x = 0; x < term_cols; x++) v_put(term_left + x, TERM_TOP + r, src[x], src[x] >> 8, BL_NONE);
        }
        v_text(term_left + term_cols - 14, TERM_TOP, " \x18\x19 HISTORIE ", 0x5F, BL_SWAP);
        session_hold(true);                         /* na obrazovce neni to, co v terminalu */
        k = getkey_mouse();
        session_hold(false);
        if (k == KEY_WHEELUP) { off += 3; continue; }
        if (k == KEY_WHEELDN) { off -= 3; continue; }
        if (k == KEY_CLICK || k == KEY_DBLCLICK || k == KEY_DRAG) continue;
        if (k == KEY_PGUP) off += TERM_ROWS - 1;
        else if (k == KEY_PGDN) off -= TERM_ROWS - 1;
        else if (k == KEY_UP) off++;
        else if (k == KEY_DOWN) off--;
        else if (k == KEY_HOME) off = sb->n;
        else break;
    }
    v_restore(&live);
    return k == KEY_ESC || k == KEY_END ? 0 : k;
}
