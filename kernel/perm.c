/* Prava: kdo smi cist a menit slozky a soubory.
 * Spravce smi vse. Ostatnim plati nejblizsi slozka nad souborem, ktera ma v \SYSTEM\PRAVA.CFG
 * aspon jedno pravidlo; kdo v nem neni, nesmi nic. Bez pravidel smi vsichni vse krome \SYSTEM.
 * Kontroluje se jen tady, vola to fat.c pri kazdem otevreni a zapisu. */
#include "kernel.h"

#define PATH "\\SYSTEM\\PRAVA.CFG"
#define MAXR 64
enum { NONE, READ, WRITE };
typedef struct { char path[PATHMAX], who[64]; u8 acc; } Rule;      /* who: jmeno, @skupina nebo * */
static Rule rules[MAXR];
static int nrules;

Cred cred = { .name = "ADMIN", .admin = true };
const Cred *acting;                                 /* cimi pravy se prave pracuje; NULL = system */

const Cred *sys_on(void) { const Cred *o = acting; acting = NULL; return o; }
void sys_off(const Cred *o) { acting = o; }

static const char *inside(const char *dir, const char *path)      /* zbytek cesty, NULL = lezi jinde */
{
    int n = strlen(dir);
    if (n == 1) return path[1] && path[2] == ':' ? NULL : path;
    return strncmp(dir, path, n) || (path[n] && path[n] != '\\') ? NULL : path + n;
}

bool cred_group(const Cred *c, const char *g)
{
    int n = strlen(g);
    for (const char *p = c->groups; *p;) {
        int l = 0;
        while (p[l] && p[l] != '\n') l++;
        if (l == n) {
            int i = 0;
            while (i < n && toup(p[i]) == toup(g[i])) i++;
            if (i == n) return true;
        }
        p += l + (p[l] == '\n');
    }
    return false;
}

static int access_of(const Cred *c, const char *abs)
{
    int best = -1, acc = NONE;
    bool named = false;
    for (int i = 0; i < nrules; i++) if (inside(rules[i].path, abs) && (int)strlen(rules[i].path) > best) best = strlen(rules[i].path);
    const char *p = abs[1] && abs[2] == ':' ? abs + 3 : abs;        /* vychozi pravidla plati na kazde jednotce */
    if (inside("\\SYSTEM", p)) return NONE;
    if (inside("\\EFI", p)) return READ;
    if (best < (int)strlen(abs) && !strcmp(p, "\\AUTOEXEC.BAT")) return READ;     /* spousti se i spravci */
    if (best < 0) return WRITE;
    for (int i = 0; i < nrules; i++) {
        const Rule *r = &rules[i];
        if ((int)strlen(r->path) != best || !inside(r->path, abs)) continue;
        if (!stricmp(r->who, c->name)) { acc = r->acc; named = true; }      /* jmeno ma prednost pred skupinou */
        else if (!named && (!strcmp(r->who, "*") || (r->who[0] == '@' && cred_group(c, r->who + 1))) && r->acc > acc) acc = r->acc;
    }
    return acc;
}

int perm_check(const char *abs, bool write)
{
    if (!acting || acting->admin) return E_OK;
    return access_of(acting, abs) >= (write ? WRITE : READ) ? E_OK : E_ACCESS;
}

int perm_tree(const char *abs)                      /* presunem slozky by se obeslo pravidlo uvnitr */
{
    if (acting && !acting->admin) for (int i = 0; i < nrules; i++) if (inside(abs, rules[i].path)) return E_ACCESS;
    return E_OK;
}

/* ---- soubor: cesta|kdo|RW ---- */
static const char *const names[] = { "NIC", "R", "RW" };

void perm_load(void)
{
    static char t[MAXR * 100];
    Ent e;
    const Cred *o = sys_on();
    nrules = 0;
    int n = fs_stat(PATH, &e) ? 0 : fs_read(&e, 0, t, sizeof t - 1);
    sys_off(o);
    if (n <= 0) return;
    t[n] = 0;
    for (char *p = t; *p && nrules < MAXR;) {
        char *f[3] = { p, "", "" };
        int k = 0;
        for (; *p && *p != '\n'; p++) {
            if (*p == '\r') *p = 0;
            else if (*p == '|') { *p = 0; if (k < 2) f[++k] = p + 1; }
        }
        if (*p) *p++ = 0;
        if (k < 2 || f[0][0] != '\\') continue;
        Rule *r = &rules[nrules++];
        strlcpy(r->path, f[0], sizeof r->path);
        strlcpy(r->who, f[1], sizeof r->who);
        r->acc = !stricmp(f[2], "RW") ? WRITE : !stricmp(f[2], "R") ? READ : NONE;
    }
}

static int perm_save(void)
{
    static char t[MAXR * 210];
    int n = 0;
    for (int i = 0; i < nrules; i++) n += snprintf(t + n, sizeof t - n, "%s|%s|%s\r\n", rules[i].path, rules[i].who, names[rules[i].acc]);
    return sys_write(PATH, t, n);
}

void perm_list(const char *abs)                     /* NULL = vsechna pravidla */
{
    int shown = 0;
    static const char *const words[] = { "nic", "jen čtení", "čtení i zápis" };
    for (int i = 0; i < nrules; i++) {
        if (abs && !inside(rules[i].path, abs)) continue;
        if (!shown++) kprintf(" Kdo                       Smí             Složka\n");
        kprintf(" %-24s  %-14s  %pP\n", strcmp(rules[i].who, "*") ? rules[i].who : "* (všichni)", words[rules[i].acc], rules[i].path);
    }
    if (!shown) kprintf(abs ? "Pro tuhle cestu žádné pravidlo není.\n" : "Žádná pravidla nejsou: uživatelé smějí všude, jen ne do \\SYSTEM.\n");
    if (abs) kprintf("\n %s: %s\n", cred.name, words[cred.admin ? WRITE : access_of(&cred, abs)]);
    else kprintf("\n Správci smějí vždy vše. Složka s pravidlem pustí jen ty, kdo jsou v něm uvedení.\n");
}

const char *perm_set(const char *abs, const char *who, const char *acc)    /* acc NULL = pravidlo zrusit; who NULL = vsechna */
{
    int a = !acc ? -1 : !stricmp(acc, "RW") ? WRITE : !stricmp(acc, "R") ? READ : !stricmp(acc, "NIC") ? NONE : -2, i, gone = 0;
    if (a == -2) return "Práva jsou: R (čtení), RW (čtení i zápis) nebo NIC";
    if (who && (!who[0] || strlen(who) > 60 || strchr(who, '|') || (who[0] == '*' && who[1]))) return "Neplatné jméno. Skupina se píše se zavináčem: @SKUPINA, všichni jsou *";
    if (inside("\\SYSTEM", abs)) return "Do \\SYSTEM smějí jen správci, změnit to nejde.";
    if (a < 0) {
        for (i = 0; i < nrules; ) {
            if (strcmp(rules[i].path, abs) || (who && stricmp(rules[i].who, who))) { i++; continue; }
            memmove(&rules[i], &rules[i + 1], (nrules - i - 1) * sizeof *rules);
            nrules--;
            gone++;
        }
        if (!gone) return "Takové pravidlo tu není.";
    } else {
        for (i = 0; i < nrules && (strcmp(rules[i].path, abs) || stricmp(rules[i].who, who)); i++) { }
        if (i == MAXR) return "Víc než 64 pravidel uložit nejde.";
        if (i == nrules) nrules++;
        strlcpy(rules[i].path, abs, sizeof rules[i].path);
        strlcpy(rules[i].who, who, sizeof rules[i].who);
        strupr(rules[i].who);
        rules[i].acc = a;
    }
    int r = perm_save();
    if (r) { perm_load(); return fs_error(r); }
    log_event("AUDIT", "práva %pP: %s %s", abs, who ? who : "vše", a < 0 ? "zrušeno" : names[a]);
    return NULL;
}
