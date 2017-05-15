/* KalashOS - zavadec pro UEFI (\EFI\BOOT\BOOTX64.EFI, 64 bitu). Z oddilu, ze ktereho ho firmware spustil,
 * nacte bootsektor a jadro, zjisti obraz, pamet a rychlost procesoru a preda rizeni 32bitovemu jadru.
 * Z instalacniho media nacte do pameti cely svazek, protoze flashku by pak jadro bez BIOSu nemelo cim cist.
 * Preklada se bez knihoven do ploche binarky, hlavicku PE dela boot/efihead.asm; zadna staticka data s adresami. */
#include <stdint.h>
#include <stddef.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
#define API __attribute__((ms_abi))
typedef struct { u32 a; u16 b, c; u8 d[8]; } Guid;

typedef struct { u32 rev; u8 pad[4]; void *parent, *st, *dev; } Loaded;
typedef struct { u32 id; u8 removable, present, part, ro, cache; u8 pad[3]; u32 bsize, align; u64 last; } Media;
typedef struct Block { u64 rev; Media *m; void *reset; u64 (API *read)(struct Block *, u32, u64, u64, void *); } Block;
typedef struct { u32 ver, w, h, fmt, mask[4], stride; } ModeInfo;
typedef struct { u32 max, cur; ModeInfo *info; u64 isize, fb, fbsize; } GopMode;
typedef struct Gop { u64 (API *query)(struct Gop *, u32, u64 *, ModeInfo **); u64 (API *set)(struct Gop *, u32); void *blt; GopMode *mode; } Gop;
typedef struct Out { void *reset; u64 (API *print)(struct Out *, const u16 *); } Out;
typedef struct { u32 type, pad; u64 at, virt, pages, attr; } Mem;
typedef struct {
    u8 hdr[24]; void *tpl[2];
    u64 (API *alloc_pages)(int, int, u64, u64 *);
    void *free_pages;
    u64 (API *memory_map)(u64 *, void *, u64 *, u64 *, u32 *);
    u64 (API *alloc_pool)(int, u64, void **);
    void *a[10];                                    /* FreePool az UninstallProtocolInterface */
    u64 (API *handle_protocol)(void *, const Guid *, void **);
    void *b[9];                                     /* Reserved az UnloadImage */
    u64 (API *exit_bs)(void *, u64);
    void *c;
    u64 (API *stall)(u64);
    u64 (API *watchdog)(u64, u64, u64, void *);
    void *d[7];                                     /* ConnectController az LocateHandleBuffer */
    u64 (API *locate)(const Guid *, void *, void **);
} Boot;
typedef struct { Guid g; void *p; } Config;
typedef struct {
    u8 hdr[24]; void *vendor; u64 rev; void *inh, *in, *outh; Out *out; void *errh, *err, *rt; Boot *bs; u64 n; Config *cfg;
} System;

/* totez cte kernel/efi.c na adrese 0x7E00 */
typedef struct { u32 magic, fb, fb_hi, w, h, stride, ram, ram_secs, rsdp, mem_kb, tsc_khz; } Info;

extern const u8 tramp[], tramp_end[];
void enter(u32 kernel, u32 bytes) __attribute__((noreturn, sysv_abi));

void *memcpy(void *d, const void *s, size_t n) { u8 *a = d; const u8 *b = s; while (n--) *a++ = *b++; return d; }
void *memset(void *d, int c, size_t n) { u8 *a = d; while (n--) *a++ = c; return d; }
static u32 rd32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static u16 rd16(const u8 *p) { return p[0] | p[1] << 8; }
static u64 tsc(void) { u32 a, d; __asm__ volatile("rdtsc" : "=a"(a), "=d"(d)); return (u64)d << 32 | a; }
static int same(const Guid *a, const Guid *b)
{
    const u8 *x = (const u8 *)a, *y = (const u8 *)b;
    for (int i = 0; i < 16; i++) if (x[i] != y[i]) return 0;
    return 1;
}

static u64 stop(System *st, const u16 *msg)
{
    st->out->print(st->out, u"\r\nKalashOS: ");
    st->out->print(st->out, msg);
    st->bs->stall(8000000);
    return 1;
}

/* souvisla volna pamet v mezich, co nejvys; vrati adresu, 0 = neni */
static u32 room(Boot *bs, u8 *map, u64 max, u64 bytes, u64 lo, u64 hi)
{
    u64 size = max, key, dsz, best = 0;
    u32 ver;
    bytes = (bytes + 4095) & ~4095ull;
    if (bs->memory_map(&size, map, &key, &dsz, &ver)) return 0;
    for (u64 i = 0; i + dsz <= size; i += dsz) {
        Mem *m = (Mem *)(map + i);
        u64 a = m->at, e = a + m->pages * 4096;
        if (m->type != 7) continue;
        if (a < lo) a = lo;
        if (e > hi) e = hi;
        if (e > a && e - a >= bytes && e - bytes > best) best = e - bytes;
    }
    if (!best || bs->alloc_pages(2, 2, bytes / 4096, &best)) return 0;
    return best;
}

/* mimo 256-768 MB, tam si jadro mapuje zarizeni s adresami nad 4 GB (kernel/efi.c) */
static u32 place(Boot *bs, u8 *map, u64 max, u64 bytes)
{
    u32 a = room(bs, map, max, bytes, 0x30000000, 0xFFF00000);
    return a ? a : room(bs, map, max, bytes, 0x04000000, 0x10000000);
}

static int load(Block *b, u64 lba, u32 secs, u32 to)          /* po 512 bajtech; CD ma sektory 2048, lba na ne vzdy vyjde */
{
    u32 k = b->m->bsize / 512;
    for (u32 i = 0; i < secs; i += 2048) {
        u32 n = secs - i < 2048 ? (secs - i + k - 1) / k * k : 2048;
        if (b->read(b, b->m->id, (lba + i) / k, (u64)n * 512, (void *)(u64)(to + i * 512))) return 0;
    }
    return 1;
}

static void video(Gop *g, const u8 *vbr, Info *f)   /* rozliseni ze SETTINGS, jinak 1024x768 nebo nejblizsi vetsi */
{
    u32 w = rd16(vbr + 502), h = rd16(vbr + 504), best = 0xFFFFFFFF, size = 0xFFFFFFFF;
    if (w < 640 || h < 400) { w = 1024; h = 768; }
    for (u32 i = 0; i < g->mode->max; i++) {
        ModeInfo *m;
        u64 n;
        if (g->query(g, i, &n, &m) || m->fmt > 1 || m->w < w || m->h < h || m->w * m->h >= size) continue;
        best = i;
        size = m->w * m->h;
    }
    if (best != 0xFFFFFFFF && best != g->mode->cur) g->set(g, best);
    f->fb = g->mode->fb;
    f->fb_hi = g->mode->fb >> 32;
    f->w = g->mode->info->w;
    f->h = g->mode->info->h;
    f->stride = g->mode->info->stride | (g->mode->info->fmt == 0 ? 1u << 31 : 0);     /* prohozena cervena a modra */
}

API u64 efi_main(void *image, System *st)
{
    static const Guid g_loaded = { 0x5B1B31A1, 0x9562, 0x11D2, { 0x8E, 0x3F, 0, 0xA0, 0xC9, 0x69, 0x72, 0x3B } };
    static const Guid g_block = { 0x964E5B21, 0x6459, 0x11D2, { 0x8E, 0x39, 0, 0xA0, 0xC9, 0x69, 0x72, 0x3B } };
    static const Guid g_gop = { 0x9042A9DE, 0x23DC, 0x4A38, { 0x96, 0xFB, 0x7A, 0xDE, 0xD0, 0x80, 0x51, 0x6A } };
    static const Guid g_acpi2 = { 0x8868E871, 0xE4F1, 0x11D3, { 0xBC, 0x22, 0, 0x80, 0xC7, 0x3C, 0x88, 0x81 } };
    static const Guid g_acpi1 = { 0xEB9D2D30, 0x2D88, 0x11D3, { 0x9A, 0x16, 0, 0x90, 0x27, 0x3F, 0xC1, 0x4D } };
    Boot *bs = st->bs;
    Loaded *me;
    Block *blk;
    Gop *gop;
    u8 *vbr, *map;
    u64 max = 256 * 1024;
    Info f;
    memset(&f, 0, sizeof f);
    f.magic = 0x4946454B;
    bs->watchdog(0, 0, 0, NULL);
    if (bs->alloc_pool(2, 8192, (void **)&vbr) || bs->alloc_pool(2, max, (void **)&map)) return stop(st, u"došla paměť");
    if (bs->handle_protocol(image, &g_loaded, (void **)&me) || bs->handle_protocol(me->dev, &g_block, (void **)&blk) || blk->m->bsize < 512 || blk->m->bsize > 4096)
        return stop(st, u"disk nejde číst");
    vbr = (u8 *)(((u64)vbr + 4095) & ~4095ull);     /* radice chteji zarovnanou pamet */
    if (blk->read(blk, blk->m->id, 0, blk->m->bsize, vbr) || rd16(vbr + 510) != 0xAA55) return stop(st, u"chybí bootsektor svazku");
    if (bs->locate(&g_gop, NULL, (void **)&gop)) return stop(st, u"grafika nenalezena");

    u32 krel = rd32(vbr + 494), ksecs = rd16(vbr + 498), total = krel + 896 + 1024, kernel;
    if (rd32(vbr + 32) > total) total = rd32(vbr + 32);
    if (rd16(vbr + 19) > total) total = rd16(vbr + 19);
    total = (total + 7) & ~7u;
    if (!ksecs || ksecs > 896) return stop(st, u"poškozený bootsektor");
    if (vbr[500]) {
        st->out->print(st->out, u"KalashOS...");
        f.ram = place(bs, map, max, (u64)total * 512);
        if (!f.ram || !load(blk, 0, total, f.ram)) return stop(st, u"svazek se nevejde do paměti");
        f.ram_secs = total;
        kernel = f.ram + krel * 512;
    } else {
        kernel = place(bs, map, max, 896 * 512);
        if (!kernel || !load(blk, krel, ksecs, kernel)) return stop(st, u"jádro nejde načíst");
    }
    for (u64 i = 0; i < st->n; i++)
        if (same(&st->cfg[i].g, &g_acpi2) || (!f.rsdp && same(&st->cfg[i].g, &g_acpi1))) f.rsdp = (u64)st->cfg[i].p;
    video(gop, vbr, &f);
    u64 t = tsc();
    bs->stall(50000);
    f.tsc_khz = (tsc() - t) / 50;

    u64 size, key, dsz;
    u32 ver;
    for (int i = 0; ; i++) {                        /* mapa se muze zmenit i samotnym dotazem, pak znovu */
        size = max;
        if (bs->memory_map(&size, map, &key, &dsz, &ver)) return stop(st, u"mapa paměti nejde přečíst");
        if (!i)                                     /* jadro potrebuje 64-512 KB a 1-56 MB */
            for (u64 k = 0; k + dsz <= size; k += dsz) {
                Mem *m = (Mem *)(map + k);
                u64 a = m->at, e = a + m->pages * 4096;
                int low = a < 0x80000 && e > 0x7000, main = a < 0x3800000 && e > 0x100000;
                if ((low || main) && (m->type == 0 || m->type == 8 || m->type == 11 || m->type == 12)) return stop(st, u"nízkou paměť používá firmware");
            }
        if (!bs->exit_bs(image, key)) break;
        if (i > 8) return stop(st, u"firmware nepředal řízení");
    }
    for (u64 k = 0; k + dsz <= size; k += dsz) {
        Mem *m = (Mem *)(map + k);
        if ((m->type >= 1 && m->type <= 7) || m->type == 9) f.mem_kb += m->pages * 4;
    }
    __asm__ volatile("cli");
    memcpy((void *)0x7C00, vbr, 512);
    memcpy((void *)0x7E00, &f, sizeof f);
    memcpy((void *)0x8000, tramp, tramp_end - tramp);
    enter(kernel, ksecs * 512);
}
