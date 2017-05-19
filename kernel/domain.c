/* Active Directory: pripojeni pocitace do domeny, prihlaseni domenovym uctem a jeho skupiny.
 *
 * Heslo se nikam neposila, overuje ho Kerberos. Ze odpovida pravy radic, se pozna podle listku pro tenhle
 * pocitac: je sifrovany heslem jeho uctu, ktere zna jen domena. V listku jsou i skupiny uzivatele (PAC).
 * Jmena skupin a pripojeni do domeny jdou pres LDAP, vzdy podepsany a sifrovany.
 * Kdyz radic neni na siti, pusti se ten, kdo se tu uz prihlasil (otisk hesla v DOMAIN.USR). */
#include "krb.h"

#define CFG_PATH "\\SYSTEM\\DOMAIN.CFG"
#define USR_PATH "\\SYSTEM\\DOMAIN.USR"
#define OWN  1000                       /* chyba s popisem v net_error, ktera neni vypadek site */
#define MAXG 256

typedef struct { u8 b[28]; } Sid;       /* S-1-5-21-a-b-c-rid */
static struct { char name[80], netbios[16], dc[80], machine[16], pass[41], admins[64], sid[57]; } dom;
static char dc_host[80];
static u32  dc;
static Ticket t_user, t_host, t_own;
static Sid  sids[MAXG];
static int  nsid;

static int oops(int code, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(net_error, sizeof net_error, fmt, ap);
    va_end(ap);
    return code;
}

static bool same(const char *a, int n, const char *b)
{
    if (n != (int)strlen(b)) return false;
    while (n && toup(*a) == toup(*b)) n--, a++, b++;
    return !n;
}

/* ---- nastaveni: klic=hodnota ---- */
static const struct { const char *key; char *v; int size; } keys[] = {
    { "domena", dom.name, sizeof dom.name }, { "zkratka", dom.netbios, sizeof dom.netbios }, { "radic", dom.dc, sizeof dom.dc },
    { "pocitac", dom.machine, sizeof dom.machine }, { "heslo", dom.pass, sizeof dom.pass },
    { "spravci", dom.admins, sizeof dom.admins }, { "sid", dom.sid, sizeof dom.sid },
};
#define NKEYS (int)(sizeof keys / sizeof *keys)

static int load(const char *path, char *t, int size)
{
    Ent e;
    const Cred *o = sys_on();
    int n = fs_stat(path, &e) ? 0 : fs_read(&e, 0, t, size - 1);
    sys_off(o);
    if (n < 0) n = 0;
    t[n] = 0;
    return n;
}

const char *domain_name(void)
{
    static char t[1024];
    memset(&dom, 0, sizeof dom);
    load(CFG_PATH, t, sizeof t);
    for (char *p = t; *p;) {
        char *line = p, *eq;
        while (*p && *p != '\r' && *p != '\n') p++;
        while (*p == '\r' || *p == '\n') *p++ = 0;
        if (!(eq = strchr(line, '='))) continue;
        *eq = 0;
        for (int i = 0; i < NKEYS; i++) if (!strcmp(line, keys[i].key)) strlcpy(keys[i].v, eq + 1, keys[i].size);
    }
    return dom.name[0] && dom.machine[0] && dom.pass[0] ? dom.name : NULL;
}

static int save(void)
{
    char t[600];
    int n = 0;
    for (int i = 0; i < NKEYS; i++) n += snprintf(t + n, sizeof t - n, "%s=%s\r\n", keys[i].key, keys[i].v);
    n = sys_write(CFG_PATH, t, n);
    memset(t, 0, sizeof t);
    return n;
}

static const char *realm(void) { static char r[80]; strlcpy(r, dom.name, sizeof r); strupr(r); return r; }

/* ---- radic domeny ---- */
static int dc_find(void)
{
    char hosts[4][80], srv[120];
    int n = 1, r = E_NET;
    bool quick = net_quick;
    if (dom.dc[0]) strlcpy(hosts[0], dom.dc, 80);
    else {
        snprintf(srv, sizeof srv, "_ldap._tcp.dc._msdcs.%s", dom.name);
        if ((r = net_up(false))) return r;
        net_quick = true;
        n = net_srv(srv, hosts, 4);
        net_quick = quick;
        if (n < 0) return kbd_break ? n : oops(E_NET, "Řadič domény %s nejde najít. Server DNS v nastavení sítě má být ten, který doménu zná", dom.name);
    }
    net_quick = true;
    for (int i = 0; i < n && !kbd_break; i++) {     /* prvni, ktery odpovida */
        if ((r = net_resolve(hosts[i], &dc)) || (r = tcp_connect(dc, 88))) continue;
        tcp_close();
        strlcpy(dc_host, hosts[i], sizeof dc_host);
        break;
    }
    net_quick = quick;
    return r;
}

static int ldap_with(const Ticket *tgt)
{
    static Ticket t;
    int r = krb_service(dc, tgt, "ldap", dc_host, &t);
    return r ? r : ldap_open(dc, &t);
}

static char found[256], base[256];
static void take_dn(const char *dn, R at) { (void)at; strlcpy(found, dn, sizeof found); }

static void take_base(const char *dn, R at)
{
    R v, x;
    int tag;
    (void)dn;
    if (ldap_attr(at, "defaultNamingContext", &v) && r_next(&v, &tag, &x)) r_str(x, base, sizeof base);
}

static const char *const no_attrs[] = { "1.1", NULL };

static int find(const char *where, int scope, const char *attr, const char *val)      /* DN do found, prazdne = neni */
{
    static const char *const nc[] = { "defaultNamingContext", NULL };
    int m;
    W *w = ldap_new(&m);
    found[0] = 0;
    if (attr) ldap_eq(w, attr, val, strlen(val)); else w_text(w, 0x87, "objectClass");
    return ldap_search(w, m, where, scope, where[0] ? no_attrs : nc, where[0] ? take_dn : take_base);
}

/* ---- skupiny z listku: struktura KERB_VALIDATION_INFO v kodovani NDR ---- */
typedef struct { const u8 *b; int p, n; bool bad; } N;
static u32 n32(N *n)
{
    u32 v = 0;
    n->p = (n->p + 3) & ~3;
    if (n->bad || n->p + 4 > n->n) { n->bad = true; return 0; }
    memcpy(&v, n->b + n->p, 4);
    n->p += 4;
    return v;
}

static void n_text(N *n, char *out, int size)       /* UTF-16 */
{
    n32(n);
    n32(n);
    u32 len = n32(n), k = 0;
    if (n->bad || len > 1000 || n->p + (int)len * 2 > n->n) { n->bad = true; return; }
    for (u32 i = 0; i < len; i++, n->p += 2) if (out && k + 1 < (u32)size) out[k++] = uni_to_852(n->b[n->p] | n->b[n->p + 1] << 8);
    if (out) out[k] = 0;
}

static int n_sid(N *n, u8 *out)                     /* delka; delsi nez out[28] se preskoci (0) */
{
    u32 c = n32(n);
    int l = 8 + c * 4;
    if (n->bad || c > 15 || n->p + l > n->n) { n->bad = true; return 0; }
    if (l <= 28) memcpy(out, n->b + n->p, l);
    n->p += l;
    return l <= 28 ? l : 0;
}

static void add_sid(const u8 *s, u32 rid)           /* domena + cislo skupiny */
{
    if (nsid == MAXG) return;
    memcpy(sids[nsid].b, s, 24);
    sids[nsid].b[1] = 5;
    memcpy(sids[nsid++].b + 24, &rid, 4);
}

static bool read_pac(const u8 *pac, int len, char *user, char *netbios, bool *admin)
{
    u32 cnt, off = 0, size = 0;
    if (len < 8) return false;
    memcpy(&cnt, pac, 4);
    if (cnt > 64 || len < 8 + (int)cnt * 16) return false;
    for (u32 i = 0; i < cnt; i++) {
        u32 h[4];
        memcpy(h, pac + 8 + i * 16, 16);
        if (h[0] == 1 && !h[3]) { size = h[1]; off = h[2]; }
    }
    if (size < 20 + 216 || off > (u32)len || size > len - off) return false;
    const u8 *b = pac + off + 20;
    static u32 rid[MAXG], ptr[MAXG];
    u8 s[28];
    u32 f[54];
    N n = { b, 216, size - 20, false };
    memcpy(f, b, 216);
    *admin = false;
    nsid = 0;
    for (int i = 0; i < 6; i++) if (f[13 + i * 2]) n_text(&n, i ? NULL : user, 21);
    int ng = 0;
#define LIST(count) for (u32 c = n32(&n), i = 0; !n.bad && i < (n.bad |= c != (count), c); i++) { u32 a = n32(&n), at = n32(&n); if ((at & 4) && ng < MAXG) rid[ng++] = a; }
    if (f[28]) LIST(f[27])
    if (f[35]) n_text(&n, NULL, 0);
    if (f[37]) n_text(&n, netbios, 16);
    if (!f[38] || n_sid(&n, s) != 24 || n.bad) return false;
    for (int i = 0; i < ng; i++) { add_sid(s, rid[i]); if (rid[i] == 512) *admin = true; }      /* Domain Admins */
    if (f[50]) {                                    /* skupiny odjinud */
        u32 c = n32(&n), k = 0;
        for (u32 i = 0; !n.bad && i < c; i++) { u32 p = n32(&n), at = n32(&n); if (k < MAXG) ptr[k++] = p ? 1 + (at >> 2 & 1) : 0; else n.bad = true; }
        for (u32 i = 0; !n.bad && i < k; i++) if (ptr[i]) {
            u8 e[28];
            if (n_sid(&n, e) == 28 && ptr[i] == 2 && nsid < MAXG) memcpy(sids[nsid++].b, e, 28);
        }
    }
    if (f[51]) {
        bool own = n_sid(&n, s) == 24;
        ng = 0;
        if (f[53]) LIST(f[52])
        if (own) for (int i = 0; i < ng; i++) add_sid(s, rid[i]);
    }
#undef LIST
    for (int i = 0; i < nsid; i++) {
        char hex[57];
        for (int k = 0; k < 28; k++) snprintf(hex + k * 2, 3, "%02x", sids[i].b[k]);
        if (dom.sid[0] && !strcmp(hex, dom.sid)) *admin = true;
    }
    return !n.bad && user[0];
}

static Cred *gather;
static void take_group(const char *dn, R at)
{
    char name[64];
    R v, x;
    int tag, n = strlen(gather->groups);
    (void)dn;
    if (!ldap_attr(at, "sAMAccountName", &v) || !r_next(&v, &tag, &x)) return;
    krb_852(x, name, sizeof name);
    if (n + strlen(name) + 2 < sizeof gather->groups) snprintf(gather->groups + n, sizeof gather->groups - n, "%s\n", name);
}

static int group_names(Cred *out)
{
    static const char *const attrs[] = { "sAMAccountName", NULL };
    int r = ldap_with(&t_own);
    if (r) return r;
    if (!(r = find("", 0, NULL, NULL))) {
        gather = out;
        for (int i = 0; !r && i < nsid; i += 40) {
            int m;
            W *w = ldap_new(&m);
            for (int k = i; k < nsid && k < i + 40; k++) ldap_eq(w, "objectSid", sids[k].b, 28);
            w_wrap(w, 0xA1, m);
            r = ldap_search(w, m, base, 2, attrs, take_group);
        }
    }
    ldap_close();
    return r;
}

/* ---- overeni u radice ---- */
static int machine_login(void)
{
    char me[20];
    snprintf(me, sizeof me, "%s$", dom.machine);
    int r = krb_login(dc, realm(), me, dom.pass, &t_own);
    return r > 0 ? oops(OWN, "Účet tohoto počítače v doméně neplatí. Správce ho musí připojit znovu: DOMAIN JOIN") : r;
}

static int online(const char *user, const char *pw, Cred *out, bool *named)
{
    static char u8n[200], u8p[PASSLEN * 3];
    char fqdn[100], client[80], name[21] = "", nb[16] = "";
    const u8 *pac;
    int r = dc_find(), len;
    if (r) return r;
    r = krb_login(dc, realm(), krb_utf8(user, u8n, sizeof u8n), krb_utf8(pw, u8p, sizeof u8p), &t_user);
    memset(u8p, 0, sizeof u8p);
    if (r) return r;
    if (strcmp(t_user.realm, realm())) return oops(OWN, "Účet patří do jiné domény");
    snprintf(fqdn, sizeof fqdn, "%s.%s", dom.machine, dom.name);
    for (char *p = fqdn; *p; p++) *p = tolow(*p);
    /* odtud uz radic odpovida, takze zadna chyba neznamena "sit nefunguje" */
    if ((r = machine_login())) return OWN;
    if ((r = krb_service(dc, &t_user, "host", fqdn, &t_host))) {
        if (r == 7) oops(0, "Řadič domény tenhle počítač nezná. Správce ho musí připojit znovu: DOMAIN JOIN");
        if (r == 14) oops(0, "Doména nemá pro tenhle počítač povolenou šifru AES. Připojte ho účtem správce domény");
        return OWN;
    }
    if (!(pac = krb_open(&t_host, &t_own, dom.pass, client, sizeof client, &len))) return OWN;
    if (strcmp(client, t_user.client)) return oops(OWN, "Řadič domény poslal lístek pro někoho jiného");
    memset(out, 0, sizeof *out);
    if (!read_pac(pac, len, name, nb, &out->admin)) return oops(OWN, "Skupiny v lístku od řadiče domény nejdou přečíst");
    if (!dom.netbios[0]) strlcpy(dom.netbios, nb, sizeof dom.netbios);
    snprintf(out->name, sizeof out->name, "%s@%s", name, dom.netbios);
    strupr(out->name);
    out->domain = true;
    *named = !group_names(out);
    return 0;
}

/* ---- kdo se tu uz prihlasil: zadane jmeno|JMENO@FIRMA|otisk hesla|S nebo U|skupina|skupina... ---- */
static char users[10 * (sizeof(Cred) + 200)];
static bool is_user(const char *line, const char *typed)
{
    char a[80];
    for (int f = 0; f < 2; f++) {
        int n = 0;
        while (*line && *line != '|' && n < 79) a[n++] = *line++;
        a[n] = 0;
        if (!stricmp(a, typed)) return true;
        char *at = f ? strchr(a, '@') : NULL;
        if (at) { *at = 0; if (!stricmp(a, typed)) return true; }
        if (*line != '|') return false;
        line++;
    }
    return false;
}

static char *next_line(char *p) { while (*p && *p != '\n') p++; return *p ? p + 1 : p; }

static void remember(const char *typed, const char *pw, const Cred *c)
{
    static char t[sizeof users];
    char secret[SECRETLEN], alias[80];
    int n, k = 1;
    auth_secret(pw, secret);
    load(USR_PATH, users, sizeof users);
    strlcpy(alias, typed, sizeof alias);
    if (!strchr(typed, '@'))                        /* jmeno ve tvaru e-mailu z drivejska plati dal */
        for (char *p = users; *p; p = next_line(p)) if (is_user(p, c->name)) { for (n = 0; n < 79 && p[n] != '|'; n++) alias[n] = p[n]; alias[n] = 0; }
    n = snprintf(t, sizeof t, "%s|%s|%s|%c|", alias, c->name, secret, c->admin ? 'S' : 'U');
    for (const char *g = c->groups; *g; g++) t[n++] = *g == '\n' ? '|' : *g;
    t[n++] = '\n';
    for (char *p = users, *e; *p && k < 10; p = e) {
        e = next_line(p);
        if (is_user(p, typed) || is_user(p, c->name)) continue;
        if (n + (e - p) >= (int)sizeof t) break;
        memcpy(t + n, p, e - p);
        n += e - p;
        k++;
    }
    sys_write(USR_PATH, t, n);
}

static int offline(const char *typed, const char *pw, Cred *out)
{
    load(USR_PATH, users, sizeof users);
    for (char *p = users, *e; *p; p = e) {
        char *f[5] = { p }, *q = p;
        int k = 1;
        e = next_line(p);
        if (!is_user(p, typed)) continue;
        if (e > p && e[-1] == '\n') e[-1] = 0;
        for (; *q && k < 5; q++) if (*q == '|') { *q = 0; f[k++] = q + 1; }
        if (k < 5) return -2;
        if (!auth_secret_ok(pw, f[2])) return -1;
        memset(out, 0, sizeof *out);
        strlcpy(out->name, f[1], sizeof out->name);
        out->admin = f[3][0] == 'S';
        out->domain = true;
        strlcpy(out->groups, f[4], sizeof out->groups);
        for (char *g = out->groups; *g; g++) if (*g == '|') *g = '\n';
        return 0;
    }
    return -2;
}

int domain_login(const char *typed, const char *pw, Cred *out)
{
    char user[80];
    const char *p;
    bool named = false;
    if (!domain_name() || !typed[0] || !pw[0]) return -1;
    if ((p = strchr(typed, '\\'))) {                /* FIRMA\jmeno */
        if (!same(typed, p - typed, dom.netbios) && !same(typed, p - typed, dom.name)) return -1;
        strlcpy(user, p + 1, sizeof user);
    } else {
        strlcpy(user, typed, sizeof user);
        char *at = strchr(user, '@');               /* jmeno@firma; jina pripona je prihlasovaci jmeno ve tvaru e-mailu */
        if (at && (!stricmp(at + 1, dom.netbios) || !stricmp(at + 1, dom.name))) *at = 0;
    }
    if (!user[0] || strchr(user, '|') || strchr(user, '$')) return -1;       /* ucty pocitacu se tu neprihlasuji */
    kbd_break = false;
    int r = online(user, pw, out, &named);
    if (!r) {
        if (named) remember(user, pw, out);
        else { log_event("WARN", "doména: jména skupin nejdou načíst: %s", net_error); snprintf(auth_notice, sizeof auth_notice, "Jména skupin z domény se nepodařilo načíst, práva skupin teď neplatí."); }
        return 0;
    }
    if (r == KRB_UNKNOWN || r == KRB_BADPASS) return -1;
    log_event("WARN", "doména: %s: %s", user, net_error);
    if (r != E_NET) return -2;
    char why[sizeof net_error];
    strlcpy(why, net_error, sizeof why);
    r = offline(user, pw, out);
    if (!r) snprintf(auth_notice, sizeof auth_notice, "Doména není dostupná, platí skupiny z posledního přihlášení.");
    if (r == -2) oops(0, "%s. Bez domény se přihlásí jen ten, kdo už tu byl.", why);
    return r;
}

/* ---- pripojeni ---- */
static void attr(W *w, bool mod, const char *name, const void *v, int n, const char *v2)
{
    int m = w->p;
    if (v2) w_text(w, 4, v2);
    w_tlv(w, 4, v, n);
    w_wrap(w, 0x31, m);
    w_text(w, 4, name);
    w_wrap(w, 0x30, m);
    if (mod) { w_num(w, 10, 2); w_wrap(w, 0x30, m); }
}

static int put_computer(const char *dn, bool mod)
{
    int m, n = 0;
    char fqdn[100], host[24], spn[110], sam[20];
    u8 pw[2 * sizeof dom.pass + 4];
    W *w = ldap_new(&m);
    snprintf(fqdn, sizeof fqdn, "%s.%s", dom.machine, dom.name);
    for (char *p = fqdn; *p; p++) *p = tolow(*p);
    snprintf(host, sizeof host, "HOST/%s", dom.machine);
    snprintf(spn, sizeof spn, "HOST/%s", fqdn);
    snprintf(sam, sizeof sam, "%s$", dom.machine);
    pw[n++] = '"'; pw[n++] = 0;
    for (const char *p = dom.pass; *p; p++) { pw[n++] = *p; pw[n++] = 0; }
    pw[n++] = '"'; pw[n++] = 0;
    attr(w, mod, "unicodePwd", pw, n, NULL);
    attr(w, mod, "servicePrincipalName", host, strlen(host), spn);
    attr(w, mod, "dNSHostName", fqdn, strlen(fqdn), NULL);
    attr(w, mod, "userAccountControl", "4096", 4, NULL);
    if (!mod) {
        attr(w, false, "sAMAccountName", sam, strlen(sam), NULL);
        attr(w, false, "objectClass", "computer", 8, NULL);
    }
    w_wrap(w, 0x30, m);
    w_text(w, 4, dn);
    return ldap_call(w, mod ? 0x66 : 0x68, m);
}

static int describe(const char *dn)                 /* bez toho by listky chodily se starou sifrou RC4 */
{
    int m;
    W *w = ldap_new(&m);
    attr(w, true, "operatingSystemVersion", OS_VER, strlen(OS_VER), NULL);
    attr(w, true, "operatingSystem", OS_NAME, strlen(OS_NAME), NULL);
    attr(w, true, "msDS-SupportedEncryptionTypes", "24", 2, NULL);
    w_wrap(w, 0x30, m);
    w_text(w, 4, dn);
    return ldap_call(w, 0x66, m);
}

static bool ask_account(char *user, int size, char *pw, int psize)
{
    return (user[0] || ui_input("Doména", "Účet správce domény:", user, size)) && ui_password("Doména", "Heslo k doménovému účtu:", pw, psize);
}

static int admin_open(const char *user, const char *pw)     /* LDAP jmenem spravce domeny; pak je v base koren */
{
    static char u8n[200], u8p[PASSLEN * 3];
    const char *b = strchr(user, '\\');
    char name[80];
    strlcpy(name, b ? b + 1 : user, sizeof name);
    char *at = strchr(name, '@');
    if (at && !stricmp(at + 1, dom.name)) *at = 0;
    int r = krb_login(dc, realm(), krb_utf8(name, u8n, sizeof u8n), krb_utf8(pw, u8p, sizeof u8p), &t_user);
    memset(u8p, 0, sizeof u8p);
    if (!r && !(r = ldap_with(&t_user)) && (r = find("", 0, NULL, NULL))) ldap_close();
    return r;
}

static int do_join(const char *user, const char *pw)
{
    static const char set[] = "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789-_.+*:!";     /* 64 */
    static Cred c;
    static char dn[256];
    char sam[20], where[300];
    bool named;
    int r;
    kprintf("Hledám řadič domény...\n");
    if ((r = dc_find())) return r;
    kprintf("Řadič: %s\nPřihlašuji se...\n", dc_host);
    if ((r = admin_open(user, pw))) return r;
    for (int i = 0; i < 40; i++) dom.pass[i] = set[rand32() >> 26];
    memcpy(dom.pass, "Aa1-", 4);                    /* slozitost hesla podle pravidel domeny */
    snprintf(sam, sizeof sam, "%s$", dom.machine);
    if (!(r = find(base, 2, "sAMAccountName", sam))) {
        if (found[0]) {
            strlcpy(dn, found, sizeof dn);
            if (ui_ask("Doména", "Počítač s tímhle jménem už v doméně je. Pokud je to jiný počítač,\npřestane se do domény přihlašovat. Převzít jeho účet?", "Ano|Ne", true)) r = oops(OWN, "Zrušeno");
            else r = put_computer(dn, true);
        } else {
            snprintf(where, sizeof where, "<WKGUID=AA312825768811D1ADED00C04FD8D5CD,%s>", base);     /* slozka Computers */
            if (!(r = find(where, 0, NULL, NULL))) {
                if (!found[0]) snprintf(found, sizeof found, "CN=Computers,%s", base);
                snprintf(dn, sizeof dn, "CN=%s,%s", dom.machine, found);
                r = put_computer(dn, false);
            }
        }
    }
    if (!r) describe(dn);                           /* bezny uzivatel nesmi; jestli to vadi, ukaze zkouska niz */
    ldap_close();
    if (r) return r;
    kprintf("Účet počítače: %s\nOvěřuji...\n", dom.machine);
    char *at = strchr(user, '\\');
    char name[80];
    strlcpy(name, at ? at + 1 : user, sizeof name);
    if ((at = strchr(name, '@')) && !stricmp(at + 1, dom.name)) *at = 0;
    if ((r = online(name, pw, &c, &named))) return r;       /* cela cesta prihlaseni nanecisto */
    return named ? 0 : OWN;
}

static void why(int r) { kerr("%s.\n", r && net_error[0] ? net_error : "Nepovedlo se to"); }

static void join(int argc, char **argv)
{
    char user[64] = "", pw[PASSLEN] = "";
    bool admin = false;
    const char *a;
    for (int i = 0; (a = auth_name(i)); i++) admin |= auth_is_admin(a);
    if (!admin) { kerr("Nejdřív založte místního správce, ať se dá přihlásit i bez domény: USER ADD jméno\n"); return; }
    if (domain_name()) { kerr("Počítač už je v doméně %s. Odpojí ho DOMAIN LEAVE.\n", dom.name); return; }
    if (!strchr(argv[2], '.') || strlen(argv[2]) > 70 || strchr(argv[2], '=')) { kerr("Zadejte celé jméno domény, třeba firma.local\n"); return; }
    memset(&dom, 0, sizeof dom);
    strlcpy(dom.name, argv[2], sizeof dom.name);
    for (char *p = dom.name; *p; p++) *p = tolow(*p);
    if (argc > 3) strlcpy(user, argv[3], sizeof user);
    if (argc > 4) strlcpy(dom.dc, argv[4], sizeof dom.dc);
    snprintf(dom.machine, sizeof dom.machine, "KALASH-%02X%02X%02X", net.mac[3], net.mac[4], net.mac[5]);
    if (!ui_input("Doména", "Jméno tohoto počítače v doméně:", dom.machine, sizeof dom.machine)) return;
    strupr(dom.machine);
    for (const char *p = dom.machine; *p; p++)
        if (!isdig(*p) && !(*p >= 'A' && *p <= 'Z') && (*p != '-' || p == dom.machine || !p[1])) { kerr("Jméno počítače: písmena bez diakritiky, číslice a pomlčka\n"); return; }
    if (!ask_account(user, sizeof user, pw, sizeof pw)) return;
    net_error[0] = 0;
    int r = do_join(user, pw);
    memset(pw, 0, sizeof pw);
    if (r) { why(r); return; }
    const Cred *o = sys_on();
    fs_delete(USR_PATH);
    sys_off(o);
    if ((r = save())) { kerr("%s\n", fs_error(r)); return; }
    log_event("AUDIT", "počítač připojen do domény %s jako %s", dom.name, dom.machine);
    kprintf("Hotovo. Počítač je v doméně %s (%s).\n", dom.name, dom.netbios);
    kprintf("Přihlásit se teď může každý její uživatel. Správci jsou členové skupiny Domain Admins,\ndalší skupinu přidá DOMAIN ADMINS skupina.\n");
}

static void leave(const char *who)
{
    char user[64] = "", pw[PASSLEN] = "", sam[20];
    int r = 0;
    if (ui_ask("Doména", "Uživatelé domény se tu už nepřihlásí, místní účty zůstanou.\nOdpojit počítač?", "Ano|Ne", true)) return;
    if (who) {                                      /* smazat i ucet pocitace */
        strlcpy(user, who, sizeof user);
        if (!ask_account(user, sizeof user, pw, sizeof pw)) return;
        if (!(r = dc_find()) && !(r = admin_open(user, pw))) {
            snprintf(sam, sizeof sam, "%s$", dom.machine);
            if (!(r = find(base, 2, "sAMAccountName", sam)) && found[0]) {
                int m;
                W *w = ldap_new(&m);
                w_raw(w, found, strlen(found));
                r = ldap_call(w, 0x4A, m);
            }
            ldap_close();
        }
        memset(pw, 0, sizeof pw);
        if (r) { why(r); kerr("Počítač zůstal v doméně.\n"); return; }
    }
    const Cred *o = sys_on();
    r = fs_delete(CFG_PATH);
    fs_delete(USR_PATH);
    sys_off(o);
    if (r) { kerr("%s\n", fs_error(r)); return; }
    log_event("AUDIT", "počítač odpojen z domény %s", dom.name);
    kprintf("Počítač už v doméně není.%s\n", who ? "" : " Jeho účet tam zůstal, smazat ho může správce domény.");
}

static char gsid[57], gname[64];
static void take_gsid(const char *dn, R at)
{
    R v, x;
    int tag;
    (void)dn;
    if (!ldap_attr(at, "objectSid", &v) || !r_next(&v, &tag, &x) || x.end - x.p != 28) return;
    for (int k = 0; k < 28; k++) snprintf(gsid + k * 2, 3, "%02x", x.p[k]);
    if (ldap_attr(at, "sAMAccountName", &v) && r_next(&v, &tag, &x)) krb_852(x, gname, sizeof gname);
}

static void set_admins(const char *group)
{
    static const char *const attrs[] = { "objectSid", "sAMAccountName", NULL };
    char g[200];
    int m, r;
    gsid[0] = gname[0] = 0;
    if (strcmp(group, "-")) {
        if ((r = dc_find()) || (r = machine_login()) || (r = ldap_with(&t_own))) { why(r); return; }
        if (!(r = find("", 0, NULL, NULL))) {
            W *w = ldap_new(&m);
            krb_utf8(group, g, sizeof g);
            ldap_eq(w, "sAMAccountName", g, strlen(g));
            ldap_eq(w, "objectClass", "group", 5);
            w_wrap(w, 0xA0, m);
            r = ldap_search(w, m, base, 2, attrs, take_gsid);
        }
        ldap_close();
        if (r) { why(r); return; }
        if (!gsid[0]) { kerr("Skupina %s v doméně není.\n", group); return; }
    }
    strlcpy(dom.sid, gsid, sizeof dom.sid);
    strlcpy(dom.admins, gname, sizeof dom.admins);
    if ((r = save())) { kerr("%s\n", fs_error(r)); return; }
    log_event("AUDIT", "doména: správci jsou i členové skupiny %s", gname[0] ? gname : "(žádné)");
    kprintf(gname[0] ? "Správci jsou teď i členové skupiny %s. Platí od dalšího přihlášení.\n" : "Správci jsou teď jen členové skupiny Domain Admins.\n", gname);
}

static void groups_print(const Cred *c)
{
    kprintf(" %-12s%s, %s\n Skupiny     ", "Účet", c->name, c->admin ? "správce" : "uživatel");
    int x = 13;
    for (const char *p = c->groups; *p; ) {
        char g[64];
        int n = 0;
        for (; *p && *p != '\n'; p++) if (n < 63) g[n++] = *p;
        g[n] = 0;
        if (*p) p++;
        if (x + n + 2 > SCR_W) { kprintf("\n%13s", ""); x = 13; }
        kprintf("%s%s", g, *p ? ", " : "");
        x += n + 2;
    }
    kprintf("%s\n", c->groups[0] ? "" : "žádné");
}

void domain_cmd(int argc, char **argv)
{
    static Cred c;
    char pw[PASSLEN] = "";
    const char *k = argc > 1 ? argv[1] : "";
    if (!stricmp(k, "JOIN") && argc > 2) { join(argc, argv); return; }
    if (!domain_name()) {
        kprintf("Počítač není v žádné doméně.\nPřipojí ho DOMAIN JOIN firma.local   (Active Directory, je potřeba účet správce domény)\n");
        return;
    }
    if (argc == 1) {
        kprintf(" %-12s%s (%s)\n %-12s%s\n %-12sDomain Admins%s%s\n", "Doména", dom.name, dom.netbios, "Počítač", dom.machine, "Správci", dom.admins[0] ? ", " : "", dom.admins);
        if (dom.dc[0]) kprintf(" %-12s%s\n", "Řadič", dom.dc);
        if (cred.domain) groups_print(&cred);
        else kprintf(" %-12s%s, místní účet\n", "Účet", cred.name);
        return;
    }
    if (!stricmp(k, "LEAVE")) leave(argc > 2 ? argv[2] : NULL);
    else if (!stricmp(k, "ADMINS") && argc == 3) set_admins(argv[2]);
    else if (!stricmp(k, "TEST") && argc == 3) {
        if (!ui_password("Doména", "Heslo k doménovému účtu:", pw, sizeof pw)) return;
        char keep[sizeof auth_notice];
        strlcpy(keep, auth_notice, sizeof keep);
        auth_notice[0] = 0;
        int r = domain_login(argv[2], pw, &c);
        memset(pw, 0, sizeof pw);
        if (r) kerr("%s\n", r == -1 ? "Neplatné jméno nebo heslo." : net_error);
        else { groups_print(&c); if (auth_notice[0]) kprintf("%s\n", auth_notice); }
        strlcpy(auth_notice, keep, sizeof keep);
    }
    else kerr("Použití: DOMAIN | JOIN doména [účet] [řadič] | TEST účet | ADMINS skupina | ADMINS - | LEAVE [účet]\n");
}
