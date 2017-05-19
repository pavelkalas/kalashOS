/* Mys: PS/2 (i ta, kterou pod BIOSem vydava za PS/2 USB mys), USB pod UEFI (hlasi ji xhci.c)
 * a vmmouse ve virtualnich pocitacich, kde ukazatel sleduje mys hostitele a nemusi se zachytavat.
 * Ukazatel je znak s prohozenymi barvami. Udalosti maji vlastni frontu, klavesam neprekazeji. */
#include "kernel.h"

int  mouse_x, mouse_y;                              /* misto posledni vyzvednute udalosti, ve znacich */
volatile u32 mouse_seen;                            /* kdy se mys naposled pohnula */
static bool ps2, wheel, vmm;
static volatile int px, py;                         /* v bodech, znak ma 8x16 */
static volatile u8 buttons;
static volatile bool visible;

typedef struct { u16 k; u8 x, y; u32 at; } Event;
#define NEV 64
static volatile Event q[NEV];
static volatile u32 head, tail;

static void push(u16 k)
{
    u8 x = px / 8, y = py / 16;
    if (k == KEY_DRAG && head != tail && q[(head + NEV - 1) % NEV].k == KEY_DRAG) head = (head + NEV - 1) % NEV;    /* staci posledni misto */
    if ((head + 1) % NEV == tail) return;
    volatile Event *e = &q[head];
    e->k = k; e->x = x; e->y = y; e->at = ticks;
    head = (head + 1) % NEV;
}

static void event(int x, int y, u8 b, int dz)       /* z preruseni; nova poloha v bodech */
{
    static u32 last;
    static int lx, ly;
    int ox = px / 8, oy = py / 16;
    int mx = scr_w * 8 - 1, my = scr_h * 16 - 1;
    px = x < 0 ? 0 : x > mx ? mx : x;
    py = y < 0 ? 0 : y > my ? my : y;
    bool moved = px / 8 != ox || py / 16 != oy;
    mouse_seen = ticks;
    visible = true;
    if (b & ~buttons & 1) {
        bool two = last && ticks - last < 45 && lx == px / 8 && ly == py / 16;
        push(two ? KEY_DBLCLICK : KEY_CLICK);
        last = two ? 0 : ticks;
        lx = px / 8; ly = py / 16;
    } else if (b & 1 && moved) push(KEY_DRAG);
    if (dz) push(dz < 0 ? KEY_WHEELUP : KEY_WHEELDN);
    buttons = b;
}

void mouse_move(int dx, int dy, u8 b, int dz) { event(px + dx, py + dy, b, dz); }

/* ---- vmmouse: dvirka VMware, umi je i QEMU; poloha je v 65535inach obrazovky ---- */
static u32 vm(u32 cmd, u32 arg, u32 *b, u32 *c, u32 *d)
{
    u32 a = 0x564D5868;
    *b = arg; *c = cmd; *d = 0x5658;
    __asm__ volatile("inl %%dx, %%eax" : "+a"(a), "+b"(*b), "+c"(*c), "+d"(*d));
    return a;
}

static bool in_vm(void)
{
    u32 a, b, c = 0, d;
    __asm__ volatile("pushfl; popl %0; movl %0, %1; xorl $0x200000, %0; pushl %0; popfl; pushfl; popl %0; pushl %1; popfl" : "=&r"(a), "=&r"(b));
    if (!((a ^ b) & 0x200000)) return false;        /* 486 bez CPUID */
    a = 1;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
    return c >> 31;
}

static bool vm_start(void)
{
    u32 b, c, d;
    if (vm(10, ~0u, &b, &c, &d) == 0xFFFFFFFF || b != 0x564D5868) return false;
    vm(41, 0x45414552, &b, &c, &d);                 /* zapnout */
    if (!(vm(40, 0, &b, &c, &d) & 0xFFFF)) return false;
    if (vm(39, 1, &b, &c, &d) != 0x3442554A) return false;
    vm(41, 0x53424152, &b, &c, &d);                 /* chceme skutecnou polohu, ne posuny */
    return true;
}

static bool vm_read(void)                           /* true = pohyb prisel tudy */
{
    static u32 last;
    u32 b, c, d;
    for (int i = 0; i < 32; i++) {
        u32 s = vm(40, 0, &b, &c, &d);
        if (s >> 16 == 0xFFFF) { vmm = vm_start(); break; }
        if ((s & 0xFFFF) < 4) break;
        u32 a = vm(39, 4, &b, &c, &d);
        last = ticks;
        if (a >> 16 & 1) mouse_move((int)b, -(int)c, a >> 5 & 1, (signed char)d);
        else event((b & 0xFFFF) * scr_w / 8192, (c & 0xFFFF) * scr_h / 4096, a >> 5 & 1, (signed char)d);
    }
    return last && ticks - last < 10;
}

/* ---- PS/2 ---- */
void mouse_byte(u8 v)
{
    static u8 p[4];
    static int n;
    static u32 at;
    if (!ps2) return;
    if (ticks - at > 5) n = 0;                      /* ztraceny bajt: zacit znovu */
    at = ticks;
    if (!n && !(v & 8)) return;
    p[n++] = v;
    if (n < (wheel ? 4 : 3)) return;
    n = 0;
    if (vmm && vm_read()) return;                   /* paket jen oznamuje, ze je co cist */
    if (p[0] & 0xC0) return;
    int dz = wheel ? (signed char)(p[3] << 4) >> 4 : 0;
    mouse_move(p[1] - (p[0] << 4 & 0x100), (p[0] << 3 & 0x100) - p[2], p[0] & 1, dz);
}

static bool ready(u8 mask, u8 want) { for (int i = 0; i < 40000; i++) if ((inb(0x64) & mask) == want) return true; return false; }
static bool ctl(u8 c) { if (!ready(2, 0)) return false; outb(0x64, c); return ready(2, 0); }

static int reply(void)                              /* bajt od mysi, klavesy mezitim patri klavesnici */
{
    for (int i = 0; i < 8; i++) {
        if (!ready(1, 1)) return -1;
        bool aux = inb(0x64) & 0x20;
        u8 b = inb(0x60);
        if (aux) return b;
        kbd_scan(b);
    }
    return -1;
}

static bool tell(u8 b) { if (!ctl(0xD4)) return false; outb(0x60, b); return reply() == 0xFA; }

static bool config(u8 set, u8 clear)
{
    ctl(0xAD);
    for (int i = 0; i < 32 && inb(0x64) & 1; i++) inb(0x60);
    bool ok = ctl(0x20) && ready(1, 1);
    u8 c = ok ? inb(0x60) : 0;
    if (ok && (ok = ctl(0x60))) { outb(0x60, (c | set) & ~clear); ready(2, 0); }
    ctl(0xAE);
    return ok;
}

void mouse_init(void)
{
    px = scr_w * 4;
    py = scr_h * 8;
    if (efi.magic && !efi_ps2) return;
    if (inb(0x64) == 0xFF) return;
    __asm__ volatile("cli");
    if (ctl(0xA8) && config(efi.magic ? 0 : 2, 0x20) && tell(0xF6)) {
        static const u8 magic[] = { 0xF3, 200, 0xF3, 100, 0xF3, 80 };      /* po teto posloupnosti se mys s koleckem prizna */
        for (unsigned i = 0; i < sizeof magic; i++) tell(magic[i]);
        wheel = tell(0xF2) && reply() == 3;
        tell(0xF3); tell(100);
        ps2 = tell(0xF4);
    }
    if (!ps2) { config(0, 2); ctl(0xA7); }
    __asm__ volatile("sti");
    if (!ps2) return;
    if (!efi.magic) irq_enable(12);
    vmm = in_vm() && vm_start();
    klog("mouse: %s%s", vmm ? "virtuální (vmmouse)" : "PS/2", wheel ? ", s kolečkem" : "");
}

/* ---- pro hlavni program ---- */
int mouse_get(void)                                 /* dalsi udalost, 0 = nic */
{
    while (head != tail) {
        volatile Event *e = &q[tail];
        int k = e->k;
        mouse_x = e->x;
        mouse_y = e->y;
        bool old = ticks - e->at > 100;             /* kliknuti z doby, kdy nikdo necekal, uz neplati */
        tail = (tail + 1) % NEV;
        if (!old) return k;
    }
    return 0;
}

void mouse_state(int *x, int *y, int *b) { *x = px / 8; *y = py / 16; *b = buttons; }
void mouse_hide(void) { visible = false; }            /* pri psani ukazatel zmizi */
void mouse_draw(void) { v_mouse(visible ? py / 16 * scr_w + px / 8 : -1); }
