/* Uzivatelske ucty, prihlaseni a zamek obrazovky.
 * Hesla: SHA-256(sul + heslo), dale 4096x SHA-256(predchozi + sul).
 * Chrani pristup ke konzoli; data na disku sifrovana nejsou. */
#include "kernel.h"

#define USERS_PATH "\\SYSTEM\\USERS.CFG"
#define MAXU 16
#define ROUNDS 4096

typedef struct { char name[13], salt[17], hash[65]; } User;
static User users[MAXU];
static int  nusers;
char auth_user[13] = "ADMIN";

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

static bool new_password(User *u)
{
    char a[33] = "", b[33] = "";
    DateTime t;
    if (!ui_password("Nové heslo", "Heslo (4 až 32 znaků):", a, sizeof a)) return false;
    if (strlen(a) < 4) { ui_msg("Nové heslo", "Heslo musí mít aspoň 4 znaky.", true); return false; }
    if (!ui_password("Nové heslo", "Heslo znovu pro kontrolu:", b, sizeof b)) return false;
    if (strcmp(a, b)) { ui_msg("Nové heslo", "Hesla se neshodují.", true); return false; }
    rtc_read(&t);
    outb(0x43, 0);                                  /* okamzity stav casovace jako nahoda */
    u32 r = inb(0x40);
    r |= inb(0x40) << 8;
    snprintf(u->salt, sizeof u->salt, "%08x%08x", ticks ^ r << 16, (t.day * 86400 + t.hour * 3600 + t.min * 60 + t.sec) * 7919 + r);
    hash_password(u->salt, a, u->hash);
    return true;
}

bool auth_enabled(void) { users_load(); return nusers > 0; }

void auth_list(void)
{
    users_load();
    if (!nusers) kprintf("Žádné účty - systém se spouští bez přihlášení.\nNový účet: USER ADD jméno\n");
    for (int i = 0; i < nusers; i++)
        kprintf(" %-14s%s\n", users[i].name, strcmp(users[i].name, auth_user) ? "" : "(přihlášen)");
}

void auth_add(const char *name)
{
    int len = strlen(name);
    users_load();
    for (int i = 0; i < len; i++)
        if (!isdig(name[i]) && name[i] != '_' && !(toup(name[i]) >= 'A' && toup(name[i]) <= 'Z')) len = 99;
    if (!len || len > 12) { kerr("Jméno: 1-12 znaků, jen písmena bez diakritiky, číslice a _\n"); return; }
    if (user_find(name)) { kerr("Účet %s už existuje\n", name); return; }
    if (nusers >= MAXU) { kerr("Nejvýše %d účtů\n", MAXU); return; }
    User *u = &users[nusers];
    strlcpy(u->name, name, sizeof u->name);
    strupr(u->name);
    if (!new_password(u)) { kerr("Účet nebyl vytvořen\n"); return; }
    nusers++;
    int r = users_save();
    if (r) { kerr("Chyba: %s\n", fs_error(r)); return; }
    log_event("AUDIT", "vytvořen účet %s", u->name);
    if (nusers == 1) strlcpy(auth_user, u->name, sizeof auth_user);
    kprintf("Účet %s vytvořen. Při startu se bude vyžadovat přihlášení.\n", u->name);
}

void auth_del(const char *name)
{
    users_load();
    User *u = user_find(name);
    if (!u) { kerr("Účet %s neexistuje\n", name); return; }
    if (nusers > 1 && !strcmp(u->name, auth_user)) { kerr("Nelze smazat přihlášeného uživatele\n"); return; }
    if (ui_ask("Smazat účet", nusers == 1 ? "Je to poslední účet, přihlašování se vypne.\nPokračovat?"
                                          : "Opravdu účet smazat?", "Ano|Ne", true) != 0) return;
    memmove(u, u + 1, (users + nusers - (u + 1)) * sizeof *u);
    nusers--;
    int r = users_save();
    if (r) { kerr("Chyba: %s\n", fs_error(r)); return; }
    log_event("AUDIT", "smazán účet %s", name);
    kprintf("Účet smazán\n");
}

void auth_passwd(const char *name)
{
    char old[33] = "";
    users_load();
    User *u = user_find(name);
    if (!u) { kerr("Účet %s neexistuje. Nový: USER ADD jméno\n", name); return; }
    if (!ui_password("Změna hesla", "Současné heslo:", old, sizeof old)) return;
    if (!verify(u->name, old)) {
        log_event("WARN", "změna hesla %s: špatné heslo", u->name);
        kerr("Nesprávné heslo\n");
        return;
    }
    if (!new_password(u)) return;
    int r = users_save();
    if (r) { kerr("Chyba: %s\n", fs_error(r)); return; }
    log_event("AUDIT", "změněno heslo %s", u->name);
    kprintf("Heslo změněno\n");
}

/* prihlasovaci obrazovka; bez uctu hned skonci */
void auth_login(bool lock)
{
    static Screen saved;
    char name[13] = "", pw[33] = "";
    LineEd l[2];
    int f = 0, tries = 0;
    if (!auth_enabled()) return;
    v_save(&saved);
    int x = (SCR_W - 44) / 2, y = (SCR_H - 13) / 2;
    ui_scroll_clear();
    v_fill(0, 1, SCR_W, SCR_H - 2, '░', 0x18);
    ui_title(lock ? "Stanice je uzamčena" : "Přihlášení", lock ? " ZAMČENO " : NULL);
    ui_footer("Enter Přihlásit|Tab Další pole|F12 CZ/US", lock ? "ZAMČENO" : "PŘIHLÁŠENÍ", lock ? 0x4F : 0x2F);
    ui_window(x, y, 44, 13, 0x70, OS_NAME " " OS_EDITION, false);
    v_text(x + 3, y + 2, lock ? "Odemkněte stanici svým účtem." : "Přihlaste se ke svému účtu.", 0x70, BL_NONE);
    v_text(x + 3, y + 4, "Uživatel:", 0x70, BL_NONE);
    v_text(x + 3, y + 6, "Heslo:", 0x70, BL_NONE);
    if (lock) { strlcpy(name, auth_user, sizeof name); f = 1; }
    le_init(&l[0], name, sizeof name);
    le_init(&l[1], pw, sizeof pw);
    l[1].mask = true;
    v_cursor_show(true);
    for (;;) {
        le_draw(&l[!f], x + 14, !f ? y + 6 : y + 4, 26, 0x07);
        le_draw(&l[f], x + 14, f ? y + 6 : y + 4, 26, 0x1F);
        int k = getkey();
        if (k == KEY_TAB || k == KEY_UP || k == KEY_DOWN) { f = !f; continue; }
        if (k == KEY_ENTER && !f) { f = 1; continue; }
        if (k != KEY_ENTER) { le_key(&l[f], k); continue; }

        v_fill(x + 2, y + 9, 40, 1, ' ', 0x70);
        v_text(x + 3, y + 9, "Ověřuji...", 0x78, BL_NONE);
        bool ok = verify(name, pw);
        memset(pw, 0, sizeof pw);
        le_init(&l[1], pw, sizeof pw);
        if (ok) break;
        tries++;
        log_event("WARN", "neúspěšné přihlášení: %s", name);
        v_text(x + 3, y + 9, "Neplatné jméno nebo heslo", 0x74, BL_HIDE);
        u32 s = ticks, wait = tries < 10 ? tries * 50 : 500;    /* zpomalit hadani */
        while (ticks - s < wait) { ui_idle(); cpu_idle(); }
        kbd_flush();
    }
    strlcpy(auth_user, user_find(name)->name, sizeof auth_user);
    v_restore(&saved);
    kbd_break = false;
    log_event("INFO", lock ? "stanice odemčena" : "přihlášení");
}
