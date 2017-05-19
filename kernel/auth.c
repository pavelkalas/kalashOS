/* Uzivatelske ucty, prihlaseni a zamek obrazovky.
 * Hesla: SHA-256(sul + heslo), dale 4096x SHA-256(predchozi + sul).
 * Po nekolika spatnych heslech se prihlaseni zablokuje na cas, ktery se zdvojnasobuje.
 * Stav je v souboru, takze ho restart nevynuluje. Ucet je spravce, nebo bezny uzivatel;
 * co smi uzivatel, urcuje perm.c.
 * Chrani pristup ke konzoli; data na disku sifrovana nejsou. */
#include "kernel.h"
#include "bearssl.h"

#define USERS_PATH "\\SYSTEM\\USERS.CFG"
#define MAXU 16
#define ROUNDS 4096

typedef struct { char name[13], salt[17], hash[65]; bool admin; } User;
static User users[MAXU];
static int  nusers;
static bool raised;                                 /* prikaz povolil spravce */
char auth_notice[100];

static void sha256(const void *p, u32 n, u8 out[32])
{
    br_sha256_context c;
    br_sha256_init(&c);
    br_sha256_update(&c, p, n);
    br_sha256_out(&c, out);
}

static void hash_password(const char *salt, const char *pw, char *hex)
{
    u8 b[16 + PASSLEN], d[32];
    int sl = strlen(salt), pl = strlen(pw);         /* 16 + max 64 */
    memcpy(b, salt, sl);
    memcpy(b + sl, pw, pl);
    sha256(b, sl + pl, d);
    for (int i = 0; i < ROUNDS; i++) {
        memcpy(b, d, 32);
        memcpy(b + 32, salt, sl);
        sha256(b, 32 + sl, d);
    }
    for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", d[i]);
    memset(b, 0, sizeof b);
}

void auth_secret(const char *pw, char *out)          /* heslo, ktere neni ucet (nahravani na web) */
{
    snprintf(out, SECRETLEN, "%08x%08x$", rand32(), rand32());
    char salt[17];
    strlcpy(salt, out, sizeof salt);
    hash_password(salt, pw, out + 17);
}

bool auth_secret_ok(const char *pw, const char *secret)
{
    char salt[17], hex[65];
    if (strlen(secret) != SECRETLEN - 1 || strlen(pw) >= PASSLEN) return false;
    strlcpy(salt, secret, sizeof salt);
    hash_password(salt, pw, hex);
    return !strcmp(hex, secret + 17);
}

/* ---- soubor uctu: JMENO:sul:hash:S (spravce) nebo :U; starsi zaznamy bez prav jsou spravci ---- */
static void users_load(void)
{
    static char t[2048];
    Ent e;
    nusers = 0;
    const Cred *o = sys_on();
    int n = fs_stat(USERS_PATH, &e) ? -1 : fs_read(&e, 0, t, sizeof t - 1);
    sys_off(o);
    if (n < 0) return;
    t[n] = 0;
    for (char *p = t; *p && nusers < MAXU;) {
        char role[2] = "", *f[4] = { users[nusers].name, users[nusers].salt, users[nusers].hash, role };
        static const int max[4] = { 12, 16, 64, 1 };
        int k = 0, len = 0;
        for (; *p && *p != '\n'; p++) {
            if (*p == '\r') continue;
            if (*p == ':' && k < 3) { f[k++][len] = 0; len = 0; }
            else if (len < max[k]) f[k][len++] = *p;
        }
        f[k][len] = 0;
        if (*p) p++;
        users[nusers].admin = role[0] != 'U';
        if (k >= 2 && strlen(f[2]) == 64 && f[0][0]) nusers++;
    }
}

static int users_save(void)
{
    static char t[2048];
    int n = 0;
    if (!nusers) { const Cred *o = sys_on(); n = fs_delete(USERS_PATH); sys_off(o); return n; }
    for (int i = 0; i < nusers; i++)
        n += snprintf(t + n, sizeof t - n, "%s:%s:%s:%c\r\n", users[i].name, users[i].salt, users[i].hash, users[i].admin ? 'S' : 'U');
    return sys_write(USERS_PATH, t, n);
}

static User *user_find(const char *name)
{
    for (int i = 0; i < nusers; i++) if (!stricmp(users[i].name, name)) return &users[i];
    return NULL;
}

static bool verify(const char *name, const char *pw)
{
    char hex[65];
    User *u = user_find(name);
    hash_password(u ? u->salt : "0000000000000000", pw, hex);   /* stejne trva i neznamy ucet */
    return u && !strcmp(hex, u->hash);
}

static const char *new_password(User *u)
{
    static char e[60];
    char a[33] = "", b[33] = "", label[48];
    snprintf(label, sizeof label, "Nové heslo pro %s (%d až 32 znaků):", u->name, cfg.min_pass);
    if (!ui_password("Nové heslo", label, a, sizeof a)) return "";
    if ((int)strlen(a) < cfg.min_pass) { snprintf(e, sizeof e, "Heslo musí mít aspoň %d znaků.", cfg.min_pass); return e; }
    if (!ui_password("Nové heslo", "Heslo znovu pro kontrolu:", b, sizeof b)) return "";
    if (strcmp(a, b)) return "Hesla se neshodují.";
    snprintf(u->salt, sizeof u->salt, "%08x%08x", rand32(), rand32());
    hash_password(u->salt, a, u->hash);
    memset(a, 0, sizeof a);
    memset(b, 0, sizeof b);
    return NULL;
}

/* ---- ochrana proti zkouseni hesel ---- */
#define LOCK_PATH "\\SYSTEM\\LOCKOUT.CFG"
static int fails;                                   /* spatnych hesel v rade */
static u32 until;                                   /* do kdy je zablokovano (sekundy) */

static u32 now_secs(void)
{
    DateTime t;
    rtc_read(&t);
    int y = t.year, m = t.mon;
    if (m < 3) { y--; m += 12; }
    u32 days = 365 * (y - 2000) + (y - 2000) / 4 + (153 * (m - 3) + 2) / 5 + t.day;
    return days * 86400 + t.hour * 3600 + t.min * 60 + t.sec;
}

static u32 lock_time(void)                          /* delka blokace podle poctu pokusu */
{
    if (fails < cfg.tries) return 0;
    u32 s = cfg.lock_secs;
    for (int i = cfg.tries; i < fails && s < 3600; i++) s *= 2;
    return s < 3600 ? s : 3600;
}

static void lock_save(void)
{
    char b[40];
    if (!fails) { const Cred *o = sys_on(); fs_delete(LOCK_PATH); sys_off(o); return; }
    sys_write(LOCK_PATH, b, snprintf(b, sizeof b, "%d %u\r\n", fails, until));
}

static void lock_load(void)
{
    char b[40];
    Ent e;
    fails = until = 0;
    const Cred *o = sys_on();
    int n = fs_stat(LOCK_PATH, &e) ? -1 : fs_read(&e, 0, b, sizeof b - 1);
    sys_off(o);
    if (n < 0) return;
    b[n] = 0;
    const char *p = b;
    int f = parse_int(&p);
    if (f < 0) return;
    fails = f;
    if (*p == ' ') p++;
    for (; isdig(*p); p++) until = until * 10 + (*p - '0');      /* parse_int() bere jen mala cisla */
    u32 most = now_secs() + lock_time();
    if (until > most) { until = most; lock_save(); }            /* nekdo posunul hodiny */
}

/* overi heslo a spocita neuspechy; 0 = dobre (a v who je, kdo to je), -1 = spatne,
 * -2 = domena ho odmitla nebo neni dostupna (duvod v net_error), > 0 = jeste tolik sekund blokovano */
static Cred who;
static int try_password(const char *name, const char *pw)
{
    lock_load();
    u32 now = now_secs();
    if (until > now) return until - now;
    char other[PASSLEN];                            /* heslo zalozene pri prepnute klavesnici CZ/US */
    strlcpy(other, pw, sizeof other);
    for (char *p = other; *p; p++) *p = kbd_other(*p);
    User *u = user_find(name);
    bool ok = false;
    if (u || !domain_name()) {                      /* mistni ucet ma prednost */
        ok = verify(name, pw);
        ok |= verify(name, other);
        memset(&who, 0, sizeof who);
        if (ok) { strlcpy(who.name, u->name, sizeof who.name); who.admin = u->admin; }
    }
    memset(other, 0, sizeof other);
    if (!u && domain_name()) {                      /* druhe rozlozeni ne, domena by pocitala dva spatne pokusy */
        int r = domain_login(name, pw, &who);
        if (r == -2) return r;
        ok = !r;
    }
    if (ok) {
        if (fails) snprintf(auth_notice, sizeof auth_notice, "Od posledního přihlášení: %d× špatné heslo. Podrobnosti ukáže LOG.", fails);
        fails = until = 0;
        lock_save();
        return 0;
    }
    fails++;
    u32 t = lock_time();
    until = t ? now + t : 0;
    lock_save();
    log_event("WARN", "neúspěšné přihlášení: %s (%d. v řadě)", name, fails);
    if (t) log_event("WARN", "přihlášení zablokováno na %u s", t);
    return -1;
}

/* pred zasahem do uctu musi prihlaseny uzivatel zadat svoje heslo */
static const char *confirm_self(void)
{
    static char e[60];
    char pw[PASSLEN] = "", label[80];
    if (!nusers || raised) return NULL;
    snprintf(label, sizeof label, "Vaše současné heslo (%s):", auth_user);
    if (!ui_password("Ověření", label, pw, sizeof pw)) return "";
    int r = try_password(auth_user, pw);
    memset(pw, 0, sizeof pw);
    auth_notice[0] = 0;
    if (r > 0) { snprintf(e, sizeof e, "Příliš mnoho pokusů. Zkuste to za %d s.", r); return e; }
    if (r == -2) return net_error;
    return r ? "Nesprávné heslo." : NULL;
}

const char *auth_name(int i)
{
    if (!i) users_load();
    return i < nusers ? users[i].name : NULL;
}

bool auth_enabled(void) { users_load(); return nusers > 0; }

void auth_list(void)
{
    users_load();
    if (!nusers) kprintf("Žádné účty - systém se spouští bez přihlášení.\nNový účet: USER ADD jméno\n");
    for (int i = 0; i < nusers; i++)
        kprintf(" %-14s%-10s%s\n", users[i].name, users[i].admin ? "správce" : "uživatel", strcmp(users[i].name, auth_user) ? "" : "(přihlášen)");
    if (nusers && domain_name()) kprintf("\nA k tomu účty z domény %s (podrobnosti: DOMAIN).\n", domain_name());
}

const char *auth_add(const char *name)
{
    int len = strlen(name);
    const char *e;
    users_load();
    for (int i = 0; i < len; i++)
        if (!isdig(name[i]) && name[i] != '_' && !(toup(name[i]) >= 'A' && toup(name[i]) <= 'Z')) len = 99;
    if (!len || len > 12) return "Jméno: 1-12 znaků, jen písmena bez diakritiky, číslice a _";
    if (user_find(name)) return "Tento účet už existuje.";
    if (nusers >= MAXU) return "Víc než 16 účtů založit nejde.";
    if ((e = confirm_self())) return e;
    User *u = &users[nusers];
    u->admin = true;                                /* prvni ucet musi byt spravce */
    if (nusers) {
        int k = ui_ask("Práva účtu", "Správce smí všechno. Uživatel nesmí měnit nastavení a účty,\ninstalovat, aktualizovat a sahat do \\SYSTEM.", "Uživatel|Správce", false);
        if (k < 0) return "";
        u->admin = k == 1;
    }
    strlcpy(u->name, name, sizeof u->name);
    strupr(u->name);
    if ((e = new_password(u))) return e;
    nusers++;
    int r = users_save();
    if (r) return fs_error(r);
    log_event("AUDIT", "vytvořen účet %s", u->name);
    if (nusers == 1) { strlcpy(auth_user, u->name, sizeof auth_user); cred.admin = true; acting = &cred; }
    return NULL;
}

static int admins(void) { int n = 0; for (int i = 0; i < nusers; i++) n += users[i].admin; return n; }

bool auth_is_admin(const char *name) { User *u = user_find(name); return u && u->admin; }

const char *auth_role(const char *name, bool admin)
{
    const char *e;
    users_load();
    User *u = user_find(name);
    if (!u) return "Takový účet neexistuje.";
    if (u->admin == admin) return "Tahle práva účet už má.";
    if (!admin && admins() == 1) return "Je to jediný správce, nejdřív udělejte správcem někoho jiného.";
    if ((e = confirm_self())) return e;
    u->admin = admin;
    int r = users_save();
    if (r) return fs_error(r);
    log_event("AUDIT", "účet %s je %s", u->name, admin ? "správce" : "uživatel");
    return NULL;
}

const char *auth_del(const char *name)
{
    char gone[13];
    const char *e;
    users_load();
    User *u = user_find(name);
    if (!u) return "Takový účet neexistuje.";
    if (nusers > 1 && !strcmp(u->name, auth_user)) return "Přihlášeného uživatele smazat nejde.";
    if (nusers == 1 && domain_name()) return "Počítač je v doméně, poslední místní účet musí zůstat.";
    if (nusers > 1 && u->admin && admins() == 1) return "Je to jediný správce, smazat ho nejde.";
    strlcpy(gone, u->name, sizeof gone);
    if (ui_ask("Smazat účet", nusers == 1 ? "Je to poslední účet, přihlašování se vypne.\nPokračovat?"
                                          : "Opravdu účet smazat?", "Ano|Ne", true) != 0) return "";
    if ((e = confirm_self())) return e;
    memmove(u, u + 1, (users + nusers - (u + 1)) * sizeof *u);
    nusers--;
    int r = users_save();
    if (r) return fs_error(r);
    { const Cred *o = sys_on(); session_forget(gone); sys_off(o); }
    log_event("AUDIT", "smazán účet %s", gone);
    return NULL;
}

const char *auth_passwd(const char *name)
{
    const char *e;
    users_load();
    if (cred.domain && !strcmp(name, auth_user)) return "Heslo k doménovému účtu změníte na počítači s Windows nebo u správce domény.";
    User *u = user_find(name);
    if (!u) return "Takový účet neexistuje. Nový založí USER ADD jméno.";
    if ((e = confirm_self())) return e;
    User n = *u;
    if ((e = new_password(&n))) return e;
    *u = n;
    int r = users_save();
    if (r) return fs_error(r);
    log_event("AUDIT", "změněno heslo %s", u->name);
    return NULL;
}

/* ---- ucet spravce pri instalaci: jmeno je dane, clovek zada jen heslo ---- */
static User admin;
bool auth_admin_ask(void)                           /* false = Esc */
{
    char pw[2][33] = { "", "" }, b[60];
    LineEd l[2];
    int f = 0, k, x = (SCR_W - 60) / 2, y = (SCR_H - 13) / 2;
    ui_push();
    ui_window(x, y, 60, 13, 0x70, "Účet správce", false);
    v_text(x + 3, y + 2, "Tímto účtem se budete do nového systému přihlašovat.", 0x70, BL_NONE);
    v_text(x + 3, y + 4, "Uživatel", 0x70, BL_NONE);
    v_text(x + 3, y + 6, "Heslo", 0x70, BL_NONE);
    v_text(x + 3, y + 8, "Heslo znovu", 0x70, BL_NONE);
    v_fill(x + 17, y + 4, 40, 1, ' ', 0x78);
    v_text(x + 17, y + 4, "admin", 0x78, BL_NONE);
    v_text(x + 3, y + 11, "Enter = potvrdit   Tab = další pole   Esc = zrušit", 0x78, BL_NONE);
    for (int i = 0; i < 2; i++) { le_init(&l[i], pw[i], sizeof pw[i]); l[i].mask = true; }
    for (;;) {
        le_draw(&l[!f], x + 17, y + 6 + !f * 2, 40, 0x07);
        le_draw(&l[f], x + 17, y + 6 + f * 2, 40, 0x1F);
        v_cursor_show(true);
        k = getkey();
        if (k == KEY_ESC) break;
        if (k == KEY_TAB || k == KEY_UP || k == KEY_DOWN) { f = !f; continue; }
        if (k != KEY_ENTER) { le_key(&l[f], k); continue; }
        b[0] = 0;
        if ((int)strlen(pw[0]) < cfg.min_pass) { snprintf(b, sizeof b, "Heslo musí mít aspoň %d znaků.", cfg.min_pass); f = 0; }
        else if (!f) f = 1;
        else if (strcmp(pw[0], pw[1])) { strlcpy(b, "Hesla se neshodují.", sizeof b); pw[1][0] = 0; le_init(&l[1], pw[1], sizeof pw[1]); l[1].mask = true; }
        else break;
        v_fill(x + 2, y + 9, 56, 1, ' ', 0x70);
        v_text(x + 3, y + 9, b, 0x74, BL_NONE);
    }
    ui_pop();
    if (k == KEY_ENTER) {
        strlcpy(admin.name, "ADMIN", sizeof admin.name);
        admin.admin = true;
        snprintf(admin.salt, sizeof admin.salt, "%08x%08x", rand32(), rand32());
        hash_password(admin.salt, pw[0], admin.hash);
    }
    memset(pw, 0, sizeof pw);
    return k == KEY_ENTER;
}

int auth_admin_store(void)                          /* zapise ho na C:, ostatni ucty necha */
{
    users_load();
    User *u = user_find(admin.name);
    if (!u) u = &users[nusers < MAXU ? nusers++ : MAXU - 1];
    *u = admin;
    fs_delete(LOCK_PATH);
    return users_save();
}

/* ---- povoleni od spravce pro jeden prikaz ---- */
bool auth_admin(const char *what)
{
    char name[64] = "", pw[PASSLEN] = "", b[80];
    if (cred.admin || raised || !auth_enabled()) return true;
    snprintf(b, sizeof b, "%s smí jen správce. Jeho jméno:", what);
    if (!ui_input("Povolení správce", b, name, sizeof name)) return false;
    if (!ui_password("Povolení správce", "Heslo správce:", pw, sizeof pw)) return false;
    int r = try_password(name, pw);
    memset(pw, 0, sizeof pw);
    auth_notice[0] = 0;
    if (r == -2) { ui_msg("Povolení správce", net_error, true); return false; }
    if (r > 0) { snprintf(b, sizeof b, "Příliš mnoho pokusů. Zkuste to za %d s.", r); ui_msg("Povolení správce", b, true); return false; }
    if (r || !who.admin) { ui_msg("Povolení správce", r ? "Nesprávné jméno nebo heslo." : "Tento účet není správce.", true); return false; }
    log_event("AUDIT", "správce %s povolil: %s", who.name, what);
    acting = NULL;
    return raised = true;
}

void auth_drop(void) { if (raised) { raised = false; acting = &cred; } }

/* prihlasovaci obrazovka; bez uctu hned skonci */
void auth_login(bool lock)
{
    static Screen saved;
    char name[64] = "", pw[PASSLEN] = "", title[160], flag[24], b[60];
    LineEd l[2];
    int f = 0;
    void (*hook)(bool) = key_wait_hook;
    if (!auth_enabled()) { acting = &cred; return; }
    int bar = ui_bar;
    session_hold(true);
    ui_bar = 0;
    key_wait_hook = NULL;
    v_save(&saved);
    ui_header_get(title, flag);
    int x = (SCR_W - 48) / 2, y = (SCR_H - 13) / 2;
    ui_scroll_clear();
    v_fill(0, 1, SCR_W, SCR_H - 2, ' ', 0x07);
    ui_title(lock ? "Stanice je uzamčena" : "Přihlášení", lock ? " ZAMČENO " : NULL);
    ui_footer("Enter Přihlásit|Tab Další pole|F9 Restart|F10 Vypnout|F12 CZ/US", lock ? "ZAMČENO" : "PŘIHLÁŠENÍ", lock ? 0x4F : 0x2F);
    ui_window(x, y, 48, 13, 0x1F, OS_NAME, false);
    v_text(x + 4, y + 2, lock ? "Odemkněte stanici svým účtem." : "Přihlaste se ke svému účtu.", 0x1B, BL_NONE);
    if (domain_name()) { snprintf(b, sizeof b, "Doména %.35s", domain_name()); v_text(x + 4, y + 3, b, 0x17, BL_NONE); }
    v_text(x + 4, y + 5, "Uživatel", 0x1F, BL_NONE);
    v_text(x + 4, y + 7, "Heslo", 0x1F, BL_NONE);
    if (lock) { strlcpy(name, auth_user, sizeof name); f = 1; }
    le_init(&l[0], name, sizeof name);
    le_init(&l[1], pw, sizeof pw);
    l[1].mask = true;
    lock_load();
    for (;;) {
        u32 now = now_secs(), shown = 0;
        while (until > (now = now_secs())) {        /* zablokovano: jen odpocet */
            u32 left = until - now;
            if (left != shown) {
                shown = left;
                v_cursor_show(false);
                snprintf(b, sizeof b, "Příliš mnoho pokusů, zkuste to za %u:%02u ", left / 60, left % 60);
                v_fill(x + 2, y + 10, 44, 1, ' ', 0x1F);
                v_text(x + 4, y + 10, b, 0x1C, BL_NONE);
            }
            while (kbd_hit()) {
                int k = getkey();
                if (k == KEY_F9) reboot();
                if (k == KEY_F10) poweroff();
            }
            ui_idle();
            cpu_idle();
        }
        if (shown) v_fill(x + 2, y + 10, 44, 1, ' ', 0x1F);
        le_draw(&l[!f], x + 15, !f ? y + 7 : y + 5, 28, 0x07);
        le_draw(&l[f], x + 15, f ? y + 7 : y + 5, 28, 0x30);
        v_cursor_show(true);
        int k = getkey();
        if (k == KEY_F9) reboot();
        if (k == KEY_F10) { log_event("INFO", "vypnutí systému"); poweroff(); }
        if (k == KEY_TAB || k == KEY_UP || k == KEY_DOWN) { f = !f; continue; }
        if (k == KEY_ENTER && !f) { f = 1; continue; }
        if (k != KEY_ENTER) { le_key(&l[f], k); continue; }

        v_fill(x + 2, y + 10, 44, 1, ' ', 0x1F);
        v_text(x + 4, y + 10, "Ověřuji...", 0x17, BL_NONE);
        int r = try_password(name, pw);
        memset(pw, 0, sizeof pw);
        le_init(&l[1], pw, sizeof pw);
        l[1].mask = true;
        if (!r) break;
        if (r > 0) continue;
        if (r == -2) {
            v_fill(x + 2, y + 10, 44, 1, ' ', 0x1F);
            ui_msg("Přihlášení", net_error, true);
            continue;
        }
        v_fill(x + 2, y + 10, 44, 1, ' ', 0x1F);
        int left = cfg.tries - fails;
        snprintf(b, sizeof b, left > 0 && left < 3 ? "Neplatné jméno nebo heslo, zbývá pokusů: %d" : "Neplatné jméno nebo heslo", left);
        v_text(x + 4, y + 10, b, 0x1C, BL_NONE);
        u32 s = ticks;                              /* kratka pauza i pred zablokovanim */
        while (ticks - s < 100) { ui_idle(); cpu_idle(); }
        kbd_flush();
    }
    cred = who;
    raised = false;
    acting = &cred;
    if (title[0]) ui_title(title, flag);
    ui_bar = bar;
    v_restore(&saved);
    session_hold(false);
    key_wait_hook = hook;
    kbd_break = false;
    log_event("INFO", lock ? "stanice odemčena" : "přihlášení");
}
