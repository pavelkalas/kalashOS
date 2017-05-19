/* PS/2 klavesnice: rozlozeni US a CZ (QWERTZ), AltGr, mrtve klavesy */
#include "kernel.h"

volatile bool kbd_break;
bool kbd_cz = true, kbd_caps;
volatile u32 kbd_count;
static bool shift_l, shift_r, ctrl, alt, altgr, ext, numlock = true;
static volatile bool want_reboot;
static u8 dead;
static volatile bool held[256];                     /* prave drzene klavesy; +128 = rozsirene (E0) */

#define QSIZE 512
static volatile u16 queue[QSIZE];
static volatile u32 qhead, qtail;

/* poradi klaves: 0x02-0x0D | 0x10-0x1B | 0x1E-0x29 | 0x2B | 0x2C-0x35 | 0x56 ; mezera = nic */
static const char us_norm[]  = "1234567890-=" "qwertyuiop[]" "asdfghjkl;'`"  "\\" "zxcvbnm,./" "\\";
static const char us_shift[] = "!@#$%^&*()_+" "QWERTYUIOP{}" "ASDFGHJKL:\"~" "|"  "ZXCVBNM<>?" "|";
static const char cz_norm[]  = "+ěščřžýáíé=´" "qwertzuiopú)" "asdfghjklů§;"  "¨"  "yxcvbnm,.-" "\\";
static const char cz_shift[] = "1234567890%ˇ" "QWERTZUIOP/(" "ASDFGHJKL\"!°" "'"  "YXCVBNM?:_" "|";
static const char cz_altgr[] = "~ ^   `     " "\\|        ÷×" "   []    $ß " " "  " #&@{} <>*" " ";
_Static_assert(sizeof us_norm == 49 && sizeof us_shift == 49 && sizeof cz_norm == 49 &&
               sizeof cz_shift == 49 && sizeof cz_altgr == 49, "tabulky klaves");

static int key_index(u8 sc)
{
    if (sc >= 0x02 && sc <= 0x0D) return sc - 0x02;
    if (sc >= 0x10 && sc <= 0x1B) return sc - 0x10 + 12;
    if (sc >= 0x1E && sc <= 0x29) return sc - 0x1E + 24;
    if (sc == 0x2B) return 36;
    if (sc >= 0x2C && sc <= 0x35) return sc - 0x2C + 37;
    if (sc == 0x56) return 47;
    return -1;
}

static void push(u16 k)
{
    u32 n = (qhead + 1) % QSIZE;
    if (n != qtail) { queue[qhead] = k; qhead = n; }
}

/* co by stejna klavesa napsala v druhem rozlozeni CZ/US */
u8 kbd_other(u8 c)
{
    const char *n = kbd_cz ? cz_norm : us_norm, *s = kbd_cz ? cz_shift : us_shift;
    for (int i = 0; i < 48; i++) {
        if ((u8)n[i] == c) return (kbd_cz ? us_norm : cz_norm)[i];
        if ((u8)s[i] == c) return (kbd_cz ? us_shift : cz_shift)[i];
    }
    return c;
}

static u8 compose(u8 acc, u8 c)
{
    static const struct { char acc; const char *from, *to; } t[] = {
        { '´', "aeiouyAEIOUY", "áéíóúýÁÉÍÓÚÝ" },
        { 'ˇ', "cdenrstzCDENRSTZ", "čďěňřšťžČĎĚŇŘŠŤŽ" },
        { '°', "uU", "ůŮ" },
        { '¨', "aouAOU", "äöüÄÖÜ" },
    };
    for (int i = 0; i < 4; i++)
        if ((u8)t[i].acc == acc)
            for (int j = 0; t[i].from[j]; j++)
                if ((u8)t[i].from[j] == c) return t[i].to[j];
    return 0;
}

static void push_char(u8 c, bool can_be_dead)
{
    if (dead) {
        u8 d = dead, r = compose(d, c);
        dead = 0;
        if (r) { push(r); return; }
        push(d);
        if (c == ' ' || c == d) return;
    } else if (can_be_dead && (c == (u8)'´' || c == (u8)'ˇ' || c == (u8)'°' || c == (u8)'¨')) {
        dead = c;
        return;
    }
    push(c);
}

static void push_special(u16 k)
{
    if (shift_l || shift_r) k |= K_SHIFT;
    if (ctrl) k |= K_CTRL;
    if (alt) k |= K_ALT;
    push(k);
}

void kbd_irq(void)                                  /* spolecne i pro mys, bajty rozlisi stav radice */
{
    bool aux = inb(0x64) & 0x20;
    u8 b = inb(0x60);
    if (aux) mouse_byte(b); else kbd_scan(b);
}

void kbd_scan(u8 sc)
{
    if (sc == 0xE0) { ext = true; return; }
    if (sc == 0xE1) return;
    bool e = ext, down = !(sc & 0x80);
    ext = false;
    sc &= 0x7F;
    held[(e ? 128 : 0) + sc] = down;

    switch (sc) {
    case 0x2A: if (!e) shift_l = down; return;      /* E0 2A je falesny shift */
    case 0x36: if (!e) shift_r = down; return;
    case 0x1D: ctrl = down; return;
    case 0x38: if (e) altgr = down; else alt = down; return;
    }
    if (!down) return;
    kbd_count++;
    mouse_hide();
    if (sc == 0x3A) { kbd_caps = !kbd_caps; return; }
    if (sc == 0x45) { numlock = !numlock; return; }

    if (sc >= 0x47 && sc <= 0x53) {
        static const char pad[] = "789-456+1230.";
        static const u16 nav[] = { KEY_HOME, KEY_UP, KEY_PGUP, 0, KEY_LEFT, 0, KEY_RIGHT, 0,
                                   KEY_END, KEY_DOWN, KEY_PGDN, KEY_INS, KEY_DEL };
        if (sc == 0x53 && ctrl && (alt || altgr)) { want_reboot = true; return; }
        if (!e && (numlock || sc == 0x4A || sc == 0x4E)) push_char(pad[sc - 0x47], false);
        else if (nav[sc - 0x47]) push_special(nav[sc - 0x47]);
        return;
    }
    if (sc >= 0x3B && sc <= 0x44) { push_special(KEY_F1 + sc - 0x3B); return; }
    if (sc == 0x57) { push_special(KEY_F11); return; }
    if (sc == 0x58) { kbd_cz = !kbd_cz; dead = 0; return; }     /* F12 prepina CZ/US vsude */

    switch (sc) {
    case 0x01: dead = 0; push(KEY_ESC); return;
    case 0x0E: dead = 0; push(KEY_BS); return;
    case 0x0F: if (!alt) push(ctrl ? KEY_NEXTWIN : shift_l || shift_r ? KEY_TAB | K_SHIFT : KEY_TAB); return;     /* Alt+Tab patri Windows */
    case 0x1C: push(KEY_ENTER); return;
    case 0x39: if (ctrl) push(KEY_NEXTTAB); else push_char(' ', false); return;
    case 0x37: push_char('*', false); return;
    }
    if (e && sc == 0x35) { push_char('/', false); return; }

    if (ctrl && !alt && !altgr && sc >= 0x02 && sc <= 0x0A) { push(KEY_TAB1 + sc - 0x02); return; }     /* Ctrl+1 az 9 */
    int i = key_index(sc);
    if (i < 0) return;
    bool sh = shift_l || shift_r;
    u8 base = (kbd_cz ? cz_norm : us_norm)[i], c;
    if (kbd_cz && (altgr || (ctrl && alt))) {
        c = cz_altgr[i];
        if (c != ' ') push_char(c, false);
        return;
    }
    if (ctrl) {
        if (base >= 'a' && base <= 'z') {
            if (base == 'c') kbd_break = true;
            push(CTRL(base));
        }
        return;
    }
    if (alt) { if (base == 't') push(KEY_NEXTWIN); return; }
    c = sh ? (kbd_cz ? cz_shift : us_shift)[i] : base;
    if (kbd_caps) {
        if (!sh) c = toup(c);
        else if (toup(base) == c) c = base;         /* Caps + Shift = male */
    }
    push_char(c, kbd_cz);
}

bool kbd_down(int k)
{
    static const u8 nav[] = { 0x48, 0x50, 0x4B, 0x4D, 0x47, 0x4F, 0x49, 0x51, 0x52, 0x53 };     /* poradi od KEY_UP */
    if (k == K_SHIFT) return shift_l || shift_r;
    if (k == K_CTRL) return ctrl;
    if (k == K_ALT) return alt || altgr;
    if (k >= KEY_UP && k <= KEY_DEL) return held[128 + nav[k - KEY_UP]] || (!numlock && held[nav[k - KEY_UP]]);
    if (k >= KEY_F1 && k <= KEY_F10) return held[0x3B + k - KEY_F1];
    switch (k) {
    case KEY_F11: return held[0x57];
    case KEY_F12: return held[0x58];
    case KEY_ESC: return held[0x01];
    case KEY_BS: return held[0x0E];
    case KEY_TAB: return held[0x0F];
    case KEY_ENTER: return held[0x1C] || held[128 + 0x1C];
    case ' ': return held[0x39];
    }
    for (int sc = 0x02; sc <= 0x56; sc++) {         /* pismeno podle rozlozeni, na Shiftu a Caps Locku nezalezi */
        int i = key_index(sc);
        if (i >= 0 && held[sc] && ((u8)(kbd_cz ? cz_norm : us_norm)[i] == k || (u8)(kbd_cz ? cz_shift : us_shift)[i] == k)) return true;
    }
    return false;
}

void kbd_init(void)
{
    for (int i = 0; i < 64 && inb(0x64) & 1; i++) inb(0x60);
}

bool kbd_hit(void) { return qhead != qtail; }
void kbd_flush(void) { qtail = qhead; }

void (*key_wait_hook)(bool waiting);
bool kbd_full;

static int next_key(bool mouse)
{
    bool hook = key_wait_hook && !kbd_hit();
    if (hook) key_wait_hook(true);
    u32 idle = ticks;
    int k = 0;
    static bool locked;
    v_hold(false);                                  /* kdo ceka na klavesu, musi videt, co se nakreslilo */
    while (!kbd_hit()) {
        if ((k = mouse_get())) {
            int f = k == KEY_CLICK || k == KEY_DBLCLICK ? ui_footer_key(mouse_x, mouse_y) : 0;
            if (f) k = f; else if (!mouse) continue;
            break;
        }
        if ((int)(mouse_seen - idle) > 0) idle = mouse_seen;
        if (cfg.autolock && !locked && !ui_idle_hook && ticks - idle > (u32)cfg.autolock * 6000) {
            locked = true;                          /* necinnost: obrazovku po odemceni vrati auth_login() */
            if (auth_enabled()) { log_event("INFO", "stanice uzamčena po nečinnosti"); auth_login(true); }
            locked = false;
            idle = ticks;
            continue;
        }
        power_check();
        if (want_reboot) reboot();                  /* az tady, ne uprostred zapisu na disk */
        ui_idle();
        session_idle(idle);
        cpu_idle();
    }
    if (hook && key_wait_hook) key_wait_hook(false);
    if (!k) { k = queue[qtail]; qtail = (qtail + 1) % QSIZE; }
    if (!kbd_full) {                                /* mimo editor nemaji Shift+Tab a Alt+sipky zvlastni vyznam */
        if (k == (KEY_TAB | K_SHIFT)) k = KEY_TAB;
        k &= ~K_ALT;
    }
    return k;
}

int getkey(void) { return next_key(false); }
int getkey_mouse(void) { return next_key(true); }
