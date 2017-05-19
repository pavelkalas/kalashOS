/* Souborove systemy FAT16 a FAT32 (nazvy 8.3). Zapisuje se rovnou na disk: nejdriv
 * data do volnych clusteru, pak FAT, pak polozka adresare, nakonec se uvolni
 * stara verze - pri vypadku tak zustane bud stary, nebo novy obsah.
 *
 * C: je systemovy svazek, D: a dalsi jsou oddily na ostatnich discich. Uvnitr systemu je cesta
 * na C: "\DIR\SOUBOR" a jinde "\D:\DIR\SOUBOR"; pro lidi ji vypise format %pP. */
#include "kernel.h"

char fs_cwd[PATHMAX] = "\\";

typedef struct {
    Disk *d;                                        /* NULL = neni pripojen */
    u32 base, fat_lba, fat_secs, copies, root_lba, root_secs, root_clus, data_lba, spc, nclus, csize, hint, info;
    u32 free;                                       /* volnych clusteru, NOFREE = jeste nespocitano */
    bool f32, changed;
    char label[12];
} Vol;
#define NOFREE 0xFFFFFFFF
#define MAXVOL 12
static Vol vols[MAXVOL];
static int nvols = 1;
static u8  cbuf[65536], xbuf[65536];                /* jeden cluster; xbuf pri kopirovani */

const char *fs_error(int e)
{
    switch (e) {
    case E_OK:       return "OK";
    case E_NOTFOUND: return "Soubor nebo adresář nenalezen";
    case E_NOPATH:   return "Cesta nenalezena";
    case E_NODRIVE:  return "Taková jednotka tu není";
    case E_EXISTS:   return "Soubor nebo adresář již existuje";
    case E_BADNAME:  return "Neplatný název (max. 8 znaků + 3 přípona, bez mezer)";
    case E_FULL:     return "Disk je plný";
    case E_ISDIR:    return "Je to adresář, ne soubor";
    case E_NOTDIR:   return "Není to adresář";
    case E_NOTEMPTY: return "Adresář není prázdný";
    case E_RDONLY:   return "Přístup odepřen - jen pro čtení";
    case E_DIRFULL:  return "Adresář je plný";
    case E_TOOBIG:   return "Soubor je příliš velký";
    case E_INUSE:    return "Adresář se právě používá";
    case E_SAME:     return "Zdroj a cíl jsou totožné";
    case E_INSIDE:   return "Cíl leží uvnitř zdrojového adresáře";
    case E_ACCESS:   return "Přístup odepřen - nemáte oprávnění";
    default:         return "Chyba při práci s diskem";
    }
}

static u16 rd16(const u8 *p) { return p[0] | p[1] << 8; }
static u32 rd32(const u8 *p) { return rd16(p) | (u32)rd16(p + 2) << 16; }
static void wr16(u8 *p, u16 v) { p[0] = v; p[1] = v >> 8; }
static void wr32(u8 *p, u32 v) { wr16(p, v); wr16(p + 2, v >> 16); }

static int vread(const Vol *v, u32 lba, u32 n, void *b) { return disk_io(v->d, v->base + lba, n, b, false); }
static int vwrite(const Vol *v, u32 lba, u32 n, const void *b) { return disk_io(v->d, v->base + lba, n, (void *)b, true); }
static bool valid(const Vol *v, u32 c) { return c >= 2 && c < v->nclus + 2; }
static u32 clus_lba(const Vol *v, u32 c) { return v->data_lba + (c - 2) * v->spc; }

/* ---- FAT: sektory se drzi v pameti, cela tabulka C: se tam vejde ---- */
#define NCACHE 256
static u8 cache[NCACHE][512];
static struct { Vol *v; u32 sec; bool dirty; } tag[NCACHE];
static u32 fat_gen;                                 /* zmena = zapamatovana mista v retezcich neplati */

static int cache_out(int i)
{
    int e = 0;
    for (u32 k = 0; k < tag[i].v->copies; k++)
        if (vwrite(tag[i].v, tag[i].v->fat_lba + k * tag[i].v->fat_secs + tag[i].sec, 1, cache[i])) e = E_IO;
    tag[i].dirty = false;
    return e;
}

static u8 *fat_sector(Vol *v, u32 sec)
{
    int i = sec % NCACHE;
    if (tag[i].v == v && tag[i].sec == sec) return cache[i];
    if (tag[i].v && tag[i].dirty) { disk_sync(tag[i].v->d); cache_out(i); }
    tag[i].v = NULL;
    if (vread(v, v->fat_lba + sec, 1, cache[i])) return NULL;
    tag[i].v = v;
    tag[i].sec = sec;
    return cache[i];
}

static u32 fat_get(Vol *v, u32 c)                   /* chyba cteni = 1, to neni ani volny, ani platny cluster */
{
    u8 *b = fat_sector(v, v->f32 ? c / 128 : c / 256);
    if (!b) return 1;
    return v->f32 ? rd32(b + c % 128 * 4) & 0x0FFFFFFF : rd16(b + c % 256 * 2);
}

static void fat_set(Vol *v, u32 c, u32 to)
{
    u32 sec = v->f32 ? c / 128 : c / 256;
    u8 *b = fat_sector(v, sec);
    if (!b) return;
    if (v->f32) { b += c % 128 * 4; wr32(b, (rd32(b) & 0xF0000000) | (to & 0x0FFFFFFF)); }
    else wr16(b + c % 256 * 2, to);
    tag[sec % NCACHE].dirty = v->changed = true;
    fat_gen++;
}

/* Poradi na disku hlida disk_sync(): data, pak FAT, pak adresar. */
static int fat_flush(Vol *v)
{
    int e = disk_sync(v->d) ? E_IO : E_OK;
    for (int i = 0; i < NCACHE; i++) if (tag[i].v == v && tag[i].dirty && cache_out(i)) e = E_IO;
    if (v->changed && v->info && v->free != NOFREE) {       /* FAT32 si pocet volnych clusteru pamatuje na disku */
        u8 b[512];
        if (!vread(v, v->info, 1, b) && rd32(b) == 0x41615252 && rd32(b + 484) == 0x61417272) {
            wr32(b + 488, v->free);
            wr32(b + 492, v->hint);
            vwrite(v, v->info, 1, b);
        }
    }
    v->changed = false;
    return disk_sync(v->d) ? E_IO : e;
}

static int put_sector(Vol *v, u32 lba, const void *b) { return vwrite(v, lba, 1, b) || disk_sync(v->d) ? -1 : 0; }

static u32 free_clusters(Vol *v)
{
    if (!v->d) return 0;
    if (v->free != NOFREE) return v->free;
    u32 n = 0, per = v->f32 ? 128 : 256;
    fat_flush(v);
    for (u32 s = 0; s < v->fat_secs && s * per < v->nclus + 2; s += 128) {
        u32 k = v->fat_secs - s < 128 ? v->fat_secs - s : 128;
        if (vread(v, v->fat_lba + s, k, cbuf)) return 0;
        for (u32 c = 0; c < k * per && s * per + c < v->nclus + 2; c++)
            if (s * per + c >= 2 && !(v->f32 ? ((u32 *)cbuf)[c] & 0x0FFFFFFF : ((u16 *)cbuf)[c])) n++;
    }
    return v->free = n;
}

static void chain_free(Vol *v, u32 c)
{
    free_clusters(v);
    while (valid(v, c)) {
        u32 n = fat_get(v, c);
        fat_set(v, c, 0);
        v->free++;
        c = n;
    }
}

static int chain_alloc(Vol *v, u32 n, u32 *first)
{
    *first = 0;
    if (!n) return E_OK;
    if (free_clusters(v) < n) return E_FULL;
    u32 prev = 0, seen = 0;
    for (u32 c = v->hint; n; c++) {
        if (c >= v->nclus + 2) c = 2;
        if (++seen > v->nclus + 1) { chain_free(v, *first); return E_IO; }     /* disk nejde cist */
        if (fat_get(v, c)) continue;
        fat_set(v, c, 0x0FFFFFFF);
        if (prev) fat_set(v, prev, c); else *first = c;
        prev = c;
        v->hint = c;
        v->free--;
        n--;
    }
    return E_OK;
}

/* ---- pripojeni ---- */
static void unmount(Vol *v)
{
    for (int i = 0; i < NCACHE; i++) if (tag[i].v == v) tag[i].v = NULL;
    fat_gen++;
    memset(v, 0, sizeof *v);
}

static bool mount(Vol *v, Disk *d, u32 base)
{
    u8 b[512];
    unmount(v);
    if (!d || disk_io(d, base, 1, b, false)) return false;
    u32 total = rd16(b + 19) ? rd16(b + 19) : rd32(b + 32), rsv = rd16(b + 14);
    v->spc = b[13];
    v->copies = b[16];
    v->fat_secs = rd16(b + 22);
    if (rd16(b + 11) != 512 || !v->spc || v->spc & (v->spc - 1) || !rsv || !v->copies || v->copies > 4 || b[21] < 0xF0) return false;
    if (!v->fat_secs) {
        v->f32 = true;
        v->fat_secs = rd32(b + 36);
        v->root_clus = rd32(b + 44);
        if (b[40] & 0x80 || rd16(b + 42) || rd16(b + 17)) return false;         /* jen jedna z tabulek je platna, nezname */
        if (rd16(b + 48) && rd16(b + 48) < rsv) v->info = rd16(b + 48);
    }
    v->fat_lba = rsv;
    v->root_lba = rsv + v->copies * v->fat_secs;
    v->root_secs = (rd16(b + 17) * 32 + 511) / 512;
    v->data_lba = v->root_lba + v->root_secs;
    if (!v->fat_secs || v->fat_secs > 0x200000 || total <= v->data_lba) return false;
    v->nclus = (total - v->data_lba) / v->spc;
    v->csize = v->spc * 512;
    if (v->nclus < 4085 || (!v->f32 && v->nclus >= 65525) || v->nclus >= 0x0FFFFFF5) return false;
    if ((v->nclus + 2 + (v->f32 ? 127 : 255)) / (v->f32 ? 128 : 256) > v->fat_secs) return false;
    v->base = base;
    v->hint = 2;
    v->free = NOFREE;
    v->d = d;
    u32 lba = v->f32 ? clus_lba(v, v->root_clus) : v->root_lba, n = v->f32 ? v->spc : v->root_secs;
    if (v->f32 && !valid(v, v->root_clus)) { v->d = NULL; return false; }
    for (u32 s = 0; s < n; s++) {                   /* jmenovka svazku */
        if (vread(v, lba + s, 1, b)) { v->d = NULL; return false; }
        for (int i = 0; i < 512; i += 32) {
            u8 *r = b + i;
            if (!r[0]) return true;
            if (r[0] == 0xE5 || r[11] != A_VOL) continue;
            memcpy(v->label, r, 11);
            for (int j = 10; j >= 0 && v->label[j] == ' '; j--) v->label[j] = 0;
            return true;
        }
    }
    return true;
}

int fs_init(void) { return mount(&vols[0], sys_disk, sys_base) ? E_OK : E_IO; }

static void add(Disk *d, u32 base)
{
    if (nvols == MAXVOL || (d == sys_disk && base == sys_base)) return;
    for (int i = 0; i < nvols; i++) if (vols[i].d == d && vols[i].base == base) return;
    if (mount(&vols[nvols], d, base)) nvols++; else unmount(&vols[nvols]);
}

/* zavadeci oddil UEFI do seznamu nepatri, KalashOS ma ale stejny typ */
static bool hidden(Disk *d, u32 base)
{
    u8 b[512];
    return disk_io(d, base, 1, b, false) || memcmp(b + 3, "KALASHOS", 8);
}

static void probe(Disk *d)
{
    static const u8 esp[16] = { 0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11, 0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B };
    u8 b[512], g[512];
    int had = nvols;
    if (disk_io(d, 0, 1, b, false)) return;
    add(d, 0);                                      /* flashka bez oddilu */
    if (nvols > had || rd16(b + 510) != 0xAA55) return;
    if (b[450] == 0xEE) {                           /* GPT */
        if (disk_io(d, 1, 1, g, false) || memcmp(g, "EFI PART", 8) || rd32(g + 84) != 128 || rd32(g + 76)) return;
        u32 at = rd32(g + 72), cnt = rd32(g + 80);
        for (u32 i = 0; i < cnt && i < 128; i++) {
            if (i % 4 == 0 && disk_io(d, at + i / 4, 1, g, false)) return;
            const u8 *e = g + i % 4 * 128;
            if (rd32(e) && !rd32(e + 36) && (memcmp(e, esp, 16) || !hidden(d, rd32(e + 32)))) add(d, rd32(e + 32));
        }
        return;
    }
    u32 ext = 0;
    for (int i = 0; i < 4; i++) {
        const u8 *e = b + 446 + i * 16;
        if (e[4] == 5 || e[4] == 15) ext = rd32(e + 8);
        else if (e[4] && (e[4] != 0xEF || !hidden(d, rd32(e + 8)))) add(d, rd32(e + 8));
    }
    for (u32 at = ext, i = 0; at && i < 16; i++) {  /* logicke oddily jsou v retezu */
        if (disk_io(d, at, 1, b, false) || rd16(b + 510) != 0xAA55) return;
        if (b[450]) add(d, at + rd32(b + 454));
        at = rd32(b + 470) ? ext + rd32(b + 470) : 0;
    }
}

void fs_mount_all(void) { for (int i = 0; i < ndisks; i++) probe(&disks[i]); }

void fs_unmount(const Disk *d)                      /* disk se bude prepisovat */
{
    for (int i = 1; i < nvols; i++) if (vols[i].d == d) unmount(&vols[i]);
    if (fs_cwd[1] && fs_cwd[2] == ':') strlcpy(fs_cwd, "\\", sizeof fs_cwd);
}

/* cislo svazku z absolutni cesty; rest = cesta v nem */
static int vol_of(const char *abs, const char **rest)
{
    bool other = abs[0] == '\\' && abs[1] && abs[2] == ':';
    if (rest) *rest = other ? abs + 3 : abs;
    return other ? abs[1] - 'C' : 0;
}

static bool vol_ok(int i) { return i >= 0 && i < nvols && vols[i].d; }

bool fs_volume(int i, VolInfo *o)
{
    if (i >= nvols) return false;
    memset(o, 0, sizeof *o);
    if (!vol_ok(i)) return true;                    /* letter 0 = pismeno je ted volne */
    Vol *v = &vols[i];
    o->letter = 'C' + i;
    o->f32 = v->f32;
    o->d = v->d;
    o->base = v->base;
    o->total = v->nclus / 2 * v->spc + (v->nclus & 1) * v->spc / 2;
    strlcpy(o->label, v->label, sizeof o->label);
    return true;
}

char fs_letter(const Disk *d, u32 base)
{
    for (int i = 0; i < nvols; i++) if (vols[i].d == d && vols[i].base == base) return 'C' + i;
    return 0;
}

bool fs_is_root(const char *abs) { return !abs[1] || (abs[2] == ':' && !abs[3]); }
int fs_drive(const char *abs) { return vol_of(abs, NULL); }
u32 fs_free_kb(const char *abs)
{
    int i = vol_of(abs, NULL);
    if (!vol_ok(i)) return 0;
    u32 n = free_clusters(&vols[i]);
    return n / 2 * vols[i].spc + (n & 1) * vols[i].spc / 2;
}

const char *fs_size(u32 kb, char *b)                /* cislo do b, vraci jednotku */
{
    if (kb < 4194304) { fmt_num(kb * 1024, b); return "bajtů"; }
    snprintf(b, 16, "%u,%u", kb / 1048576, kb % 1048576 * 10 / 1048576);
    return "GB";
}

/* ---- nazvy a cesty ---- */
static bool to83(const char *s, int len, u8 *out)
{
    memset(out, ' ', 11);
    int i = 0, n = 0, max = 8;
    u8 *p = out;
    if (len <= 0 || s[0] == '.') return false;
    for (; i < len; i++) {
        u8 c = toup(s[i]);
        if (c == '.') {
            if (max == 3) return false;
            p = out + 8; n = 0; max = 3;
            continue;
        }
        if (c <= ' ' || c == 127 || strchr("\"*+,/:;<=>?[\\]|", c) || n >= max) return false;
        p[n++] = c;
    }
    if (out[0] == 0xE5) out[0] = 0x05;
    return true;
}

static void from83(const u8 *r, char *out)
{
    int n = 0;
    for (int i = 0; i < 8 && r[i] != ' '; i++) out[n++] = !i && r[0] == 0x05 ? 0xE5 : r[i];
    if (r[8] != ' ') {
        out[n++] = '.';
        for (int i = 8; i < 11 && r[i] != ' '; i++) out[n++] = r[i];
    }
    out[n] = 0;
}

int fs_abspath(const char *in, char *out)
{
    int n = 0, root;
    const char *dr = in[0] == '\\' && in[1] && in[2] == ':' ? in + 1 : in[0] && in[1] == ':' ? in : NULL;
    if (dr) {                                       /* "D:\X", "D:X" i vnitrni "\D:\X" */
        int i = toup(dr[0]) - 'C';
        if (!vol_ok(i)) return E_NODRIVE;
        in = dr + 2;
        if (i) { out[0] = '\\'; out[1] = 'C' + i; out[2] = ':'; n = 3; }
    } else if (*in != '\\' && *in != '/' && fs_cwd[1]) {
        n = strlen(fs_cwd);
        memcpy(out, fs_cwd, n);
    }
    root = n > 2 && out[2] == ':' ? 3 : 0;
    while (*in) {
        while (*in == '\\' || *in == '/') in++;
        int len = 0;
        while (in[len] && in[len] != '\\' && in[len] != '/') len++;
        if (!len) break;
        if (len == 1 && in[0] == '.') { }
        else if (len == 2 && in[0] == '.' && in[1] == '.') {
            while (n > root && out[--n] != '\\') { }
        } else {
            u8 raw[11];
            char name[13];
            if (!to83(in, len, raw)) return E_BADNAME;
            from83(raw, name);
            len = strlen(name);
            if (n + 1 + len > 110) return E_BADNAME;
            out[n++] = '\\';
            memcpy(out + n, name, len);
            n += len;
            while (*in && *in != '\\' && *in != '/') in++;
            continue;
        }
        in += len;
    }
    if (!n) out[n++] = '\\';
    out[n] = 0;
    return E_OK;
}

void path_join(char *out, const char *dir, const char *name)
{
    int n = strlen(dir);
    snprintf(out, PATHMAX, "%s%s%s", dir, n && dir[n - 1] == '\\' ? "" : "\\", name);
}

void fs_relpath(const char *abs, char *out, int size)
{
    int common = 0, n = 0;                          /* konec posledni spolecne casti */
    out[0] = 0;
    if (vol_of(abs, NULL) != vol_of(fs_cwd, NULL)) { snprintf(out, size, "%pP", abs); return; }
    if (fs_cwd[1])
        for (int i = 0;; i++) {
            bool ea = !abs[i] || abs[i] == '\\', ec = !fs_cwd[i] || fs_cwd[i] == '\\';
            if (ea && ec) common = i;
            if (abs[i] != fs_cwd[i] || !abs[i]) break;
        }
    if (fs_cwd[1])
        for (const char *p = fs_cwd + common; *p; p++)
            if (*p == '\\') n += snprintf(out + n, size - n, n ? "\\.." : "..");
    const char *rest = abs + common;
    if (*rest == '\\') rest++;
    if (*rest) snprintf(out + n, size - n, "%s%s", n ? "\\" : "", rest);
    else if (!n) strlcpy(out, ".", size);
}

/* je 'sub' totez co 'dir' nebo uvnitr? (absolutni cesty) */
static bool path_inside(const char *dir, const char *sub)
{
    int n = strlen(dir);
    if (vol_of(dir, NULL) != vol_of(sub, NULL)) return false;
    if (!dir[1]) return true;
    return !strncmp(dir, sub, n) && (!sub[n] || sub[n] == '\\');
}

/* ---- adresare ---- */
static void dir_open(Dir *d, int vol, u32 clus)
{
    if (!clus && vols[vol].f32) clus = vols[vol].root_clus;
    d->vol = vol;
    d->clus = d->cur = clus;
    d->sec = d->lba = 0;
    d->off = 0;
    d->end = false;
}

static u8 *dir_raw(Dir *d)
{
    Vol *v = &vols[d->vol];
    if (d->end) return NULL;
    if (d->lba) d->off += 32;
    if (!d->lba || d->off >= 512) {
        if (d->lba) d->sec++;
        if (!d->clus) {
            if (d->sec >= v->root_secs) goto end;
            d->lba = v->root_lba + d->sec;
        } else {
            if (d->sec && d->sec % v->spc == 0) d->cur = fat_get(v, d->cur);
            if (!valid(v, d->cur) || d->sec > 65536) goto end;
            d->lba = clus_lba(v, d->cur) + d->sec % v->spc;
        }
        d->off = 0;
        if (vread(v, d->lba, 1, d->buf)) goto end;
    }
    return d->buf + d->off;
end:
    d->end = true;
    return NULL;
}

bool fs_next(Dir *d, Ent *e)
{
    u8 *r;
    while ((r = dir_raw(d))) {
        if (!r[0]) { d->end = true; return false; }
        if (r[0] == 0xE5 || (r[11] & A_VOL)) continue;
        from83(r, e->name);
        e->attr = r[11];
        e->time = rd16(r + 22);
        e->date = rd16(r + 24);
        e->clus = rd16(r + 26) | (vols[d->vol].f32 ? (u32)rd16(r + 20) << 16 : 0);
        e->vol = d->vol;
        e->size = rd32(r + 28);
        e->lba = d->lba;
        e->off = d->off;
        return true;
    }
    return false;
}

bool is_dots(const Ent *e) { return e->name[0] == '.'; }

static int dir_find(int vol, u32 clus, const char *name, Ent *e)
{
    Dir d;
    dir_open(&d, vol, clus);
    while (fs_next(&d, e)) if (!strcmp(e->name, name)) return E_OK;
    return E_NOTFOUND;
}

static int stat_abs(const char *abs, Ent *e)
{
    const char *p;
    int vol = vol_of(abs, &p);
    if (!vol_ok(vol)) return vol ? E_NODRIVE : E_IO;
    memset(e, 0, sizeof *e);
    e->vol = vol;
    e->attr = A_DIR;
    e->name[0] = '\\';
    while (*p == '\\' && p[1]) {
        char name[13];
        int n = 0;
        for (p++; *p && *p != '\\'; p++) name[n++] = *p;
        name[n] = 0;
        if (!(e->attr & A_DIR)) return E_NOPATH;
        int r = dir_find(vol, e->clus, name, e);
        if (r) return *p ? E_NOPATH : r;
    }
    return E_OK;
}

int fs_stat(const char *path, Ent *e)
{
    char abs[PATHMAX];
    int r = fs_abspath(path, abs);
    if (!r) r = perm_check(abs, false);
    return r ? r : stat_abs(abs, e);
}

int fs_opendir(const char *path, Dir *d)
{
    Ent e;
    int r = fs_stat(path, &e);
    if (r) return r == E_NOTFOUND ? E_NOPATH : r;
    if (!(e.attr & A_DIR)) return E_NOTDIR;
    dir_open(d, e.vol, e.clus);
    return E_OK;
}

/* cil zapisu: rodicovsky adresar + nazev; exist = nalezena stavajici polozka */
typedef struct { char abs[PATHMAX]; Vol *v; int vol; u32 parent; u8 raw[11]; bool exist; Ent e; } Target;

static int target(const char *path, Target *t)
{
    int r = fs_abspath(path, t->abs);
    if (r || (r = perm_check(t->abs, true))) return r;
    const char *rest;
    t->vol = vol_of(t->abs, &rest);
    t->v = &vols[t->vol];
    if (!vol_ok(t->vol)) return E_IO;
    if (!rest[0] || !rest[1]) return E_ISDIR;
    char up[PATHMAX];
    strlcpy(up, t->abs, sizeof up);
    int n = strlen(up);
    while (up[n] != '\\') n--;
    const char *name = t->abs + n + 1;
    up[n] = 0;
    Ent p;
    r = stat_abs(up, &p);
    if (r) return r == E_NOTFOUND ? E_NOPATH : r;
    if (!(p.attr & A_DIR)) return E_NOPATH;
    t->parent = p.clus;
    to83(name, strlen(name), t->raw);
    t->exist = dir_find(t->vol, p.clus, name, &t->e) == E_OK;
    return E_OK;
}

static void stamp(u8 *raw)
{
    DateTime t;
    rtc_read(&t);
    wr16(raw + 22, t.hour << 11 | t.min << 5 | t.sec / 2);
    wr16(raw + 24, (t.year - 1980) << 9 | t.mon << 5 | t.day);
}

static int zero_cluster(Vol *v, u32 c)
{
    memset(cbuf, 0, v->csize);
    return vwrite(v, clus_lba(v, c), v->spc, cbuf) ? E_IO : E_OK;
}

static void put_clus(u8 *raw, u32 c) { wr16(raw + 26, c); wr16(raw + 20, c >> 16); }

static int dir_add(int vol, u32 parent, const u8 *raw)
{
    Vol *v = &vols[vol];
    Dir d;
    u8 *r;
    dir_open(&d, vol, parent);
    parent = d.clus;
    while ((r = dir_raw(&d)))
        if (!r[0] || r[0] == 0xE5) {
            memcpy(r, raw, 32);
            return put_sector(v, d.lba, d.buf) ? E_IO : E_OK;
        }
    if (!parent) return E_DIRFULL;                  /* koren ma pevnou velikost */
    u32 last = parent, c;
    while (valid(v, c = fat_get(v, last))) last = c;
    int e = chain_alloc(v, 1, &c);
    if (e) return e;
    if ((e = zero_cluster(v, c))) { chain_free(v, c); return e; }
    fat_set(v, last, c);
    if ((e = fat_flush(v))) return e;
    u8 sec[512];
    memset(sec, 0, 512);
    memcpy(sec, raw, 32);
    return put_sector(v, clus_lba(v, c), sec) ? E_IO : E_OK;
}

/* smaze polozku i pripadne dlouhe nazvy (LFN) z Windows/Linuxu pred ni */
static int dir_remove(int vol, u32 parent, u32 lba, u16 off)
{
    Vol *v = &vols[vol];
    struct { u32 lba; u16 off; } run[21];
    int n = 0;
    Dir d;
    u8 *r;
    dir_open(&d, vol, parent);
    while ((r = dir_raw(&d))) {
        bool hit = d.lba == lba && d.off == off;
        if (!hit && r[0] != 0xE5 && r[11] == 0x0F) {
            if (n < 20) { run[n].lba = d.lba; run[n++].off = d.off; }
            continue;
        }
        if (!hit) { n = 0; continue; }
        run[n].lba = lba; run[n++].off = off;
        while (n--) {
            u8 s[512];
            if (vread(v, run[n].lba, 1, s)) return E_IO;
            s[run[n].off] = 0xE5;
            if (put_sector(v, run[n].lba, s)) return E_IO;
        }
        return E_OK;
    }
    return E_NOTFOUND;
}

/* zapsat polozku souboru (novou, nebo prepsat starou a uvolnit jeji data) */
static int commit(Target *t, u32 first, u32 size, const Ent *times)
{
    u8 raw[32];
    int e = fat_flush(t->v);
    if (e) return e;
    memset(raw, 0, 32);
    memcpy(raw, t->raw, 11);
    raw[11] = A_ARC;
    stamp(raw);
    if (times) { wr16(raw + 22, times->time); wr16(raw + 24, times->date); }
    put_clus(raw, first);
    wr32(raw + 28, size);
    if (!t->exist) {
        e = dir_add(t->vol, t->parent, raw);
        if (e) { chain_free(t->v, first); fat_flush(t->v); }
        return e;
    }
    u8 s[512];
    if (vread(t->v, t->e.lba, 1, s)) return E_IO;
    memcpy(s + t->e.off, raw, 32);
    if (put_sector(t->v, t->e.lba, s)) return E_IO;
    chain_free(t->v, t->e.clus);
    return fat_flush(t->v);
}

static int writable(const Target *t)
{
    if (!t->exist) return E_OK;
    if (t->e.attr & A_DIR) return E_ISDIR;
    if (t->e.attr & A_RO) return E_RDONLY;
    return E_OK;
}

/* ---- soubory ---- */
int fs_read(const Ent *e, u32 off, void *buf, u32 len)
{
    static struct { u32 gen, first, idx, c; int vol; } at;      /* kde skoncilo minule cteni, velke soubory se ctou po castech */
    Vol *v = &vols[e->vol];
    if (e->attr & A_DIR) return E_ISDIR;
    if (!v->d) return E_IO;
    if (off >= e->size) return 0;
    if (len > e->size - off) len = e->size - off;
    u8 *out = buf;
    u32 done = 0, c = e->clus, idx = 0, want = off / v->csize;
    if (at.gen == fat_gen && at.vol == e->vol && at.first == c && at.idx <= want) { idx = at.idx; c = at.c; }
    for (; idx < want && valid(v, c); idx++) c = fat_get(v, c);
    off %= v->csize;
    while (done < len) {
        if (!valid(v, c)) return E_IO;
        at.gen = fat_gen; at.vol = e->vol; at.first = e->clus; at.idx = idx; at.c = c;
        u32 n = v->csize - off;
        if (n > len - done) n = len - done;
        if (!off && n == v->csize) {
            if (vread(v, clus_lba(v, c), v->spc, out + done)) return E_IO;
        } else {
            u32 a = off / 512, k = (off + n + 511) / 512 - a;
            if (vread(v, clus_lba(v, c) + a, k, cbuf)) return E_IO;
            memcpy(out + done, cbuf + off % 512, n);
        }
        done += n;
        off = 0;
        idx++;
        c = fat_get(v, c);
    }
    return done;
}

int fs_write(const char *path, const void *buf, u32 len)
{
    Target t;
    u32 first;
    int e = target(path, &t);
    if (e || (e = writable(&t))) return e;
    Vol *v = t.v;
    u32 csize = v->csize;
    if ((e = chain_alloc(v, (len + csize - 1) / csize, &first))) return e;
    const u8 *p = buf;
    u32 left = len;
    for (u32 c = first; left; c = fat_get(v, c)) {
        u32 n = left < csize ? left : csize;
        memset(cbuf, 0, csize);
        memcpy(cbuf, p, n);
        if (!valid(v, c) || vwrite(v, clus_lba(v, c), v->spc, cbuf)) { chain_free(v, first); fat_flush(v); return E_IO; }
        p += n;
        left -= n;
    }
    return commit(&t, first, len, NULL);
}

/* pripise na konec bez prepisovani celeho souboru */
int fs_append(const char *path, const void *buf, u32 len)
{
    Target t;
    u32 last = 0, first = 0;
    const u8 *p = buf;
    u32 left = len;
    int e = target(path, &t);
    if (e || (e = writable(&t))) return e;
    if (!t.exist) return fs_write(path, buf, len);
    Vol *v = t.v;
    u32 csize = v->csize;
    if (t.e.size + len < len) return E_TOOBIG;
    for (u32 c = t.e.clus; valid(v, c); c = fat_get(v, c)) last = c;
    u32 used = t.e.size % csize, room = used ? csize - used : 0;
    u32 now = left < room ? left : room;
    if ((e = chain_alloc(v, (left - now + csize - 1) / csize, &first))) return e;
    if (now) {                                      /* doplnit posledni cluster */
        if (!last || vread(v, clus_lba(v, last), v->spc, cbuf)) { chain_free(v, first); return E_IO; }
        memcpy(cbuf + used, p, now);
        if (vwrite(v, clus_lba(v, last), v->spc, cbuf)) { chain_free(v, first); return E_IO; }
        p += now;
        left -= now;
    }
    for (u32 c = first; left; c = fat_get(v, c)) {
        u32 n = left < csize ? left : csize;
        memset(cbuf, 0, csize);
        memcpy(cbuf, p, n);
        if (!valid(v, c) || vwrite(v, clus_lba(v, c), v->spc, cbuf)) { chain_free(v, first); fat_flush(v); return E_IO; }
        p += n;
        left -= n;
    }
    if (first && last) fat_set(v, last, first);
    if ((e = fat_flush(v))) return e;
    u8 s[512], *r = s + t.e.off;
    if (vread(v, t.e.lba, 1, s)) return E_IO;
    if (!last) put_clus(r, first);
    wr32(r + 28, t.e.size + len);
    stamp(r);
    return put_sector(v, t.e.lba, s) ? E_IO : E_OK;
}

int fs_copy(const char *src, const char *dst)
{
    char abs[PATHMAX];
    Ent s;
    Target t;
    u32 first, off = 0;
    int e = fs_abspath(src, abs);
    if (e || (e = perm_check(abs, false)) || (e = stat_abs(abs, &s)) || (e = target(dst, &t))) return e;
    if (s.attr & A_DIR) return E_ISDIR;
    if (!strcmp(abs, t.abs)) return E_SAME;
    if ((e = writable(&t))) return e;
    Vol *v = t.v;
    if ((e = chain_alloc(v, s.size / v->csize + (s.size % v->csize != 0), &first))) return e;
    for (u32 c = first; valid(v, c); c = fat_get(v, c), off += v->csize) {
        int n = fs_read(&s, off, xbuf, v->csize);
        if (n > 0 && (u32)n < v->csize) memset(xbuf + n, 0, v->csize - n);
        if (n <= 0 || vwrite(v, clus_lba(v, c), v->spc, xbuf)) {
            chain_free(v, first);
            fat_flush(v);
            return E_IO;
        }
    }
    return commit(&t, first, s.size, &s);
}

int fs_delete(const char *path)
{
    Target t;
    int e = target(path, &t);
    if (e) return e;
    if (!t.exist) return E_NOTFOUND;
    if ((e = writable(&t))) return e;
    if ((e = dir_remove(t.vol, t.parent, t.e.lba, t.e.off))) return e;
    chain_free(t.v, t.e.clus);
    return fat_flush(t.v);
}

int fs_mkdir(const char *path)
{
    Target t;
    u32 c;
    int e = target(path, &t);
    if (e) return e == E_ISDIR ? E_EXISTS : e;
    if (t.exist) return E_EXISTS;
    if ((e = chain_alloc(t.v, 1, &c))) return e;
    memset(cbuf, 0, t.v->csize);
    for (int i = 0; i < 2; i++) {                   /* "." a ".." */
        u8 *r = cbuf + i * 32;
        memset(r, ' ', 11);
        r[0] = '.';
        if (i) r[1] = '.';
        r[11] = A_DIR;
        stamp(r);
        put_clus(r, i ? t.parent : c);
    }
    u8 raw[32];
    memcpy(raw, cbuf, 32);
    memcpy(raw, t.raw, 11);
    e = vwrite(t.v, clus_lba(t.v, c), t.v->spc, cbuf) ? E_IO : fat_flush(t.v);
    if (!e) e = dir_add(t.vol, t.parent, raw);
    if (e) { chain_free(t.v, c); fat_flush(t.v); }
    return e;
}

int fs_rmdir(const char *path)
{
    Target t;
    int e = target(path, &t);
    if (e) return e == E_ISDIR ? E_INUSE : e;       /* koren */
    if (!t.exist) return E_NOTFOUND;
    if (!(t.e.attr & A_DIR)) return E_NOTDIR;
    if (t.e.attr & A_RO) return E_RDONLY;
    if (path_inside(t.abs, fs_cwd)) return E_INUSE;
    Dir d;
    Ent x;
    dir_open(&d, t.vol, t.e.clus);
    while (fs_next(&d, &x)) if (!is_dots(&x)) return E_NOTEMPTY;
    if ((e = dir_remove(t.vol, t.parent, t.e.lba, t.e.off))) return e;
    chain_free(t.v, t.e.clus);
    return fat_flush(t.v);
}

static int deltree_abs(const char *abs)
{
    char child[PATHMAX];
    for (;;) {
        Ent x;
        bool found = false;
        {
            Dir d;
            int e = fs_opendir(abs, &d);
            if (e) return e;
            while (fs_next(&d, &x)) if (!is_dots(&x)) { found = true; break; }
        }
        if (!found) return fs_rmdir(abs);
        path_join(child, abs, x.name);
        int e = x.attr & A_DIR ? deltree_abs(child) : fs_delete(child);
        if (e) return e;
    }
}

int fs_deltree(const char *path)
{
    char abs[PATHMAX];
    Ent s;
    int e = fs_abspath(path, abs);
    if (e || (e = stat_abs(abs, &s))) return e;
    if (!(s.attr & A_DIR)) return fs_delete(abs);
    if (fs_is_root(abs) || path_inside(abs, fs_cwd)) return E_INUSE;
    return deltree_abs(abs);
}

static int copytree_abs(const char *src, const char *dst);

int fs_rename(const char *src, const char *dst)
{
    Target s, t;
    u8 sec[512], raw[32];
    int e = target(src, &s);
    if (e) return e == E_ISDIR ? E_INUSE : e;
    if (!s.exist) return E_NOTFOUND;
    if ((e = target(dst, &t))) return e == E_ISDIR ? E_EXISTS : e;
    if (!strcmp(s.abs, t.abs)) return E_SAME;
    if (t.exist) return E_EXISTS;
    bool dir = s.e.attr & A_DIR;
    if (dir && path_inside(s.abs, t.abs)) return E_INSIDE;
    if (dir && path_inside(s.abs, fs_cwd)) return E_INUSE;
    if (dir && (e = perm_tree(s.abs))) return e;
    if (s.vol != t.vol) {                           /* na jiny disk: zkopirovat a smazat */
        if ((e = dir ? copytree_abs(s.abs, t.abs) : fs_copy(s.abs, t.abs))) return e;
        return dir ? deltree_abs(s.abs) : fs_delete(s.abs);
    }
    if (vread(s.v, s.e.lba, 1, sec)) return E_IO;
    memcpy(raw, sec + s.e.off, 32);
    memcpy(raw, t.raw, 11);
    raw[12] = 0;
    if ((e = dir_add(t.vol, t.parent, raw))) return e;
    if ((e = dir_remove(s.vol, s.parent, s.e.lba, s.e.off))) return e;
    if (dir && s.parent != t.parent) {              /* opravit ".." */
        if (vread(s.v, clus_lba(s.v, s.e.clus), 1, sec)) return E_IO;
        put_clus(sec + 32, t.parent);
        if (put_sector(s.v, clus_lba(s.v, s.e.clus), sec)) return E_IO;
    }
    return E_OK;
}

static int copytree_abs(const char *src, const char *dst)
{
    int e = fs_mkdir(dst);
    if (e && e != E_EXISTS) return e;
    Dir d;
    Ent x;
    if ((e = fs_opendir(src, &d))) return e;
    while (fs_next(&d, &x)) {
        if (is_dots(&x)) continue;
        char a[PATHMAX], b[PATHMAX];
        path_join(a, src, x.name);
        path_join(b, dst, x.name);
        e = x.attr & A_DIR ? copytree_abs(a, b) : fs_copy(a, b);
        if (e) return e;
    }
    return E_OK;
}

int fs_copytree(const char *src, const char *dst)
{
    char a[PATHMAX], b[PATHMAX];
    Ent s;
    int e = fs_abspath(src, a);
    if (e || (e = fs_abspath(dst, b)) || (e = stat_abs(a, &s))) return e;
    if (!(s.attr & A_DIR)) return fs_copy(a, b);
    if (path_inside(a, b)) return strcmp(a, b) ? E_INSIDE : E_SAME;
    return copytree_abs(a, b);
}

int fs_setattr(const char *path, u8 set, u8 clr)
{
    Target t;
    u8 s[512];
    int e = target(path, &t);
    if (e) return e;
    if (!t.exist) return E_NOTFOUND;
    if (vread(t.v, t.e.lba, 1, s)) return E_IO;
    s[t.e.off + 11] = (s[t.e.off + 11] | set) & ~clr;
    return put_sector(t.v, t.e.lba, s) ? E_IO : E_OK;
}

/* ---- vypisy ---- */
static bool glob(const char *p, const char *s)
{
    for (; *p; p++, s++) {
        if (*p == '*') {
            while (*p == '*') p++;
            if (!*p) return true;
            for (; *s; s++) if (glob(p, s)) return true;
            return false;
        }
        if (!*s || (*p != '?' && toup(*p) != (u8)*s)) return false;
    }
    return !*s;
}

bool wild_match(const char *pat, const char *name)
{
    int n = strlen(pat);
    if (glob(pat, name)) return true;
    /* "NAZEV.*" i "*.*" plati i pro soubory bez pripony */
    if (n >= 2 && !strcmp(pat + n - 2, ".*") && !strchr(name, '.')) {
        char base[32];
        strlcpy(base, pat, sizeof base);
        if (n - 2 < (int)sizeof base) base[n - 2] = 0;
        return glob(base, name);
    }
    return false;
}

static bool ent_less(const Ent *a, const Ent *b)
{
    int da = is_dots(a) ? 0 : a->attr & A_DIR ? 1 : 2, db = is_dots(b) ? 0 : b->attr & A_DIR ? 1 : 2;
    return da != db ? da < db : strcmp(a->name, b->name) < 0;
}

int fs_list(const char *dir, const char *pat, Ent *out, int max)
{
    Dir d;
    Ent e;
    int n = 0, r = fs_opendir(dir, &d);
    if (r) return r;
    while (n < max && fs_next(&d, &e)) {
        if (pat && !wild_match(pat, e.name)) continue;
        int i = n++;
        for (; i > 0 && ent_less(&e, &out[i - 1]); i--) out[i] = out[i - 1];
        out[i] = e;
    }
    return n;
}

/* ---- jednotky ---- */
int fs_chdrive(char letter)                         /* kazda jednotka si pamatuje svuj adresar */
{
    static char last[MAXVOL][PATHMAX];
    char to[PATHMAX];
    Ent e;
    int i = toup(letter) - 'C', now = vol_of(fs_cwd, NULL);
    if (!vol_ok(i)) return E_NODRIVE;
    strlcpy(last[now], fs_cwd, PATHMAX);
    if (last[i][0]) strlcpy(to, last[i], PATHMAX); else snprintf(to, sizeof to, i ? "\\%c:" : "\\", 'C' + i);
    int r = fs_stat(to, &e);
    if (r || !(e.attr & A_DIR)) { snprintf(to, sizeof to, i ? "\\%c:" : "\\", 'C' + i); r = fs_stat(to, &e); }
    if (!r) strlcpy(fs_cwd, to, sizeof fs_cwd);
    return r;
}
