/* Uzivatelske ucty, prihlaseni a zamek obrazovky.
 * Hesla: SHA-256(sul + heslo), dale 4096x SHA-256(predchozi + sul).
 * Po nekolika spatnych heslech se prihlaseni zablokuje na cas, ktery se zdvojnasobuje.
 * Stav je v souboru, takze ho restart nevynuluje. Vsechny ucty maji stejna prava.
 * Chrani pristup ke konzoli; data na disku sifrovana nejsou. */
#include "kernel.h"

#define USERS_PATH "\\SYSTEM\\USERS.CFG"
#define MAXU 16
#define ROUNDS 4096

typedef struct { char name[13], salt[17], hash[65]; } User;
static User users[MAXU];
static int  nusers;
char auth_user[13] = "ADMIN";
char auth_notice[100];

/* ---- SHA-256 (zpravy do 119 bajtu staci) ---- */
static u32 ror(u32 x, int n) { return x >> n | x << (32 - n); }

static void sha256(const u8 *msg, u32 len, u8 out[32])
{
    static const u32 K[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
    u32 h[8] = { 0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19 };
    u8 b[128];
    u32 total = len < 56 ? 64 : 128;
    memset(b, 0, sizeof b);
    memcpy(b, msg, len);
    b[len] = 0x80;
    b[total - 2] = len * 8 >> 8;
    b[total - 1] = len * 8;
    for (u32 o = 0; o < total; o += 64) {
        u32 w[64], v[8];
        for (int i = 0; i < 16; i++)
            w[i] = (u32)b[o + i * 4] << 24 | b[o + i * 4 + 1] << 16 | b[o + i * 4 + 2] << 8 | b[o + i * 4 + 3];
        for (int i = 16; i < 64; i++)
            w[i] = w[i - 16] + w[i - 7] + (ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ w[i - 15] >> 3)
                 + (ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ w[i - 2] >> 10);
        memcpy(v, h, sizeof v);
        for (int i = 0; i < 64; i++) {
            u32 t1 = v[7] + (ror(v[4], 6) ^ ror(v[4], 11) ^ ror(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i];
            u32 t2 = (ror(v[0], 2) ^ ror(v[0], 13) ^ ror(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
            memmove(v + 1, v, 28);
            v[4] += t1;
            v[0] = t1 + t2;
        }
        for (int i = 0; i < 8; i++) h[i] += v[i];
    }
    for (int i = 0; i < 32; i++) out[i] = h[i / 4] >> (24 - i % 4 * 8);
}

static void hash_password(const char *salt, const char *pw, char *hex)
{
    u8 b[64], d[32];
    int sl = strlen(salt), pl = strlen(pw);         /* 16 + max 32 */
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

/* ---- soubor uctu: JMENO:sul:hash ---- */
static void users_load(void)
{
    static char t[2048];
    Ent e;
    nusers = 0;
    if (fs_stat(USERS_PATH, &e) || (e.attr & A_DIR)) return;
    int n = fs_read(&e, 0, t, sizeof t - 1);
    if (n < 0) return;
    t[n] = 0;
    for (char *p = t; *p && nusers < MAXU;) {
        char *f[3] = { users[nusers].name, users[nusers].salt, users[nusers].hash };
        static const int max[3] = { 12, 16, 64 };
        int k = 0, len = 0;
        for (; *p && *p != '\n'; p++) {
            if (*p == '\r') continue;
            if (*p == ':' && k < 2) { f[k++][len] = 0; len = 0; }
            else if (len < max[k]) f[k][len++] = *p;
        }
        f[k][len] = 0;
        if (*p) p++;
        if (k == 2 && len == 64 && f[0][0]) nusers++;
    }
}

static int users_save(void)
{
    static char t[2048];
    int n = 0;
    if (!nusers) return fs_delete(USERS_PATH);
    for (int i = 0; i < nusers; i++)
        n += snprintf(t + n, sizeof t - n, "%s:%s:%s\r\n", users[i].name, users[i].salt, users[i].hash);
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
    if (!fails) { fs_delete(LOCK_PATH); return; }
    sys_write(LOCK_PATH, b, snprintf(b, sizeof b, "%d %u\r\n", fails, until));
}

static void lock_load(void)
{
    char b[40];
    Ent e;
    fails = until = 0;
    if (fs_stat(LOCK_PATH, &e)) return;
    int n = fs_read(&e, 0, b, sizeof b - 1);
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

/* overi heslo a spocita neuspechy; -1 = spatne, 0 = dobre, > 0 = jeste tolik sekund blokovano */
static int try_password(const char *name, const char *pw)
{
    lock_load();
    u32 now = now_secs();
    if (until > now) return until - now;
    char other[33];                                 /* heslo zalozene pri prepnute klavesnici CZ/US */
    strlcpy(other, pw, sizeof other);
    for (char *p = other; *p; p++) *p = kbd_other(*p);
    bool ok = verify(name, pw);
    ok |= verify(name, other);
    memset(other, 0, sizeof other);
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
    char pw[33] = "", label[48];
    if (!nusers) return NULL;
    snprintf(label, sizeof label, "Vaše současné heslo (%s):", auth_user);
    if (!ui_password("Ověření", label, pw, sizeof pw)) return "";
    int r = try_password(auth_user, pw);
    memset(pw, 0, sizeof pw);
    auth_notice[0] = 0;
    if (r > 0) { snprintf(e, sizeof e, "Příliš mnoho pokusů. Zkuste to za %d s.", r); return e; }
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
        kprintf(" %-14s%s\n", users[i].name, strcmp(users[i].name, auth_user) ? "" : "(přihlášen)");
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
    strlcpy(u->name, name, sizeof u->name);
    strupr(u->name);
    if ((e = new_password(u))) return e;
    nusers++;
    int r = users_save();
    if (r) return fs_error(r);
    log_event("AUDIT", "vytvořen účet %s", u->name);
    if (nusers == 1) strlcpy(auth_user, u->name, sizeof auth_user);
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
    strlcpy(gone, u->name, sizeof gone);
    if (ui_ask("Smazat účet", nusers == 1 ? "Je to poslední účet, přihlašování se vypne.\nPokračovat?"
                                          : "Opravdu účet smazat?", "Ano|Ne", true) != 0) return "";
    if ((e = confirm_self())) return e;
    memmove(u, u + 1, (users + nusers - (u + 1)) * sizeof *u);
    nusers--;
    int r = users_save();
    if (r) return fs_error(r);
    session_forget(gone);
    log_event("AUDIT", "smazán účet %s", gone);
    return NULL;
}

const char *auth_passwd(const char *name)
{
    const char *e;
    users_load();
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

/* prihlasovaci obrazovka; bez uctu hned skonci */
void auth_login(bool lock)
{
    static Screen saved;
    char name[13] = "", pw[33] = "", title[160], flag[24], b[60];
    LineEd l[2];
    int f = 0;
    void (*hook)(bool) = key_wait_hook;
    if (!auth_enabled()) return;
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
        v_fill(x + 2, y + 10, 44, 1, ' ', 0x1F);
        int left = cfg.tries - fails;
        snprintf(b, sizeof b, left > 0 && left < 3 ? "Neplatné jméno nebo heslo, zbývá pokusů: %d" : "Neplatné jméno nebo heslo", left);
        v_text(x + 4, y + 10, b, 0x1C, BL_NONE);
        u32 s = ticks;                              /* kratka pauza i pred zablokovanim */
        while (ticks - s < 100) { ui_idle(); cpu_idle(); }
        kbd_flush();
    }
    strlcpy(auth_user, user_find(name)->name, sizeof auth_user);
    if (title[0]) ui_title(title, flag);
    ui_bar = bar;
    v_restore(&saved);
    session_hold(false);
    key_wait_hook = hook;
    kbd_break = false;
    log_event("INFO", lock ? "stanice odemčena" : "přihlášení");
}
