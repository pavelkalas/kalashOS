/* Souborovy system FAT16 (nazvy 8.3). Zapisuje se rovnou na disk: nejdriv
 * data do volnych clusteru, pak FAT, pak polozka adresare, nakonec se uvolni
 * stara verze - pri vypadku tak zustane bud stary, nebo novy obsah. */
#include "kernel.h"

char fs_cwd[PATHMAX] = "\\";
char fs_label[12] = "KALASHOS";

static bool mounted;
static u16 fat[65536];
static u8  fat_dirty[256];
static u32 fat_lba, fat_secs, fat_copies, root_lba, root_secs, data_lba, spc, nclus, csize;
static u32 hint = 2;
static u8  cbuf[65536];                             /* jeden cluster */

const char *fs_error(int e)
{
    switch (e) {
    case E_OK:       return "OK";
    case E_NOTFOUND: return "Soubor nebo adresář nenalezen";
    case E_NOPATH:   return "Cesta nenalezena";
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
    default:         return "Chyba při práci s diskem";
    }
}

static u16 rd16(const u8 *p) { return p[0] | p[1] << 8; }
static u32 rd32(const u8 *p) { return rd16(p) | (u32)rd16(p + 2) << 16; }
static void wr16(u8 *p, u16 v) { p[0] = v; p[1] = v >> 8; }
static void wr32(u8 *p, u32 v) { wr16(p, v); wr16(p + 2, v >> 16); }

static bool valid(u32 c) { return c >= 2 && c < nclus + 2; }
static u32 clus_lba(u16 c) { return data_lba + (c - 2) * spc; }

int fs_init(void)
{
    u8 b[512];
    if (!sys_disk || disk_read(0, 1, b)) return E_IO;
    u32 total = rd16(b + 19) ? rd16(b + 19) : rd32(b + 32);
    spc = b[13];
    fat_lba = rd16(b + 14);
    fat_copies = b[16];
    fat_secs = rd16(b + 22);
    if (rd16(b + 11) != 512 || !spc || spc > 128 || !fat_copies || !fat_secs || fat_secs > 256) return E_IO;
    root_lba = fat_lba + fat_copies * fat_secs;
    root_secs = (rd16(b + 17) * 32 + 511) / 512;
    data_lba = root_lba + root_secs;
    if (total <= data_lba) return E_IO;
    nclus = (total - data_lba) / spc;
    csize = spc * 512;
    if (nclus < 4085 || nclus >= 65525 || (nclus + 2) * 2 > fat_secs * 512) return E_IO;
    if (disk_read(fat_lba, fat_secs, fat)) return E_IO;
    mounted = true;

    for (u32 s = 0; s < root_secs; s++) {           /* jmenovka svazku */
        if (disk_read(root_lba + s, 1, b)) return E_IO;
        for (int i = 0; i < 512; i += 32) {
            u8 *r = b + i;
            if (!r[0]) return E_OK;
            if (r[0] != 0xE5 && r[11] == A_VOL) {
                memcpy(fs_label, r, 11);
                for (int j = 10; j >= 0 && fs_label[j] == ' '; j--) fs_label[j] = 0;
                return E_OK;
            }
        }
    }
    return E_OK;
}

/* ---- FAT ---- */
static void fat_set(u16 c, u16 v) { fat[c] = v; fat_dirty[c / 256] = 1; }

/* Poradi na disku hlidaji disk_flush(): data, pak FAT, pak adresar. */
static int fat_flush(void)
{
    int e = disk_flush() ? E_IO : E_OK;
    for (u32 s = 0; s < fat_secs; s++) {
        if (!fat_dirty[s]) continue;
        for (u32 k = 0; k < fat_copies; k++)
            if (disk_write(fat_lba + k * fat_secs + s, 1, &fat[s * 256])) e = E_IO;
        fat_dirty[s] = 0;
    }
    return disk_flush() ? E_IO : e;
}

static int put_sector(u32 lba, const void *b) { return disk_write(lba, 1, b) || disk_flush() ? -1 : 0; }

static void chain_free(u16 c)
{
    while (valid(c)) {
        u16 n = fat[c];
        fat_set(c, 0);
        c = n;
    }
}

static u32 free_clusters(void)
{
    u32 n = 0;
    if (mounted) for (u32 c = 2; c < nclus + 2; c++) if (!fat[c]) n++;
    return n;
}

static int chain_alloc(u32 n, u16 *first)
{
    *first = 0;
    if (!n) return E_OK;
    if (free_clusters() < n) return E_FULL;
    u16 prev = 0;
    for (u32 c = hint; n; c++) {
        if (c >= nclus + 2) c = 2;
        if (fat[c]) continue;
        fat_set(c, 0xFFFF);
        if (prev) fat_set(prev, c); else *first = c;
        prev = c;
        hint = c;
        n--;
    }
    return E_OK;
}

u32 fs_free(void)  { return free_clusters() * csize; }
u32 fs_total(void) { return nclus * csize; }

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
    int n = 0;
    if (toup(in[0]) == 'C' && in[1] == ':') in += 2;
    else if (in[0] && in[1] == ':') return E_NOPATH;
    if (*in != '\\' && *in != '/' && fs_cwd[1]) {
        n = strlen(fs_cwd);
        memcpy(out, fs_cwd, n);
    }
    while (*in) {
        while (*in == '\\' || *in == '/') in++;
        int len = 0;
        while (in[len] && in[len] != '\\' && in[len] != '/') len++;
        if (!len) break;
        if (len == 1 && in[0] == '.') { }
        else if (len == 2 && in[0] == '.' && in[1] == '.') {
            while (n > 0 && out[--n] != '\\') { }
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
    if (!dir[1]) return true;
    return !strncmp(dir, sub, n) && (!sub[n] || sub[n] == '\\');
}

/* ---- adresare ---- */
static void dir_open(Dir *d, u16 clus)
{
    d->clus = d->cur = clus;
    d->sec = d->lba = 0;
    d->off = 0;
    d->end = false;
}

static u8 *dir_raw(Dir *d)
{
    if (d->end) return NULL;
    if (d->lba) d->off += 32;
    if (!d->lba || d->off >= 512) {
        if (d->lba) d->sec++;
        if (!d->clus) {
            if (d->sec >= root_secs) goto end;
            d->lba = root_lba + d->sec;
        } else {
            if (d->sec && d->sec % spc == 0) d->cur = fat[d->cur];
            if (!valid(d->cur) || d->sec > 65536) goto end;
            d->lba = clus_lba(d->cur) + d->sec % spc;
        }
        d->off = 0;
        if (disk_read(d->lba, 1, d->buf)) goto end;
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
        e->clus = rd16(r + 26);
        e->size = rd32(r + 28);
        e->lba = d->lba;
        e->off = d->off;
        return true;
    }
    return false;
}

bool is_dots(const Ent *e) { return e->name[0] == '.'; }

static int dir_find(u16 clus, const char *name, Ent *e)
{
    Dir d;
    dir_open(&d, clus);
    while (fs_next(&d, e)) if (!strcmp(e->name, name)) return E_OK;
    return E_NOTFOUND;
}

static int stat_abs(const char *abs, Ent *e)
{
    if (!mounted) return E_IO;
    memset(e, 0, sizeof *e);
    e->attr = A_DIR;
    e->name[0] = '\\';
    for (const char *p = abs; *p == '\\' && p[1];) {
        char name[13];
        int n = 0;
        for (p++; *p && *p != '\\'; p++) name[n++] = *p;
        name[n] = 0;
        if (!(e->attr & A_DIR)) return E_NOPATH;
        int r = dir_find(e->clus, name, e);
        if (r) return *p ? E_NOPATH : r;
    }
    return E_OK;
}

int fs_stat(const char *path, Ent *e)
{
    char abs[PATHMAX];
    int r = fs_abspath(path, abs);
    return r ? r : stat_abs(abs, e);
}

int fs_opendir(const char *path, Dir *d)
{
    Ent e;
    int r = fs_stat(path, &e);
    if (r) return r == E_NOTFOUND ? E_NOPATH : r;
    if (!(e.attr & A_DIR)) return E_NOTDIR;
    dir_open(d, e.clus);
    return E_OK;
}

/* cil zapisu: rodicovsky adresar + nazev; exist = nalezena stavajici polozka */
typedef struct { char abs[PATHMAX]; u16 parent; u8 raw[11]; bool exist; Ent e; } Target;

static int target(const char *path, Target *t)
{
    int r = fs_abspath(path, t->abs);
    if (r) return r;
    if (!t->abs[1]) return mounted ? E_ISDIR : E_IO;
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
    t->exist = dir_find(p.clus, name, &t->e) == E_OK;
    return E_OK;
}

static void stamp(u8 *raw)
{
    DateTime t;
    rtc_read(&t);
    wr16(raw + 22, t.hour << 11 | t.min << 5 | t.sec / 2);
    wr16(raw + 24, (t.year - 1980) << 9 | t.mon << 5 | t.day);
}

static int zero_cluster(u16 c)
{
    memset(cbuf, 0, csize);
    return disk_write(clus_lba(c), spc, cbuf) ? E_IO : E_OK;
}

static int dir_add(u16 parent, const u8 *raw)
{
    Dir d;
    u8 *r;
    dir_open(&d, parent);
    while ((r = dir_raw(&d)))
        if (!r[0] || r[0] == 0xE5) {
            memcpy(r, raw, 32);
            return put_sector(d.lba, d.buf) ? E_IO : E_OK;
        }
    if (!parent) return E_DIRFULL;                  /* koren ma pevnou velikost */
    u16 last = parent, c;
    while (valid(fat[last])) last = fat[last];
    int e = chain_alloc(1, &c);
    if (e) return e;
    if ((e = zero_cluster(c))) { chain_free(c); return e; }
    fat_set(last, c);
    if ((e = fat_flush())) return e;
    u8 sec[512];
    memset(sec, 0, 512);
    memcpy(sec, raw, 32);
    return put_sector(clus_lba(c), sec) ? E_IO : E_OK;
}

/* smaze polozku i pripadne dlouhe nazvy (LFN) z Windows/Linuxu pred ni */
static int dir_remove(u16 parent, u32 lba, u16 off)
{
    struct { u32 lba; u16 off; } run[21];
    int n = 0;
    Dir d;
    u8 *r;
    dir_open(&d, parent);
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
            if (disk_read(run[n].lba, 1, s)) return E_IO;
            s[run[n].off] = 0xE5;
            if (put_sector(run[n].lba, s)) return E_IO;
        }
        return E_OK;
    }
    return E_NOTFOUND;
}

/* zapsat polozku souboru (novou, nebo prepsat starou a uvolnit jeji data) */
static int commit(Target *t, u16 first, u32 size, const Ent *times)
{
    u8 raw[32];
    int e = fat_flush();
    if (e) return e;
    memset(raw, 0, 32);
    memcpy(raw, t->raw, 11);
    raw[11] = A_ARC;
    stamp(raw);
    if (times) { wr16(raw + 22, times->time); wr16(raw + 24, times->date); }
    wr16(raw + 26, first);
    wr32(raw + 28, size);
    if (!t->exist) {
        e = dir_add(t->parent, raw);
        if (e) { chain_free(first); fat_flush(); }
        return e;
    }
    u8 s[512];
    if (disk_read(t->e.lba, 1, s)) return E_IO;
    memcpy(s + t->e.off, raw, 32);
    if (put_sector(t->e.lba, s)) return E_IO;
    chain_free(t->e.clus);
    return fat_flush();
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
    if (e->attr & A_DIR) return E_ISDIR;
    if (off >= e->size) return 0;
    if (len > e->size - off) len = e->size - off;
    u8 *out = buf;
    u32 done = 0;
    u16 c = e->clus;
    for (u32 skip = off / csize; skip && valid(c); skip--) c = fat[c];
    off %= csize;
    while (done < len) {
        if (!valid(c)) return E_IO;
        u32 n = csize - off;
        if (n > len - done) n = len - done;
        if (!off && n == csize) {
            if (disk_read(clus_lba(c), spc, out + done)) return E_IO;
        } else {
            if (disk_read(clus_lba(c), spc, cbuf)) return E_IO;
            memcpy(out + done, cbuf + off, n);
        }
        done += n;
        off = 0;
        c = fat[c];
    }
    return done;
}

int fs_write(const char *path, const void *buf, u32 len)
{
    Target t;
    u16 first;
    int e = target(path, &t);
    if (e || (e = writable(&t))) return e;
    if ((e = chain_alloc((len + csize - 1) / csize, &first))) return e;
    const u8 *p = buf;
    u32 left = len;
    for (u16 c = first; left; c = fat[c]) {
        u32 n = left < csize ? left : csize;
        memset(cbuf, 0, csize);
        memcpy(cbuf, p, n);
        if (disk_write(clus_lba(c), spc, cbuf)) { chain_free(first); fat_flush(); return E_IO; }
        p += n;
        left -= n;
    }
    return commit(&t, first, len, NULL);
}

/* pripise na konec bez prepisovani celeho souboru */
int fs_append(const char *path, const void *buf, u32 len)
{
    Target t;
    u16 last = 0, first = 0;
    const u8 *p = buf;
    u32 left = len;
    int e = target(path, &t);
    if (e || (e = writable(&t))) return e;
    if (!t.exist) return fs_write(path, buf, len);
    for (u16 c = t.e.clus; valid(c); c = fat[c]) last = c;
    u32 used = t.e.size % csize, room = used ? csize - used : 0;
    u32 now = left < room ? left : room;
    if ((e = chain_alloc((left - now + csize - 1) / csize, &first))) return e;
    if (now) {                                      /* doplnit posledni cluster */
        if (!last || disk_read(clus_lba(last), spc, cbuf)) { chain_free(first); return E_IO; }
        memcpy(cbuf + used, p, now);
        if (disk_write(clus_lba(last), spc, cbuf)) { chain_free(first); return E_IO; }
        p += now;
        left -= now;
    }
    for (u16 c = first; left; c = fat[c]) {
        u32 n = left < csize ? left : csize;
        memset(cbuf, 0, csize);
        memcpy(cbuf, p, n);
        if (disk_write(clus_lba(c), spc, cbuf)) { chain_free(first); fat_flush(); return E_IO; }
        p += n;
        left -= n;
    }
    if (first && last) fat_set(last, first);
    if ((e = fat_flush())) return e;
    u8 s[512], *r = s + t.e.off;
    if (disk_read(t.e.lba, 1, s)) return E_IO;
    if (!last) wr16(r + 26, first);
    wr32(r + 28, t.e.size + len);
    stamp(r);
    return put_sector(t.e.lba, s) ? E_IO : E_OK;
}

int fs_copy(const char *src, const char *dst)
{
    char abs[PATHMAX];
    Ent s;
    Target t;
    u16 first;
    int e = fs_abspath(src, abs);
    if (e || (e = stat_abs(abs, &s)) || (e = target(dst, &t))) return e;
    if (s.attr & A_DIR) return E_ISDIR;
    if (!strcmp(abs, t.abs)) return E_SAME;
    if ((e = writable(&t))) return e;
    if ((e = chain_alloc((s.size + csize - 1) / csize, &first))) return e;
    u16 from = s.clus;
    for (u16 c = first; valid(c); c = fat[c], from = fat[from])
        if (!valid(from) || disk_read(clus_lba(from), spc, cbuf) || disk_write(clus_lba(c), spc, cbuf)) {
            chain_free(first);
            fat_flush();
            return E_IO;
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
    if ((e = dir_remove(t.parent, t.e.lba, t.e.off))) return e;
    chain_free(t.e.clus);
    return fat_flush();
}

int fs_mkdir(const char *path)
{
    Target t;
    u16 c;
    int e = target(path, &t);
    if (e) return e == E_ISDIR ? E_EXISTS : e;
    if (t.exist) return E_EXISTS;
    if ((e = chain_alloc(1, &c))) return e;
    memset(cbuf, 0, csize);
    for (int i = 0; i < 2; i++) {                   /* "." a ".." */
        u8 *r = cbuf + i * 32;
        memset(r, ' ', 11);
        r[0] = '.';
        if (i) r[1] = '.';
        r[11] = A_DIR;
        stamp(r);
        wr16(r + 26, i ? t.parent : c);
    }
    u8 raw[32];
    memcpy(raw, cbuf, 32);
    memcpy(raw, t.raw, 11);
    e = disk_write(clus_lba(c), spc, cbuf) ? E_IO : fat_flush();
    if (!e) e = dir_add(t.parent, raw);
    if (e) { chain_free(c); fat_flush(); }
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
    dir_open(&d, t.e.clus);
    while (fs_next(&d, &x)) if (!is_dots(&x)) return E_NOTEMPTY;
    if ((e = dir_remove(t.parent, t.e.lba, t.e.off))) return e;
    chain_free(t.e.clus);
    return fat_flush();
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
    if (path_inside(abs, fs_cwd)) return E_INUSE;
    return deltree_abs(abs);
}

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
    if (disk_read(s.e.lba, 1, sec)) return E_IO;
    memcpy(raw, sec + s.e.off, 32);
    memcpy(raw, t.raw, 11);
    raw[12] = 0;
    if ((e = dir_add(t.parent, raw))) return e;
    if ((e = dir_remove(s.parent, s.e.lba, s.e.off))) return e;
    if (dir && s.parent != t.parent) {              /* opravit ".." */
        if (disk_read(clus_lba(s.e.clus), 1, sec)) return E_IO;
        wr16(sec + 32 + 26, t.parent);
        if (put_sector(clus_lba(s.e.clus), sec)) return E_IO;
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
    if (disk_read(t.e.lba, 1, s)) return E_IO;
    s[t.e.off + 11] = (s[t.e.off + 11] | set) & ~clr;
    return put_sector(t.e.lba, s) ? E_IO : E_OK;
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
