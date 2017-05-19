/* Nastaveni systemu: soubor \SYSTEM\SETTINGS.CFG a prikaz SETTINGS.
 * cfg = s cim system bezi; okno upravuje kopii ed a ulozi ji, plati az po restartu. */
#include "kernel.h"

#define PATH "\\SYSTEM\\SETTINGS.CFG"
Settings cfg;
static Settings ed, disk, first;                    /* upravovane, posledne ulozene, pri zapnuti */

void settings_defaults(Settings *s)
{
    memset(s, 0, sizeof *s);
    s->res_w = 1024; s->res_h = 768;
    s->color = 0x07;
    s->ip = 0x0A00020F; s->mask = 0xFFFFFF00; s->gw = 0x0A000202; s->dns = 0x0A000203;
    strlcpy(s->web_path, "\\WEB", sizeof s->web_path);
    strlcpy(s->upd_url, "https://raw.githubusercontent.com/pavelkalas/kalashOS/main/update/kalashos.upd", sizeof s->upd_url);
    s->web_port = 80;
    s->web_live = s->web_list = s->autoexec = 1;
    s->tries = 5;
    s->lock_secs = 30;
    s->min_pass = 4;
}

/* ---- soubor: klic=hodnota ---- */
enum { K_NUM, K_IP, K_TEXT, K_HEX };
#define F(f) offsetof(Settings, f)
static const struct { const char *key; u8 kind; u16 off; int min, max; } keys[] = {
    { "obraz_sirka", K_NUM, F(res_w), 640, MAX_W * 8 }, { "obraz_vyska", K_NUM, F(res_h), 400, MAX_H * 16 },
    { "barva", K_HEX, F(color), 0, 255 }, { "sit_rucne", K_NUM, F(net_static), 0, 1 },
    { "ip", K_IP, F(ip), 0, 0 }, { "maska", K_IP, F(mask), 0, 0 }, { "brana", K_IP, F(gw), 0, 0 }, { "dns", K_IP, F(dns), 0, 0 },
    { "web_start", K_NUM, F(web_auto), 0, 1 }, { "web_cesta", K_TEXT, F(web_path), 0, 0 }, { "web_heslo", K_TEXT, F(web_pass), 0, 0 }, { "aktualizace", K_TEXT, F(upd_url), 0, 0 }, { "web_port", K_NUM, F(web_port), 1, 65535 },
    { "web_obnova", K_NUM, F(web_live), 0, 1 }, { "web_vypis", K_NUM, F(web_list), 0, 1 },
    { "pokusy", K_NUM, F(tries), 1, 20 }, { "blokace", K_NUM, F(lock_secs), 5, 3600 }, { "zamek_minut", K_NUM, F(autolock), 0, 240 },
    { "min_heslo", K_NUM, F(min_pass), 4, 20 }, { "start", K_NUM, F(boot_mode), 0, 2 }, { "klavesnice", K_NUM, F(keyb), 0, 2 },
    { "autoexec", K_NUM, F(autoexec), 0, 1 }, { "inteligence", K_NUM, F(intel), 0, 1 }, { "autorun", K_NUM, F(autorun), 0, 1 },
};
#define NKEYS (int)(sizeof keys / sizeof *keys)

static bool good_mask(u32 m) { return m && m != 0xFFFFFFFF && !(~m & (~m + 1)); }

int settings_load(Settings *s)                      /* chybne hodnoty se preskoci */
{
    static char t[2048];
    Ent e;
    settings_defaults(s);
    if (s == &cfg) first = *s;
    const Cred *o = sys_on();
    int r = fs_stat(PATH, &e), n = r ? r : fs_read(&e, 0, t, sizeof t - 1);
    sys_off(o);
    if (n < 0) return n;
    t[n] = 0;
    for (char *p = t; *p;) {
        char *line = p, *eq;
        while (*p && *p != '\n') { if (*p == '\r') *p = 0; p++; }
        if (*p) *p++ = 0;
        if (line[0] == '#' || !(eq = strchr(line, '='))) continue;
        *eq++ = 0;
        for (int i = 0; i < NKEYS; i++) {
            if (stricmp(keys[i].key, line)) continue;
            void *f = (u8 *)s + keys[i].off;
            const char *q = eq;
            u32 ip;
            int v = 0;
            switch (keys[i].kind) {
            case K_IP: if (net_parse_ip(eq, &ip)) *(u32 *)f = ip; break;
            case K_TEXT: if (*eq) strlcpy(f, eq, PATHMAX); break;
            case K_HEX:
                for (; *q; q++) v = v * 16 + (isdig(*q) ? *q - '0' : toup(*q) - 'A' + 10);
                if (v >= 0 && v <= 255) *(int *)f = v;
                break;
            default:
                v = parse_int(&q);
                if (!*q && v >= keys[i].min && v <= keys[i].max) *(int *)f = v;
            }
        }
    }
    s->res_w &= ~7;
    if (!good_mask(s->mask)) s->mask = 0xFFFFFF00;
    if (s == &cfg) first = *s;
    return E_OK;
}

static int save(const Settings *s)
{
    static char t[2048];
    char ip[16];
    int n = snprintf(t, sizeof t, "# Nastavení KalashOS, mění ho příkaz SETTINGS\r\n");
    for (int i = 0; i < NKEYS; i++) {
        const void *f = (const u8 *)s + keys[i].off;
        n += snprintf(t + n, sizeof t - n, "%s=", keys[i].key);
        if (keys[i].kind == K_IP) n += snprintf(t + n, sizeof t - n, "%s\r\n", net_ipstr(*(const u32 *)f, ip));
        else if (keys[i].kind == K_TEXT) n += snprintf(t + n, sizeof t - n, "%s\r\n", (const char *)f);
        else n += snprintf(t + n, sizeof t - n, keys[i].kind == K_HEX ? "%02X\r\n" : "%d\r\n", *(const int *)f);
    }
    install_mode(s->res_w, s->res_h);
    return sys_write(PATH, t, n);
}

void settings_editor(void)
{
    Settings s;
    settings_load(&s);
    s.intel = cfg.intel;
    s.autorun = cfg.autorun;
    int r = save(&s);
    if (r) ui_msg("Nastavení nelze uložit", fs_error(r), true);
}

/* QEMU zna adresu a port od spusteni; po jejich zmene ho musi spoustec pustit znovu */
bool settings_need_relaunch(void)
{
    Settings s;
    settings_load(&s);
    return s.net_static != first.net_static || s.web_port != first.web_port
        || (s.net_static && (s.ip != first.ip || s.mask != first.mask || s.gw != first.gw || s.dns != first.dns));
}

/* ---- okno ---- */
enum { C_VIDEO, C_NET, C_WEB, C_USERS, C_SEC, C_BOOT, C_EDIT, NCAT };
static const char *const cats[NCAT] = { "Obraz", "Síť", "HTTP server", "Uživatelé", "Zabezpečení", "Start systému", "Editor" };
enum { T_BOOL, T_PICK, T_NUM, T_IP, T_PATH, T_RES, T_COLOR, T_USER, T_ADD, T_RESET, T_PASS, T_URL };
typedef struct { u8 cat, type; u16 off; const char *label; const char *const *opts; int min, max; const char *unit, *help; } Item;

static const char *const how[] = { "Automaticky (DHCP)", "Ručně", NULL };
static const char *const boots[] = { "Logo", "Podrobný výpis", "Co nejrychleji", NULL };
static const char *const keybs[] = { "Podle AUTOEXEC.BAT", "Česká", "Americká", NULL };
static const Item items[] = {
    { C_VIDEO, T_RES, F(res_w), "Rozlišení", NULL, 0, 0, "", "Enter nabídne běžná rozlišení i vlastní rozměr. Kdyby se obraz nepovedl, stiskněte při startu F8." },
    { C_VIDEO, T_COLOR, F(color), "Barvy terminálu", NULL, 0, 0, "", "Barva textu a pozadí po startu. Příkaz COLOR ji mění dočasně." },
    { C_NET, T_PICK, F(net_static), "Adresa IP", how, 0, 0, "", "Automaticky přidělí adresu síť. Ručně použije hodnoty níže." },
    { C_NET, T_IP, F(ip), "Adresa počítače", NULL, 0, 0, "", "Pevná adresa, například 10.0.2.15." },
    { C_NET, T_IP, F(mask), "Maska sítě", NULL, 0, 0, "", "Obvykle 255.255.255.0." },
    { C_NET, T_IP, F(gw), "Výchozí brána", NULL, 0, 0, "", "Adresa, přes kterou se jde do internetu. Musí být ve stejné síti jako počítač." },
    { C_NET, T_IP, F(dns), "Server DNS", NULL, 0, 0, "", "Překládá jména na adresy. Ve výchozí síti 10.0.2.3, jinak třeba 1.1.1.1." },
    { C_WEB, T_BOOL, F(web_auto), "Spustit po startu", NULL, 0, 0, "", "Server poběží na pozadí hned po zapnutí. Ručně ho pustí příkaz SERVE." },
    { C_WEB, T_PATH, F(web_path), "Složka nebo soubor", NULL, 0, 0, "", "Co server zveřejní. Složka \\SYSTEM se nikdy neposílá." },
    { C_WEB, T_NUM, F(web_port), "Port", NULL, 1, 65535, "", "Port v KalashOS. Z PC je server na http://localhost:8080, port na PC se nemění." },
    { C_WEB, T_BOOL, F(web_live), "Obnovovat prohlížeč", NULL, 0, 0, "", "Do stránek se přidá skript, který je po uložení změny sám načte znovu." },
    { C_WEB, T_BOOL, F(web_list), "Vypisovat složky", NULL, 0, 0, "", "Když ve složce není INDEX.HTM, ukáže se seznam souborů." },
    { C_WEB, T_PASS, F(web_pass), "Nahrávání z prohlížeče", NULL, 0, 0, "", "S heslem jdou soubory na disk i nahrát: http://adresa/__kalash/nahrat. Heslo jde sítí nešifrovaně, používejte ho jen v síti, které věříte." },
    { C_USERS, T_USER, 0, NULL, NULL, 0, 0, "", "Enter změní heslo, šipka vpravo práva, Delete účet smaže. Účty se ukládají hned, bez F2. Uživatel nesmí měnit nastavení, účty ani \\SYSTEM." },
    { C_USERS, T_ADD, 0, "+ Přidat uživatele", NULL, 0, 0, "", "S prvním účtem se zapne přihlašování při startu a příkaz LOCK." },
    { C_SEC, T_NUM, F(tries), "Pokusů před zablokováním", NULL, 1, 20, "", "Po tolika špatných heslech se přihlášení na čas zablokuje. Restart blokaci nezruší." },
    { C_SEC, T_NUM, F(lock_secs), "Délka zablokování", NULL, 5, 3600, " s", "S každým dalším špatným heslem se zdvojnásobí, nejvýš na hodinu." },
    { C_SEC, T_NUM, F(autolock), "Zamknout po nečinnosti", NULL, 0, 240, " min", "0 = nikdy. Funguje, když existuje aspoň jeden účet." },
    { C_SEC, T_NUM, F(min_pass), "Nejkratší heslo", NULL, 4, 20, " znaků", "Platí pro nově zadávaná hesla." },
    { C_BOOT, T_PICK, F(boot_mode), "Úvodní obrazovka", boots, 0, 0, "", "Při logu ukáže Esc podrobný výpis. Později ho vypíše příkaz DMESG." },
    { C_BOOT, T_PICK, F(keyb), "Klávesnice", keybs, 0, 0, "", "Rozložení po startu. F12 ho přepíná kdykoliv." },
    { C_BOOT, T_BOOL, F(autoexec), "Spouštět AUTOEXEC.BAT", NULL, 0, 0, "", "Dávka s příkazy, které se provedou po každém startu." },
    { C_BOOT, T_URL, F(upd_url), "Adresa aktualizací", NULL, 0, 0, "", "Odkud si příkaz UPDATE stáhne novou verzi. Podpis balíčku se kontroluje, ať je odkudkoliv." },
    { C_EDIT, T_BOOL, F(intel), "Inteligence", NULL, 0, 0, "", "Editor při psaní napovídá slova, značky a vlastnosti, Tab je doplní. Přepíná se i v editoru: F8, Inteligence." },
    { C_EDIT, T_BOOL, F(autorun), "Autorun", NULL, 0, 0, "", "Každé uložení v editoru soubor hned spustí: skript .KS a .BAT v terminálu, stránku přes HTTP server." },
    { C_BOOT, T_RESET, 0, "Obnovit výchozí nastavení", NULL, 0, 0, "", "Vrátí všechny hodnoty na všech stránkách. Účty zůstanou." },
};
#define NITEMS (int)(sizeof items / sizeof *items)

static const struct { int c; const char *name; } colors[] = {
    { 0x07, "Šedá na černé" }, { 0x0F, "Bílá na černé" }, { 0x0A, "Zelená na černé" }, { 0x0E, "Jantarová na černé" },
    { 0x1F, "Bílá na modré" }, { 0x1E, "Žlutá na modré" }, { 0x70, "Černá na šedé" }, { 0xF0, "Černá na bílé" } };
static const u16 sizes[][2] = { { 640, 400 }, { 800, 600 }, { 1024, 768 }, { 1152, 864 }, { 1200, 900 }, { 1280, 720 }, { 1280, 800 }, { 1280, 1024 },
    { 1440, 900 }, { 1600, 900 }, { 1680, 1050 }, { 1920, 1080 }, { 1920, 1200 } };
#define NSIZES (int)(sizeof sizes / sizeof *sizes)

typedef struct { const Item *it; char user[NAMELEN]; } Row;
static Row rows[NITEMS + 16];
static int nrows, cat, sel, focus;                  /* focus 0 = vlevo, 1 = vpravo */

static void build(void)
{
    nrows = 0;
    for (int i = 0; i < NITEMS; i++) {
        if (items[i].cat != cat) continue;
        if (items[i].type != T_USER) { rows[nrows++].it = &items[i]; continue; }
        const char *u;
        for (int k = 0; (u = auth_name(k)); k++) { rows[nrows].it = &items[i]; strlcpy(rows[nrows++].user, u, NAMELEN); }
    }
    if (sel >= nrows) sel = nrows - 1;
}

static bool off_now(const Item *it) { return it->type == T_IP && !ed.net_static; }

static void value(const Row *r, char *b, int size)
{
    const Item *it = r->it;
    const void *f = (const u8 *)&ed + it->off;
    char ip[16];
    b[0] = 0;
    switch (it->type) {
    case T_BOOL: strlcpy(b, *(const int *)f ? "Ano" : "Ne", size); break;
    case T_PICK: strlcpy(b, it->opts[*(const int *)f], size); break;
    case T_NUM:  if (it->off == F(autolock) && !ed.autolock) strlcpy(b, "nikdy", size); else snprintf(b, size, "%d%s", *(const int *)f, it->unit); break;
    case T_IP:   strlcpy(b, net_ipstr(*(const u32 *)f, ip), size); break;
    case T_PATH: snprintf(b, size, "%pP", ed.web_path); break;
    case T_PASS: strlcpy(b, ed.web_pass[0] ? "Povoleno s heslem" : "Vypnuto", size); break;
    case T_URL:  strlcpy(b, ed.upd_url, size); break;
    case T_RES:  snprintf(b, size, "%d x %d", ed.res_w, ed.res_h); break;
    case T_COLOR:
        snprintf(b, size, "%02X", ed.color);
        for (int i = 0; i < 8; i++) if (colors[i].c == ed.color) strlcpy(b, colors[i].name, size);
        break;
    case T_USER: strlcpy(b, strcmp(r->user, auth_user) ? "" : "přihlášen, ", size); strlcpy(b + strlen(b), auth_is_admin(r->user) ? "správce" : "uživatel", size - strlen(b)); break;
    }
}

#define LW 26                                       /* sirka leveho panelu */
static bool dirty(void) { return memcmp(&ed, &disk, sizeof ed) != 0; }

static void draw(void)
{
    int x = LW, pw = SCR_W - LW, ph = SCR_H - 3, vx = x + (pw > 70 ? 36 : 30);
    char b[PATHMAX + 8];
    ui_title("Nastavení systému", dirty() ? " \x07 NEULOŽENO " : NULL);
    v_fill(0, 1, SCR_W, ph, ' ', 0x1B);
    ui_frame(0, 1, LW, ph, 0x1B, "Oblast", focus ? 0x1B : 0x30, true);
    ui_frame(x, 1, pw, ph, 0x1B, cats[cat], focus ? 0x30 : 0x1B, true);
    for (int i = 0; i < NCAT; i++) {
        u8 a = i == cat ? (focus ? 0x1F : 0x30) : 0x1B;
        v_fill(1, 3 + i * 2, LW - 2, 1, ' ', a);
        v_text(4, 3 + i * 2, cats[i], a, BL_NONE);
        if (i == cat && !focus) v_put(2, 3 + i * 2, 0x10, 0x3E, BL_HIDE);
    }
    for (int i = 0; i < nrows; i++) {
        const Item *it = rows[i].it;
        bool on = focus && i == sel, grey = off_now(it);
        u8 a = on ? 0x30 : grey ? 0x18 : 0x1B;
        int y = 3 + i * (nrows * 2 + 9 < ph ? 2 : 1);
        value(&rows[i], b, sizeof b);
        v_fill(x + 1, y, pw - 2, 1, ' ', a);
        if (on) v_put(x + 2, y, 0x10, 0x3E, BL_HIDE);
        v_text(x + 4, y, it->type == T_USER ? rows[i].user : it->label, on || grey ? a : it->type == T_ADD || it->type == T_RESET ? 0x1E : 0x1F, BL_NONE);
        int n = strlen(b), room = SCR_W - 3 - vx;
        v_text(vx, y, n > room ? b + n - room : b, on ? 0x3F : grey ? 0x18 : 0x1A, BL_NONE);
        if (it->type == T_COLOR) v_text(vx + n + 2, y, " Ukázka ", ed.color, BL_NONE);
    }
    int hy = ph - 4, hx = x + 3;                    /* napoveda dole, zalomena po slovech */
    for (int j = 1; j < pw - 1; j++) v_put(x + j, hy, '─', 0x1B, BL_NONE);
    for (const char *p = rows[sel].it->help; *p; ) {
        int l = 0;
        while (p[l] && p[l] != ' ') l++;
        if (hx + l > SCR_W - 3) { hx = x + 3; hy++; }
        for (; l > 0; l--) v_put(hx++, hy + 1, *p++, 0x1E, BL_NONE);
        if (*p) { p++; hx++; }
    }
    v_fill(0, SCR_H - 2, SCR_W, 1, ' ', 0x0F);
    v_text(1, SCR_H - 2, cat == C_USERS ? "Účty se ukládají hned." : "Změny uložíte klávesou F2, projeví se po restartu.", 0x07, BL_NONE);
    ui_footer(!focus ? "\x18\x19 Oblast|Enter Upravit|F2 Uložit|F10 Konec"
              : cat == C_USERS ? "\x18\x19 Pohyb|Enter Heslo|\x1A Práva|Ins Přidat|Del Smazat|Esc Zpět|F2 Uložit|F10 Konec"
              : "\x18\x19 Pohyb|Enter Změnit|\x1B\x1A Další hodnota|Esc Zpět|F2 Uložit|F10 Konec", "NASTAVENÍ", 0x2F);
}

static bool parse_size(const char *s, int *w, int *h)      /* "1200x900" */
{
    *w = parse_int(&s);
    while (*s == ' ' || tolow(*s) == 'x' || *s == '*' || (u8)*s == (u8)'×') s++;
    *h = parse_int(&s);
    return !*s && *w >= 640 && *w <= MAX_W * 8 && *h >= 400 && *h <= MAX_H * 16;
}

static void pick_size(void)
{
    char t[NSIZES][16], b[16];
    const char *p[NSIZES + 1];
    int at = NSIZES, w, h;
    for (int i = 0; i < NSIZES; i++) {
        snprintf(t[i], sizeof t[i], "%d x %d", sizes[i][0], sizes[i][1]);
        p[i] = t[i];
        if (sizes[i][0] == ed.res_w && sizes[i][1] == ed.res_h) at = i;
    }
    p[NSIZES] = "Vlastní...";
    int r = ui_menu("Rozlišení", p, NSIZES + 1, at);
    if (r < 0) return;
    if (r < NSIZES) { ed.res_w = sizes[r][0]; ed.res_h = sizes[r][1]; return; }
    snprintf(b, sizeof b, "%dx%d", ed.res_w, ed.res_h);
    if (!ui_input("Vlastní rozlišení", "Šířka x výška, 640x400 až 1920x1200:", b, sizeof b)) return;
    if (!parse_size(b, &w, &h)) { ui_msg("Rozlišení", "Zadejte třeba 1200x900. Nejmenší je 640x400,\nnejvětší 1920x1200.", true); return; }
    ed.res_w = w & ~7;                              /* znak ma 8 bodu */
    ed.res_h = h;
}

static void step(const Item *it, int d)             /* sipky vlevo a vpravo */
{
    int *f = (int *)((u8 *)&ed + it->off), n = 0, i;
    switch (it->type) {
    case T_BOOL: *f = !*f; break;
    case T_PICK: while (it->opts[n]) n++; *f = (*f + d + n) % n; break;
    case T_NUM:  if (*f + d >= it->min && *f + d <= it->max) *f += d; break;
    case T_COLOR:
        for (i = 0; i < 8 && colors[i].c != ed.color; i++) { }
        ed.color = colors[(i + d + 8) % 8].c;
        break;
    case T_RES:
        for (i = 0; i < NSIZES && (sizes[i][0] != ed.res_w || sizes[i][1] != ed.res_h); i++) { }
        i = i == NSIZES ? 2 : (i + d + NSIZES) % NSIZES;
        ed.res_w = sizes[i][0]; ed.res_h = sizes[i][1];
        break;
    }
}

static void account(const char *err, const char *ok)       /* err: NULL = povedlo se, "" = zruseno */
{
    if (!err) ui_msg("Uživatelé", ok, false);
    else if (*err) ui_msg("Uživatelé", err, true);
    build();
}

static void role(const char *name)
{
    bool on = !auth_is_admin(name);
    account(auth_role(name, on), on ? "Účet je teď správce." : "Účet je teď běžný uživatel.");
}

static void add_user(void)
{
    char name[13] = "";
    if (ui_input("Nový uživatel", "Jméno (písmena bez diakritiky, číslice, _):", name, sizeof name))
        account(auth_add(name), "Účet je vytvořený.");
}

static void edit(const Row *r)
{
    const Item *it = r->it;
    void *f = (u8 *)&ed + it->off;
    char b[PATHMAX], label[60];
    if (off_now(it)) { ui_msg("Síť", "Nejdřív přepněte Adresu IP na Ručně.", false); return; }
    switch (it->type) {
    case T_BOOL: step(it, 1); break;
    case T_PICK: {
        int n = 0;
        while (it->opts[n]) n++;
        n = ui_menu(it->label, (const char **)it->opts, n, *(int *)f);
        if (n >= 0) *(int *)f = n;
        break;
    }
    case T_COLOR: {
        const char *p[8];
        int at = 0;
        for (int i = 0; i < 8; i++) { p[i] = colors[i].name; if (colors[i].c == ed.color) at = i; }
        at = ui_menu(it->label, p, 8, at);
        if (at >= 0) ed.color = colors[at].c;
        break;
    }
    case T_RES: pick_size(); break;
    case T_NUM: {
        const char *p = b;
        snprintf(b, sizeof b, "%d", *(int *)f);
        snprintf(label, sizeof label, "Číslo %d až %d:", it->min, it->max);
        if (!ui_input(it->label, label, b, 8)) break;
        int v = parse_int(&p);
        if (*p || v < it->min || v > it->max) ui_msg(it->label, "Hodnota je mimo povolený rozsah.", true); else *(int *)f = v;
        break;
    }
    case T_IP: {
        u32 ip;
        net_ipstr(*(u32 *)f, b);
        if (!ui_input(it->label, "Čtyři čísla 0 až 255 oddělená tečkou:", b, 16)) break;
        if (!net_parse_ip(b, &ip)) ui_msg(it->label, "To není platná adresa. Správně je třeba 10.0.2.15.", true);
        else if (it->off == F(mask) && !good_mask(ip)) ui_msg(it->label, "To není platná maska. Obvyklá je 255.255.255.0.", true);
        else *(u32 *)f = ip;
        break;
    }
    case T_PATH: {
        char abs[PATHMAX];
        Ent e;
        strlcpy(b, ed.web_path, sizeof b);
        if (!ui_input(it->label, "Cesta ke složce nebo souboru:", b, 100)) break;
        int k = fs_abspath(b, abs);
        if (!k) k = fs_stat(abs, &e);
        if (k) ui_msg(it->label, fs_error(k), true); else strlcpy(ed.web_path, abs, sizeof ed.web_path);
        break;
    }
    case T_PASS: {
        char pw[33] = "";
        if (ed.web_pass[0] && ui_ask(it->label, "Nahrávání je povolené.", "Změnit heslo|Zakázat", false) == 1) { ed.web_pass[0] = 0; break; }
        if (!ui_password(it->label, "Heslo pro nahrávání:", pw, sizeof pw)) break;
        if ((int)strlen(pw) < cfg.min_pass) ui_msg(it->label, "Heslo je moc krátké.", true); else auth_secret(pw, ed.web_pass);
        memset(pw, 0, sizeof pw);
        break;
    }
    case T_URL:
        strlcpy(b, ed.upd_url, sizeof b);
        if (ui_input(it->label, "Adresa souboru KALASHOS.UPD:", b, sizeof b)) strlcpy(ed.upd_url, b, sizeof ed.upd_url);
        break;
    case T_USER: account(auth_passwd(r->user), "Heslo je změněné."); break;
    case T_ADD: add_user(); break;
    case T_RESET:
        if (ui_ask("Výchozí nastavení", "Vrátit všechny hodnoty na výchozí?", "Ano|Ne", true) == 0) settings_defaults(&ed);
        break;
    }
}

static const char *problem(void)                    /* co by po restartu nefungovalo */
{
    if (!ed.net_static) return NULL;
    u32 host = ed.ip & ~ed.mask;
    if (!host || host == ~ed.mask || ed.ip >> 24 == 127 || ed.ip >> 28 >= 14) return "Adresa počítače nejde v této síti použít.";
    if ((ed.gw & ed.mask) != (ed.ip & ed.mask)) return "Výchozí brána není ve stejné síti jako počítač.";
    if (ed.gw == ed.ip) return "Brána a počítač nesmí mít stejnou adresu.";
    if (host_port && ed.dns == ed.gw) return "V QEMU nemůže být DNS na adrese brány.\nZadejte třeba 1.1.1.1.";
    return NULL;
}

static bool store(void)                             /* true = zavrit okno */
{
    const char *p = problem();
    if (p) { ui_msg("Síť", p, true); return false; }
    int r = save(&ed);
    if (r) { ui_msg("Nastavení nelze uložit", fs_error(r), true); return false; }
    disk = ed;
    cfg.intel = ed.intel;
    cfg.autorun = ed.autorun;
    log_event("AUDIT", "změněno nastavení systému");
    r = ui_ask("Nastavení uloženo", "Změny se projeví po restartu.\nRestartovat teď?", "Restartovat|Později", false);
    if (r == 0) { log_event("INFO", "restart systému"); reboot(); }
    return r > 0;
}

void settings_run(void)
{
    static Screen saved;
    static bool active;
    if (active) { ui_msg("Nastavení", "Nastavení už je otevřené.", true); return; }
    active = true;
    ui_full(&saved);
    ui_scroll_clear();
    v_cursor_show(false);
    settings_load(&ed);
    disk = ed;
    cat = sel = focus = 0;
    build();
    session_push('S');
    draw();
    session_next();
    for (;;) {
        draw();
        int k = getkey_mouse();
        if (k == KEY_CLICK || k == KEY_DBLCLICK) {
            int gap = nrows * 2 + 9 < SCR_H - 3 ? 2 : 1, i = (mouse_y - 3) / gap;
            if (mouse_y < 3) continue;
            if (mouse_x < LW) { if (!(mouse_y & 1) || (mouse_y - 3) / 2 >= NCAT) continue; cat = (mouse_y - 3) / 2; focus = sel = 0; build(); continue; }
            if ((mouse_y - 3) % gap || i >= nrows) continue;
            bool again = focus && sel == i;         /* prvni kliknuti vybere, druhe meni */
            focus = 1;
            sel = i;
            if (!again) continue;
            k = KEY_ENTER;
        }
        if (k == KEY_WHEELUP) k = KEY_UP;
        if (k == KEY_WHEELDN) k = KEY_DOWN;
        if (k == KEY_F10 || (k == KEY_ESC && !focus)) {
            if (!dirty()) break;
            int r = ui_ask("Neuložené změny", "Uložit změny nastavení?", "Uložit|Zahodit|Zpět", true);
            if (r == 1 || (r == 0 && store())) break;
            continue;
        }
        if (k == KEY_F2) { if (store()) break; continue; }
        if (k == KEY_TAB) { focus = !focus; continue; }
        if (!focus) {
            if (k == KEY_UP) cat = (cat + NCAT - 1) % NCAT;
            else if (k == KEY_DOWN) cat = (cat + 1) % NCAT;
            else if (k == KEY_ENTER || k == KEY_RIGHT) { focus = 1; continue; }
            else continue;
            sel = 0;
            build();
            continue;
        }
        const Row *r = &rows[sel];
        switch (k) {
        case KEY_ESC: focus = 0; break;
        case KEY_UP: sel = (sel + nrows - 1) % nrows; break;
        case KEY_DOWN: sel = (sel + 1) % nrows; break;
        case KEY_LEFT: case KEY_RIGHT: if (r->it->type == T_USER) role(r->user); else if (!off_now(r->it)) step(r->it, k == KEY_LEFT ? -1 : 1); break;
        case KEY_ENTER: case ' ': edit(r); break;
        case KEY_INS: if (cat == C_USERS) add_user(); break;
        case KEY_DEL: if (r->it->type == T_USER) account(auth_del(r->user), "Účet je smazaný."); break;
        }
    }
    active = false;
    session_pop();
    ui_full_end(&saved);
    kbd_break = false;
}
