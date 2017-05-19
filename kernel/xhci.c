/* USB klavesnice a mys pres radic xHCI. Potrebuje je jen start z UEFI: pod BIOSem je za klavesnici PS/2 vydava
 * sam BIOS a na radic se nesaha. Umi klavesnice primo v pocitaci i za rozbocovacem a pripojeni za chodu. */
#include "kernel.h"

#define RN 256                                      /* polozek v kruhu (4 KB) */
#define MAXHC 4
#define MAXKB 8
typedef struct { volatile u32 *t; int i; u32 cyc; } Ring;
typedef struct {
    volatile u32 *op, *rt, *db;
    u32 *dcbaa;
    Ring cmd, ev;
    int ports, ctx;                                 /* ctx = slov v jednom kontextu (8 nebo 16) */
    u32 got[4];                                     /* posledni udalost, na kterou se ceka */
    bool have;
    Ring ep0[64];
    volatile u32 *out[64];
} Hc;
typedef struct { Hc *h; int slot, dci; bool mouse; Ring r; u8 *buf; u8 old[8]; } Kb;
typedef struct { Hc *h; int slot, port, speed, depth, tts, ttp; u32 route; int last; } Dev;     /* last = nejvyssi pouzity kanal */

static Hc *hc[MAXHC];
static int nhc, nkb;
static Kb kb[MAXKB];
static volatile bool busy;                          /* hlavni program prave mluvi s radicem */

/* ---- klavesy ---- */
static const u8 scan[0x66] = {                      /* cislo klavesy v USB -> sada 1; +0x80 = s predponou E0 */
    0, 0, 0, 0, 0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26,
    0x32, 0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C, 0x02, 0x03,
    0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x1C, 0x01, 0x0E, 0x0F, 0x39, 0x0C, 0x0D, 0x1A,
    0x1B, 0x2B, 0x2B, 0x27, 0x28, 0x29, 0x33, 0x34, 0x35, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40,
    0x41, 0x42, 0x43, 0x44, 0x57, 0x58, 0xB7, 0x46, 0, 0xD2, 0xC7, 0xC9, 0xD3, 0xCF, 0xD1, 0xCD,
    0xCB, 0xD0, 0xC8, 0x45, 0xB5, 0x37, 0x4A, 0x4E, 0x9C, 0x4F, 0x50, 0x51, 0x4B, 0x4C, 0x4D, 0x47,
    0x48, 0x49, 0x52, 0x53, 0x56, 0xDD };
static const u8 mods[8] = { 0x1D, 0x2A, 0x38, 0xDB, 0x9D, 0x36, 0xB8, 0xDC };
static u8  rep;                                     /* drzena klavesa se opakuje */
static u32 rep_at;

static void send(u8 code, bool down)
{
    if (!code) return;
    if (code & 0x80) kbd_scan(0xE0);
    kbd_scan((code & 0x7F) | (down ? 0 : 0x80));
}

static bool in(const u8 *r, u8 k) { for (int i = 2; i < 8; i++) if (r[i] == k) return true; return false; }

static void report(Kb *k, const u8 *n, int len)
{
    if (k->mouse) { mouse_move((signed char)n[1], (signed char)n[2], n[0] & 1, len > 3 ? -(signed char)n[3] : 0); return; }
    if (n[2] == 1) return;                          /* prilis mnoho klaves najednou */
    for (int i = 0; i < 8; i++) if ((n[0] ^ k->old[0]) >> i & 1) send(mods[i], n[0] >> i & 1);
    for (int i = 2; i < 8; i++) if (k->old[i] > 3 && k->old[i] < sizeof scan && !in(n, k->old[i])) {
        send(scan[k->old[i]], false);
        if (rep == scan[k->old[i]]) rep = 0;
    }
    for (int i = 2; i < 8; i++) if (n[i] > 3 && n[i] < sizeof scan && !in(k->old, n[i])) {
        send(scan[n[i]], true);
        rep = scan[n[i]] == 0x3A || scan[n[i]] == 0x45 ? 0 : scan[n[i]];
        rep_at = ticks + 45;
    }
    memcpy(k->old, n, 8);
}

/* ---- kruhy ---- */
static bool ring_new(Ring *r) { r->t = dma_alloc(4096); r->i = 0; r->cyc = 1; return r->t; }

static void ring_put(Ring *r, u32 a, u32 b, u32 c, u32 d)
{
    volatile u32 *t = r->t + r->i * 4;
    t[0] = a; t[1] = b; t[2] = c;
    __asm__ volatile("" ::: "memory");
    t[3] = d | r->cyc;
    if (++r->i == RN - 1) {                         /* posledni polozka vraci na zacatek */
        t += 4;
        t[0] = (u32)r->t; t[1] = 0; t[2] = 0;
        t[3] = 6 << 10 | 2 | r->cyc;
        r->i = 0;
        r->cyc ^= 1;
    }
}

static void listen(Kb *k, u32 buf)                  /* zprav ceka vic najednou, aby se mezi tiky zadna neztratila */
{
    ring_put(&k->r, buf, 0, 8, 1 << 10 | 1 << 5 | 1 << 2);
    k->h->db[k->slot] = k->dci;
}

static void events(Hc *h)                           /* zpracuje, co radic hlasi */
{
    Ring *r = &h->ev;
    bool any = false;
    for (int n = 0; n < RN; n++) {
        volatile u32 *t = r->t + r->i * 4;
        if ((t[3] & 1) != r->cyc) break;
        u32 e[4] = { t[0], t[1], t[2], t[3] };
        any = true;
        if (++r->i == RN) { r->i = 0; r->cyc ^= 1; }
        int type = e[3] >> 10 & 63, slot = e[3] >> 24, ep = e[3] >> 16 & 31;
        Kb *k = NULL;
        for (int i = 0; i < nkb; i++) if (type == 32 && kb[i].h == h && kb[i].slot == slot && kb[i].dci == ep) k = &kb[i];
        if (k) {
            u32 code = e[2] >> 24;
            u32 at = (e[0] - (u32)k->r.t) / 16;
            if ((code == 1 || code == 13) && at < RN) {
                u32 p = k->r.t[at * 4];
                u8 b[8];
                memcpy(b, (const void *)p, 8);
                report(k, b, 8 - (int)(e[2] & 0xFFFFFF));
                listen(k, p);
            }
            else { static const u8 none[8]; report(k, none, 3); }   /* odpojena */
        } else if (type == 32 || type == 33) { memcpy(h->got, e, sizeof e); h->have = true; }
    }
    if (any) {
        h->rt[0x38 / 4] = (u32)(r->t + r->i * 4) | 8;
        h->rt[0x3C / 4] = 0;
    }
}

static int await(Hc *h, u32 limit)                  /* kod vysledku; 1 = hotovo, 0 = nic neprislo */
{
    for (u32 s = ticks; ticks - s < limit; ) {
        events(h);
        if (h->have) { h->have = false; return h->got[2] >> 24; }
    }
    return 0;
}

static int command(Hc *h, u32 a, u32 d)
{
    h->have = false;
    ring_put(&h->cmd, a, 0, 0, d);
    h->db[0] = 0;
    return await(h, 200);
}

/* pozadavek na ridici kanal zarizeni; vrati true, kdyz se povedl */
static bool control(Hc *h, int slot, u8 type, u8 req, u16 val, u16 idx, void *buf, u16 len)
{
    Ring *r = &h->ep0[slot];
    h->have = false;
    ring_put(r, type | req << 8 | val << 16, idx | len << 16, 8, 2 << 10 | 1 << 6 | (len ? (type & 0x80 ? 3 : 2) << 16 : 0));
    if (len) ring_put(r, (u32)buf, 0, len, 3 << 10 | (type & 0x80 ? 1 << 16 : 0));
    ring_put(r, 0, 0, 0, 4 << 10 | 1 << 5 | (len && type & 0x80 ? 0 : 1 << 16));
    h->db[slot] = 1;
    int c = await(h, 100);
    if (c == 1 || c == 13) return true;
    if (c) {                                        /* odmitnuty pozadavek zastavi kanal, znovu ho rozjet */
        command(h, 0, 14 << 10 | 1 << 16 | (u32)slot << 24);
        command(h, (u32)(r->t + r->i * 4) | r->cyc, 16 << 10 | 1 << 16 | (u32)slot << 24);
    }
    return false;
}

/* ---- zarizeni ---- */
static void attach(Dev d);

static u32 *input(Hc *h, const Dev *d, int entries, u32 add)      /* vstupni kontext se zakladem o zarizeni */
{
    static u32 *in;
    if (!in && !(in = dma_alloc(4096))) return NULL;
    memset(in, 0, 4096);
    in[1] = add;
    u32 *s = in + h->ctx;
    s[0] = d->route | (u32)d->speed << 20 | (u32)entries << 27;
    s[1] = d->port << 16;
    s[2] = d->tts | d->ttp << 8;
    return in;
}

static void hub(Dev d)
{
    static u8 b[64] __attribute__((aligned(64)));
    Hc *h = d.h;
    if (d.speed >= 4 || d.depth >= 5) return;       /* klavesnice jsou vzdy v casti USB 2 */
    if (!control(h, d.slot, 0xA0, 6, 0x2900, 0, b, 9)) return;
    int n = b[2], delay = b[5] * 2 / 10 + 12;
    u32 *c = input(h, &d, 1, 1);
    if (!c) return;
    c[h->ctx] |= 1 << 26;
    c[h->ctx + 1] |= (u32)n << 24;
    if (command(h, (u32)c, 12 << 10 | (u32)d.slot << 24) != 1) return;
    for (int p = 1; p <= n; p++) control(h, d.slot, 0x23, 3, 8, p, NULL, 0);        /* napajeni */
    cpu_sleep(delay);
    for (int p = 1; p <= n && p < 16; p++) {
        if (!control(h, d.slot, 0xA3, 0, 0, p, b, 4) || !(b[0] & 1)) continue;
        control(h, d.slot, 0x23, 3, 4, p, NULL, 0);                                 /* reset */
        for (int i = 0; i < 20; i++) { cpu_sleep(2); if (!control(h, d.slot, 0xA3, 0, 0, p, b, 4) || b[2] & 16) break; }
        control(h, d.slot, 0x23, 1, 20, p, NULL, 0);
        control(h, d.slot, 0x23, 1, 16, p, NULL, 0);
        cpu_sleep(2);
        Dev k = d;
        k.speed = b[1] & 2 ? 2 : b[1] & 4 ? 3 : 1;
        k.route = d.route | (u32)p << 4 * d.depth;
        k.depth++;
        if (k.speed != 3 && d.speed == 3) { k.tts = d.slot; k.ttp = p; }
        if (k.speed == 3) k.tts = k.ttp = 0;
        attach(k);
    }
}

static void keyboard(Dev *dev, int iface, int ep, int size, int every, bool mouse)
{
    Dev d = *dev;
    Hc *h = d.h;
    if (nkb == MAXKB) return;
    Kb *k = &kb[nkb];
    memset(k, 0, sizeof *k);
    k->h = h;
    k->slot = d.slot;
    k->mouse = mouse;
    k->dci = (ep & 15) * 2 + 1;
    if (!ring_new(&k->r) || !(k->buf = dma_alloc(32 * 8))) return;
    int iv = every ? every - 1 : 0;
    if (d.speed < 3) for (iv = 3; iv < 10 && 1 << (iv + 1) <= every * 8; iv++) { }
    if (k->dci > dev->last) dev->last = k->dci;
    u32 *c = input(h, &d, dev->last, 1 | 1u << k->dci);
    if (!c) return;
    u32 *e = c + h->ctx * (k->dci + 1);
    e[0] = (u32)iv << 16;
    e[1] = 3 << 1 | 7 << 3 | (u32)size << 16;
    e[2] = (u32)k->r.t | 1;
    e[4] = 8 | (u32)size << 16;
    if (command(h, (u32)c, 12 << 10 | (u32)d.slot << 24) != 1) return;
    control(h, d.slot, 0x21, 0x0B, 0, iface, NULL, 0);      /* jednoduchy protokol, 8 bajtu */
    control(h, d.slot, 0x21, 0x0A, 0, iface, NULL, 0);      /* hlasit jen zmeny */
    nkb++;
    for (int i = 0; i < 32; i++) listen(k, (u32)k->buf + i * 8);
}

static void attach(Dev d)
{
    static u8 b[1024] __attribute__((aligned(64)));
    Hc *h = d.h;
    if (command(h, 0, 9 << 10) != 1) return;
    d.slot = h->got[3] >> 24;
    if (d.slot >= 64 || !ring_new(&h->ep0[d.slot]) || !(h->out[d.slot] = dma_alloc(4096))) return;
    h->dcbaa[d.slot * 2] = (u32)h->out[d.slot];
    static const u16 mps[6] = { 8, 8, 8, 64, 512, 512 };
    u32 *c = input(h, &d, 1, 3);
    if (!c) return;
    u32 *e = c + h->ctx * 2;
    e[1] = 3 << 1 | 4 << 3 | (u32)mps[d.speed > 5 ? 5 : d.speed] << 16;
    e[2] = (u32)h->ep0[d.slot].t | 1;
    e[4] = 8;
    if (command(h, (u32)c, 11 << 10 | (u32)d.slot << 24) != 1) return;
    cpu_sleep(1);
    if (!control(h, d.slot, 0x80, 6, 0x0100, 0, b, 8)) return;
    if (d.speed == 1 && b[7] != 8) {                /* plna rychlost: velikost paketu je az v popisu */
        c = input(h, &d, 1, 2);
        c[h->ctx * 2 + 1] = 3 << 1 | 4 << 3 | (u32)b[7] << 16;
        command(h, (u32)c, 13 << 10 | (u32)d.slot << 24);
    }
    u8 cls = b[4];
    if (!control(h, d.slot, 0x80, 6, 0x0200, 0, b, 9)) return;
    int len = b[2] | b[3] << 8, cfg = b[5];
    if (len > (int)sizeof b) len = sizeof b;
    if (!control(h, d.slot, 0x80, 6, 0x0200, 0, b, len) || !control(h, d.slot, 0, 9, cfg, 0, NULL, 0)) return;
    if (cls == 9) { hub(d); return; }
    static u8 desc[1024];
    memcpy(desc, b, len);
    int iface = -1, had = 0;
    bool mouse = false;
    for (int i = 0; i + 1 < len && desc[i] > 1; i += desc[i]) {
        const u8 *p = desc + i;
        if (p[1] == 4) {                            /* prijimac bezdratove sady ma oboji, kazde ve svem rozhrani */
            mouse = p[7] == 2;
            iface = p[5] == 3 && p[6] == 1 && (p[7] == 1 || p[7] == 2) && !(had >> p[7] & 1) ? p[2] : -1;
        }
        if (p[1] == 5 && iface >= 0 && p[2] & 0x80 && (p[3] & 3) == 3) {
            keyboard(&d, iface, p[2], (p[4] | p[5] << 8) & 0x7FF, p[6], mouse);
            had |= mouse ? 4 : 2;                   /* dalsi rozhrani uz jsou jen multimedialni klavesy */
            iface = -1;
        }
    }
}

/* ---- porty a radic ---- */
static void port(Hc *h, int n)
{
    volatile u32 *p = h->op + (0x400 + (n - 1) * 16) / 4;
    if (!(*p & 1)) { *p = (*p & 0x0E00C3E0) | 1 << 17; return; }
    if (!(*p & 2)) {                                /* USB 2 se zapne az resetem */
        *p = (*p & 0x0E00C3E0) | 1 << 4;
        disk_wait(p, 1 << 21, 1 << 21, 50);
    }
    *p = (*p & 0x0E00C3E0) | 0xFE << 16;            /* potvrdit zmeny */
    cpu_sleep(2);
    if (!(*p & 2)) return;
    Dev d = { h, 0, n, *p >> 10 & 15, 0, 0, 0, 0, 0 };
    if (d.speed) attach(d);
}

static void start(const PciDev *p)
{
    volatile u32 *cap = (u32 *)pci_bar(p, 0);
    Hc *h = cap ? dma_alloc(sizeof *h) : NULL;
    if (!h || nhc == MAXHC) return;
    pci_enable(p);
    u32 cp = cap[4], s2 = cap[2];
    h->op = cap + (cap[0] & 255) / 4;
    h->db = cap + cap[5] / 4;
    h->rt = cap + cap[6] / 4;
    h->ports = cap[1] >> 24;
    h->ctx = cp & 4 ? 16 : 8;
    for (volatile u32 *x = cap + (cp >> 16); cp >> 16; x += *x >> 8 & 255) {        /* prevzit od firmwaru */
        if ((*x & 255) == 1) {
            *x |= 1 << 24;
            disk_wait(x, 1 << 16, 0, 100);
            x[1] = (x[1] & 0x1F1FEE) | 0xE0000000;  /* zadna SMI */
        }
        if (!(*x >> 8 & 255)) break;
    }
    h->op[0] &= ~1u;
    disk_wait(&h->op[1], 1, 1, 10);
    h->op[0] |= 2;
    if (!disk_wait(&h->op[0], 2, 0, 100) || !disk_wait(&h->op[1], 1 << 11, 0, 100)) return;
    if (!(h->op[2] & 1)) return;                    /* chce jine stranky nez 4 KB */
    h->dcbaa = dma_alloc(4096);
    u32 *erst = dma_alloc(4096), *sp = dma_alloc(4096);
    if (!sp || !ring_new(&h->cmd) || !ring_new(&h->ev)) return;
    u32 ns = (s2 >> 21 & 31) << 5 | s2 >> 27;       /* pracovni stranky pro radic */
    for (u32 i = 0; i < ns && i < 512; i++) if (!(sp[i * 2] = (u32)dma_alloc(4096))) return;
    if (ns) h->dcbaa[0] = (u32)sp;
    u32 slots = cap[1] & 255;
    h->op[14] = slots > 63 ? 63 : slots;
    h->op[12] = (u32)h->dcbaa; h->op[13] = 0;
    h->op[6] = (u32)h->cmd.t | 1; h->op[7] = 0;
    erst[0] = (u32)h->ev.t; erst[2] = RN;
    h->rt[0x28 / 4] = 1;
    h->rt[0x38 / 4] = (u32)h->ev.t; h->rt[0x3C / 4] = 0;
    h->rt[0x30 / 4] = (u32)erst; h->rt[0x34 / 4] = 0;
    h->op[0] |= 1;
    if (!disk_wait(&h->op[1], 1, 0, 50)) return;
    for (int i = 1; i <= h->ports; i++) { volatile u32 *q = h->op + (0x400 + (i - 1) * 16) / 4; if (!(*q & 1 << 9)) *q = (*q & 0x0E00C3E0) | 1 << 9; }
    cpu_sleep(15);
    hc[nhc++] = h;
    for (int i = 1; i <= h->ports; i++) port(h, i);
}

void xhci_init(void)
{
    busy = true;
    for (int i = 0; i < npci; i++) if (pci[i].cls == 0x0C03 && pci[i].pi == 0x30) start(&pci[i]);
    busy = false;
    int m = 0;
    for (int i = 0; i < nkb; i++) m += kb[i].mouse;
    klog("usb: řadičů xHCI %d, klávesnic %d, myší %d", nhc, nkb - m, m);
}

void xhci_tick(void)                                /* 100x za sekundu z preruseni */
{
    if (busy) return;
    for (int i = 0; i < nhc; i++) events(hc[i]);
    if (rep && (int)(ticks - rep_at) >= 0) { send(rep, true); rep_at = ticks + 3; }
}

void xhci_poll(void)                                /* z hlavniho programu: klavesnice pripojena za chodu */
{
    static u32 last;
    if (!nhc || ticks - last < 50) return;
    last = ticks;
    for (int i = 0; i < nhc; i++)
        for (int n = 1; n <= hc[i]->ports; n++)
            if (hc[i]->op[(0x400 + (n - 1) * 16) / 4] & 1 << 17) { busy = true; port(hc[i], n); busy = false; }
}
