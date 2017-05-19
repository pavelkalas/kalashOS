/* Instalace na disk pocitace (INSTALL) a vypis disku (DISKS).
 * Disk dostane MBR a jeden oddil FAT16: 2048 vyhrazenych sektoru (bootsektor, od 8. jadro a za nim slovniky)
 * a za nimi soubory zkopirovane z C:. Oddil je typu EFI, aby z nej umel startovat BIOS i UEFI. Stejne vypada i obraz na flashku (tools/mkusb.sh). */
#include "kernel.h"

#define PART    2048                                /* zacatek oddilu na disku */
#define RSV     2048                                /* vyhrazene sektory svazku */
#define KREL    8                                   /* jadro od zacatku svazku */
#define KMAX    896                                 /* jadro a za nim slovniky, viz tools/mkimg.sh */
#define PMAX    1024
#define SYSN    (KMAX + PMAX)
#define ROOTN   512                                 /* polozek v korenovem adresari */
#define VOLMAX  4194304u                            /* FAT16 s clustery 32 KB umi 2 GB */
#define VOLMIN  81920u                              /* 40 MB */

extern const u8 mbr_bin[];

static u32 rd16(const u8 *p) { return p[0] | p[1] << 8; }
static u32 rd32(const u8 *p) { return rd16(p) | rd16(p + 2) << 16; }
static void wr16(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; }
static void wr32(u8 *p, u32 v) { wr16(p, v); wr16(p + 2, v >> 16); }

/* ---- co je na disku ---- */
static bool ours(Disk *d, u32 lba, u8 *vbr)         /* je na oddilu KalashOS z instalatoru? */
{
    return !disk_io(d, lba, 1, vbr, false) && rd16(vbr + 510) == 0xAA55 && !memcmp(vbr + 3, "KALASHOS", 8) &&
           rd32(vbr + 494) == KREL && rd32(vbr + 28) == lba && rd16(vbr + 14) == RSV;
}

static const char *kind(u8 t)
{
    switch (t) {
    case 0x01: case 0x04: case 0x06: case 0x0E: return "FAT16";
    case 0x0B: case 0x0C: return "FAT32";
    case 0x07: return "Windows (NTFS nebo exFAT)";
    case 0x05: case 0x0F: return "rozšířený oddíl";
    case 0x82: return "Linux swap";
    case 0x83: return "Linux";
    case 0x8E: return "Linux LVM";
    case 0xEF: return "EFI";
    case 0xA5: case 0xA6: case 0xA9: return "BSD";
    default: return "neznámý oddíl";
    }
}

/* popise obsah, kazdy oddil na radek; vraci zacatek oddilu s KalashOS, nebo 0 */
static u32 contents(Disk *d, char *out, int size)
{
    static u8 b[512], v[512];
    u32 found = 0;
    int n = 0, len = 0;
    char s[16];
    Disk part = *d;
    out[0] = 0;
#define ADD(...) do { if (len < size - 1) len += snprintf(out + len, size - len, __VA_ARGS__); if (len > size - 1) len = size - 1; } while (0)
    if (disk_io(d, 0, 1, b, false)) { ADD("disk nejde přečíst"); return 0; }
    if (rd16(b + 510) != 0xAA55) {
        for (int i = 0; i < 512; i++) if (b[i]) n++;
        ADD(n ? "neznámý obsah" : "nic, disk je prázdný");
        return 0;
    }
    if (!memcmp(b + 54, "FAT", 3) || !memcmp(b + 82, "FAT", 3)) { ADD("svazek FAT bez oddílů"); return 0; }
    if (!memcmp(b + 3, "NTFS", 4)) { ADD("svazek NTFS bez oddílů"); return 0; }
    if (b[450] == 0xEE && !disk_io(d, 1, 1, v, false) && !memcmp(v, "EFI PART", 8)) {
        u32 at = rd32(v + 72), cnt = rd32(v + 80), esz = rd32(v + 84);
        for (u32 i = 0; i < cnt && i < 128 && esz == 128; i++) {
            if (i % 4 == 0 && disk_io(d, at + i / 4, 1, v, false)) break;
            const u8 *e = v + i % 4 * 128;
            if (!(rd32(e) | rd32(e + 4))) continue;
            if (++n > 6) continue;
            part.sectors = rd32(e + 40) - rd32(e + 32) + 1;
            ADD("%s%s", n > 1 ? "\n" : "", disk_size(&part, s, sizeof s));
            for (int k = 0; k < 36; k++) {
                u32 c = rd16(e + 56 + k * 2);
                if (!c) break;
                if (!k) ADD(" ");
                ADD("%c", c < 127 ? (int)c : (uni_to_852(c) ? uni_to_852(c) : '?'));
            }
        }
        if (n > 6) ADD("\na další, celkem %d oddílů", n);
        if (!n) ADD("tabulka GPT bez oddílů");
        return 0;
    }
    for (int i = 0; i < 4; i++) {
        const u8 *e = b + 446 + i * 16;
        if (!e[4]) continue;
        part.sectors = rd32(e + 12);
        bool k = ours(d, rd32(e + 8), v);
        if (k && !found) found = rd32(e + 8);
        ADD("%s%s %s", n++ ? "\n" : "", disk_size(&part, s, sizeof s), k ? "KalashOS" : kind(e[4]));
    }
    if (!n) ADD("bez oddílů");
#undef ADD
    return found;
}

void install_list(void)
{
    char s[16];
    static char t[512];
    if (!ndisks) kprintf("Žádný disk nebyl nalezen.\n");
    for (int i = 0; i < ndisks && !kbd_break; i++) {
        Disk *d = &disks[i];
        term_color((term_base & 0xF0) | 0x0B);
        kprintf("%2d  %-6s  %12s  ", i + 1, d->bus, disk_size(d, s, sizeof s));
        term_color(term_base);
        kprintf("%s%s\n", d->model, d == sys_disk ? "   (běží z něj systém)" : "");
        VolInfo v;
        for (int k = 0; fs_volume(k, &v); k++) if (v.letter && v.d == d) kprintf("            %c: %s\n", v.letter, v.label[0] ? v.label : "bez jmenovky");
        contents(d, t, sizeof t);
        for (char *p = t; *p; ) {
            char *e = strchr(p, '\n');
            if (e) *e = 0;
            kprintf("            %s\n", p);
            p = e ? e + 1 : p + strlen(p);
        }
    }
}

/* ---- UEFI ---- */
#define LOADER "\\EFI\\BOOT\\BOOTX64.EFI"
int install_loader(void)                            /* zavadec z balicku za jadrem, jen kdyz tam jeste neni stejny */
{
    static u8 cur[65536];
    int n = 0;
    Ent e;
    const char *p = pack_get("BOOTX64.EFI", &n);
    if (!p) return E_NOTFOUND;
    if (!fs_stat(LOADER, &e) && (int)e.size == n && n <= (int)sizeof cur && fs_read(&e, 0, cur, n) == n && !memcmp(cur, p, n)) return E_OK;
    fs_mkdir("\\EFI");
    fs_mkdir("\\EFI\\BOOT");
    return fs_write(LOADER, p, n);
}

void install_mode(int w, int h)                     /* pod UEFI prepina rozliseni zavadec, a cte ho z bootsektoru */
{
    static u8 v[512];
    if (disk_read(0, 1, v) || memcmp(v + 3, "KALASHOS", 8) || (rd16(v + 502) == (u32)w && rd16(v + 504) == (u32)h)) return;
    wr16(v + 502, w);
    wr16(v + 504, h);
    disk_write(0, 1, v);
}

/* ---- zapis ---- */
static Disk *dst;
static u32 vol, spc, nclus, fatn, data, next;       /* cilovy svazek; next = prvni volny cluster */
static u16 fat[65536];
static u8 buf[65536], back[65536];
static u32 done, total;                             /* prubeh v sektorech */
static char what[80];
bool fs_frozen;
static const char *error;

static void progress(void)
{
    int w = 50, x = (SCR_W - w) / 2, y = SCR_H / 2, k = total ? (int)((done >> 3) * w / ((total >> 3) + 1)) : 0;
    char t[60];
    snprintf(t, sizeof t, "%-50s", what);
    v_text(x, y - 1, t, 0x70, BL_NONE);
    v_fill(x, y + 1, w, 1, '░', 0x78);
    if (k) v_fill(x, y + 1, k > w ? w : k, 1, '█', 0x72);
    ui_idle();
}

/* zapise a hned precte zpatky: spatny disk nebo ovladac se tak pozna driv, nez se z nej bude startovat */
static bool put(u32 lba, u32 n, const void *b)
{
    const u8 *p = b;
    while (n) {
        u32 k = n > 128 ? 128 : n;
        if (disk_io(dst, lba, k, (void *)p, true)) { error = "Na disk se nepodařilo zapsat."; return false; }
        if (disk_io(dst, lba, k, back, false) || memcmp(back, p, k * 512)) { error = "Zapsaná data se nepodařilo přečíst zpátky."; return false; }
        lba += k; p += k * 512; n -= k; done += k;
        progress();
    }
    return true;
}

static u32 alloc(u32 clusters)                      /* souvisly retezec */
{
    u32 c = next;
    if (next + clusters > nclus + 2) { error = "Soubory se na disk nevejdou."; return 0; }
    for (u32 i = 0; i < clusters; i++) fat[c + i] = i + 1 < clusters ? c + i + 1 : 0xFFFF;
    next += clusters;
    return c;
}
static u32 clus(u32 c) { return data + (c - 2) * spc; }

static void entry(u8 *e, const char *name, const Ent *s, u32 c, u32 size)
{
    memset(e, 0, 32);
    memset(e, ' ', 11);
    if (name[0] == '.') memcpy(e, name, strlen(name));
    else for (int i = 0; *name; name++) if (*name == '.') i = 8; else if (i < 11) e[i++] = *name;
    if (e[0] == 0xE5) e[0] = 5;
    e[11] = s->attr;
    wr16(e + 22, s->time);
    wr16(e + 24, s->date);
    wr16(e + 26, c);
    wr32(e + 28, size);
}

static bool copy_file(const Ent *e, u32 c)
{
    for (u32 off = 0; off < e->size; off += sizeof buf) {
        u32 n = e->size - off < sizeof buf ? e->size - off : sizeof buf;
        memset(buf, 0, sizeof buf);
        if (fs_read(e, off, buf, n) < 0) { error = "Soubor z C: nejde přečíst."; return false; }
        if (!put(clus(c) + off / 512, (n + 511) / 512, buf)) return false;
    }
    return true;
}

/* zkopiruje adresar na misto lba (max = sektoru); self 0 = koren */
static bool copy_dir(const char *path, u32 lba, u32 max, u32 self, u32 parent, const Ent *me)
{
    u8 sec[512];
    u32 n = 0;
    Dir d;
    Ent e;
    memset(sec, 0, sizeof sec);
#define NEXT() do { if (++n % 16 == 0) { if (n / 16 > max || !put(lba + n / 16 - 1, 1, sec)) goto bad; memset(sec, 0, sizeof sec); } } while (0)
    if (self) {
        entry(sec, ".", me, self, 0); NEXT();
        entry(sec + 32, "..", me, parent, 0); NEXT();
    } else {
        Ent v = { .attr = A_VOL, .time = 0, .date = 33 };
        entry(sec, "", &v, 0, 0);
        memcpy(sec, "KALASHOS   ", 11);
        NEXT();
    }
    if (fs_opendir(path, &d)) goto bad;
    while (fs_next(&d, &e)) {
        if (is_dots(&e) || e.attr & A_VOL) continue;
        char sub[PATHMAX];
        path_join(sub, path, e.name);
        u32 c = 0, bytes = e.size, cs = spc * 512;
        snprintf(what, sizeof what, "%pP", sub);
        if (e.attr & A_DIR) {
            Dir k;
            Ent x;
            u32 cnt = 3;                            /* ".", ".." a konec */
            if (fs_opendir(sub, &k)) goto bad;
            while (fs_next(&k, &x)) cnt++;
            u32 need = (cnt * 32 + cs - 1) / cs;
            if (!(c = alloc(need))) return false;
            memset(buf, 0, sizeof buf);
            for (u32 i = 0; i < need; i++) if (!put(clus(c + i), spc, buf)) return false;
            if (!copy_dir(sub, clus(c), need * spc, c, self, &e)) return false;
            bytes = 0;
        } else if (bytes) {
            if (!(c = alloc((bytes + cs - 1) / cs)) || !copy_file(&e, c)) return false;
        }
        entry(sec + n % 16 * 32, e.name, &e, c, bytes);
        NEXT();
    }
#undef NEXT
    return !(n % 16) || (n / 16 < max && put(lba + n / 16, 1, sec));
bad:
    if (!error) error = "Adresář z C: nejde zkopírovat.";
    return false;
}

static u32 measure(const char *path)                /* sektoru vsech souboru, jen pro ukazatel a kontrolu mista */
{
    Dir d;
    Ent e;
    u32 n = 0;
    if (fs_opendir(path, &d)) return 0;
    while (fs_next(&d, &e)) {
        if (is_dots(&e) || e.attr & A_VOL) continue;
        char sub[PATHMAX];
        path_join(sub, path, e.name);
        n += e.attr & A_DIR ? 64 + measure(sub) : (e.size + 511) / 512;
    }
    return n;
}

static bool copy_system(u32 at)                     /* jadro a slovniky */
{
    strlcpy(what, "Jádro systému", sizeof what);
    for (u32 i = 0; i < SYSN; i += 128) {
        if (disk_read(sys_kernel + i, 128, buf)) { error = "Systém nejde přečíst z média."; return false; }
        if (!put(at + KREL + i, 128, buf)) return false;
    }
    return true;
}

/* bootsektor: kod z toho naseho, popis svazku podle ciloveho disku (old), nebo novy */
static bool make_vbr(u8 *v, const u8 *old, u32 lba, u32 secs)
{
    if (disk_read(0, 1, v)) { error = "Systém nejde přečíst z média."; return false; }
    if (old) { memcpy(v + 3, old + 3, 59); memcpy(v + 502, old + 502, 4); }
    else {
        memset(v + 3, 0, 59);
        memcpy(v + 3, "KALASHOS", 8);
        wr16(v + 11, 512); v[13] = spc; wr16(v + 14, RSV); v[16] = 2; wr16(v + 17, ROOTN);
        v[21] = 0xF8; wr16(v + 22, fatn); wr16(v + 24, 63); wr16(v + 26, 255);
        wr32(v + 28, lba); wr32(v + 32, secs);
        v[36] = 0x80; v[38] = 0x29; wr32(v + 39, rand32());
        memcpy(v + 43, "KALASHOS   FAT16   ", 19);
    }
    wr32(v + 494, KREL);
    v[500] = 0;
    return true;
}

/* ucet spravce zapise bezny FAT ovladac: nova instalace se na chvili stane jednotkou C: */
static bool add_admin(void)
{
    Disk *d = sys_disk;
    u32 base = sys_base;
    disk_flush();
    sys_disk = dst;
    sys_base = vol;
    int r = fs_init();
    if (!r) r = auth_admin_store();
    disk_flush();
    sys_disk = d;
    sys_base = base;
    if (fs_init()) r = E_IO;
    if (r) error = "Účet správce se nepodařilo uložit.";
    return !r;
}

static bool install(u32 secs)
{
    static u8 v[512], m[512];
    static const Ent none;
    vol = PART;
    spc = secs <= 262144 ? 4 : secs <= 524288 ? 8 : secs <= 1048576 ? 16 : secs <= 2097152 ? 32 : 64;
    for (fatn = 1; ; fatn++) {
        data = vol + RSV + 2 * fatn + ROOTN / 16;
        nclus = (vol + secs - data) / spc;
        if ((nclus + 2) * 2 <= fatn * 512) break;
    }
    if (nclus > 65524) nclus = 65524;
    memset(fat, 0, sizeof fat);
    fat[0] = 0xFFF8; fat[1] = 0xFFFF;
    next = 2;

    strlcpy(what, "Příprava disku", sizeof what);
    memset(buf, 0, sizeof buf);                     /* zrusit stare oddily, i zalozni tabulku GPT na konci */
    if (!put(0, 64, buf) || (dst->sectors != 0xFFFFFFFF && !put(dst->sectors - 34, 34, buf))) return false;
    if (!put(vol, 64, buf) || !put(vol + RSV + 2 * fatn, ROOTN / 16, buf)) return false;
    if (!copy_system(vol) || !copy_dir("\\", vol + RSV + 2 * fatn, ROOTN / 16, 0, 0, &none)) return false;
    strlcpy(what, "Dokončování", sizeof what);
    if (!put(vol + RSV, fatn, fat) || !put(vol + RSV + fatn, fatn, fat)) return false;
    if (!make_vbr(v, NULL, vol, secs) || !put(vol, 1, v) || !add_admin()) return false;

    memcpy(m, mbr_bin, 512);                        /* az nakonec: nedokoncena instalace nesmi startovat */
    wr32(m + 440, rand32());
    u8 *e = m + 446;
    e[0] = 0x80; e[1] = 0xFE; e[2] = 0xFF; e[3] = 0xFF; e[4] = 0xEF; e[5] = 0xFE; e[6] = 0xFF; e[7] = 0xFF;
    wr32(e + 8, vol); wr32(e + 12, secs);
    if (disk_sync(dst)) { error = "Na disk se nepodařilo zapsat."; return false; }
    return put(0, 1, m);
}

static bool update(u32 lba)                         /* jen system, soubory zustanou; zavadec pro UEFI si pak vymeni sam */
{
    static u8 old[512], v[512], m[512];
    if (!ours(dst, lba, old) || !copy_system(lba) || !make_vbr(v, old, lba, 0)) { if (!error) error = "Oddíl se změnil."; return false; }
    if (disk_io(dst, 0, 1, m, false)) { error = "Disk nejde přečíst."; return false; }
    for (int i = 0; i < 4; i++) if (rd32(m + 454 + i * 16) == lba) m[450 + i * 16] = 0xEF;
    return put(lba, 1, v) && put(0, 1, m);
}

/* ---- pruvodce ---- */
void install_run(void)
{
    static char list[MAXDISK][76], text[900], old[512];
    const char *it[MAXDISK];
    Disk *who[MAXDISK];
    char s[16], word[16];
    int n = 0;
    if (!sys_disk) { ui_msg("Instalace", "Systém neví, z jakého disku běží,\ntakže nemá co instalovat.", true); return; }
    for (int i = 0; i < ndisks; i++) {
        if (&disks[i] == sys_disk) continue;
        snprintf(list[n], sizeof list[n], "%-6s %10s  %s", disks[i].bus, disk_size(&disks[i], s, sizeof s), disks[i].model);
        it[n] = list[n];
        who[n++] = &disks[i];
    }
    if (!n) { ui_msg("Instalace", "Kromě disku, ze kterého systém běží, tu žádný jiný není.\n\nPokud ho počítač má, zkuste řadič v BIOSu přepnout do režimu\nAHCI (místo RAID, RST nebo VMD).", true); return; }
    int k = ui_menu("Na který disk nainstalovat?", it, n, 0);
    if (k < 0) return;
    dst = who[k];
    if (dst->sectors < VOLMIN + PART + 64) { ui_msg("Instalace", "Disk je moc malý, potřeba je aspoň 42 MB.", true); return; }

    u32 have = contents(dst, old, sizeof old);
    bool up = false;
    if (have) {
        int r = ui_ask("Instalace", "Na disku už KalashOS je.\n\nAktualizace vymění jen systém, soubory na disku zůstanou.\nNová instalace smaže celý disk.",
                       "Aktualizovat|Nainstalovat znovu|Zpět", false);
        if (r < 0 || r == 2) return;
        up = r == 0;
    }
    if (!up) {
        if (!auth_admin_ask()) return;
        snprintf(text, sizeof text, "Z disku se NENÁVRATNĚ SMAŽE VŠECHNO, i jiné systémy:\n\n%s %s, %s\n\nTeď je na něm:\n%s",
                 dst->bus, dst->model, disk_size(dst, s, sizeof s), old);
        if (ui_ask("Smazat celý disk?", text, "Zpět|Pokračovat", true) != 1) return;
        word[0] = 0;
        if (!ui_input("Smazat celý disk?", "Pro potvrzení napište SMAZAT:", word, sizeof word)) return;
        if (stricmp(word, "SMAZAT") && stricmp(word, "SMAYAT")) {      /* Z a Y prohazuje F12 */ ui_msg("Instalace", "Zrušeno, na disku se nic nezměnilo.", false); return; }
    }

    u32 secs = dst->sectors - PART - 34, files = up ? 0 : measure("\\");
    if (secs > VOLMAX) secs = VOLMAX;
    error = NULL;
    done = 0;
    total = SYSN + files + (up ? 0 : 1100);
    if (files > secs - RSV - 1024) { ui_msg("Instalace", "Soubory z C: se na disk nevejdou.", true); return; }
    if (!up && install_loader()) { ui_msg("Instalace", "Na C: se nepodařilo uložit zavaděč pro UEFI.\nJe tam dost místa?", true); return; }
    log_event("AUDIT", "INSTALL %s %s", dst->bus, dst->model);
    fs_unmount(dst);
    disk_flush();
    ui_push();
    v_cursor_show(false);
    ui_window((SCR_W - 58) / 2, SCR_H / 2 - 4, 58, 8, 0x70, up ? "Aktualizace" : "Instalace", false);
    fs_frozen = true;
    bool ok = (up ? update(have) : install(secs)) && !disk_sync(dst);
    fs_frozen = false;
    ui_pop();
    if (!ok) {
        snprintf(text, sizeof text, "%s\n\n%s", error ? error : "Na disk se nepodařilo zapsat.", up ? "Zkuste aktualizaci znovu." : "Instalace není dokončená, z disku se startovat nedá.");
        ui_msg("Instalace se nepovedla", text, true);
        return;
    }
    if (ui_ask("Hotovo", sys_media ? "KalashOS je na disku.\n\nVytáhněte instalační médium a restartujte počítač.\nKdyby naběhl jiný systém, vyberte tento disk v BIOSu jako první."
                                   : "KalashOS je na disku.\n\nPo restartu vyberte tento disk v BIOSu jako první.", "Restartovat|Zpět do systému", false) == 0) reboot();
}
