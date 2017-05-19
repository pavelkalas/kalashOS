/* Kerberos 5 (RFC 4120, AES podle RFC 3962) a LDAP se zabezpecenim GSSAPI (RFC 4121, 4752).
 * Umi jen to, co je potreba pro Active Directory: listek z hesla, listek pro sluzbu, rozsifrovani
 * listku pro tenhle pocitac a sifrovane spojeni s LDAP. RC4 a DES zamerne ne. */
#include "krb.h"
#include "bearssl.h"

static u8 msg[65536], rep[65536], work[65536 + 64];

static int fail(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(net_error, sizeof net_error, fmt, ap);
    va_end(ap);
    return E_NET;
}

static u32 be32(const u8 *p) { return (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void pb32(u8 *p, u32 v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

/* ---- DER ---- */
void w_start(W *w, u8 *b, int size) { w->b = b; w->p = w->size = size; w->bad = false; }

void w_raw(W *w, const void *d, int n)
{
    if (w->bad || n > w->p) { w->bad = true; return; }
    w->p -= n;
    memmove(w->b + w->p, d, n);
}

static void w_head(W *w, int tag, u32 n)
{
    u8 h[6];
    int k = 0;
    h[k++] = tag;
    if (n < 128) h[k++] = n;
    else {
        int l = n > 0xFFFFFF ? 4 : n > 0xFFFF ? 3 : n > 0xFF ? 2 : 1;
        h[k++] = 0x80 | l;
        while (l--) h[k++] = n >> l * 8;
    }
    w_raw(w, h, k);
}

void w_wrap(W *w, int tag, int mark) { w_head(w, tag, mark - w->p); }
void w_tlv(W *w, int tag, const void *d, int n) { w_raw(w, d, n); w_head(w, tag, n); }
void w_text(W *w, int tag, const char *s) { w_tlv(w, tag, s, strlen(s)); }

void w_num(W *w, int tag, u32 v)
{
    u8 b[5];
    int n = 5;
    b[0] = 0;
    pb32(b + 1, v);
    int i = 0;
    while (i < n - 1 && !b[i] && !(b[i + 1] & 0x80)) i++;
    w_tlv(w, tag, b + i, n - i);
}

static void w_cnum(W *w, int ctx, u32 v) { int m = w->p; w_num(w, 2, v); w_wrap(w, ctx, m); }
static void w_ctlv(W *w, int ctx, int tag, const void *d, int n) { int m = w->p; w_tlv(w, tag, d, n); w_wrap(w, ctx, m); }

bool r_next(R *r, int *tag, R *in)
{
    const u8 *p = r->p;
    if (r->end - p < 2) return false;
    *tag = *p++;
    u32 n = *p++;
    if (n & 0x80) {
        int l = n & 0x7F;
        if (!l || l > 4 || r->end - p < l) return false;
        for (n = 0; l--;) n = n << 8 | *p++;
    }
    if (n > (u32)(r->end - p)) return false;
    in->p = p;
    r->p = in->end = p + n;
    return true;
}

bool r_get(R r, int tag, R *in)
{
    int t;
    while (r_next(&r, &t, in)) if (t == tag) return true;
    return false;
}

static bool dig(R r, R *out, ...)                   /* cesta z tagu, konci nulou */
{
    va_list ap;
    int t;
    bool ok = true;
    va_start(ap, out);
    while (ok && (t = va_arg(ap, int))) ok = r_get(r, t, &r);
    va_end(ap);
    *out = r;
    return ok;
}

u32 r_num(R r) { u32 v = 0; while (r.p < r.end) v = v << 8 | *r.p++; return v; }

void r_str(R r, char *out, int size)
{
    int n = r.end - r.p;
    if (n >= size) n = size - 1;
    memcpy(out, r.p, n);
    out[n] = 0;
}

/* ---- sifrovani ---- */
static void random(u8 *b, int n) { for (int i = 0; i < n; i += 4) { u32 r = rand32(); memcpy(b + i, &r, n - i < 4 ? n - i : 4); } }

static void cbc_enc(const u8 *key, int klen, u8 *d, int n)
{
    br_aes_ct_cbcenc_keys c;
    u8 iv[16] = { 0 };
    br_aes_ct_cbcenc_init(&c, key, klen);
    br_aes_ct_cbcenc_run(&c, iv, d, n);
}

static void cbc_dec(const u8 *key, int klen, u8 *d, int n)
{
    br_aes_ct_cbcdec_keys c;
    u8 iv[16] = { 0 };
    br_aes_ct_cbcdec_init(&c, key, klen);
    br_aes_ct_cbcdec_run(&c, iv, d, n);
}

/* CBC s "kradezi" sifry: vystup je stejne dlouhy jako vstup, posledni dva bloky jsou prohozene */
static void cts_enc(const u8 *key, int klen, u8 *d, int n)      /* za d musi byt 16 bajtu volnych */
{
    int full = (n + 15) & ~15;
    u8 last[16];
    memset(d + n, 0, full - n);
    cbc_enc(key, klen, d, full);
    if (full < 32) return;
    memcpy(last, d + full - 16, 16);
    memmove(d + full - 16, d + full - 32, 16);
    memcpy(d + full - 32, last, 16);
}

static void cts_dec(const u8 *key, int klen, u8 *d, int n)
{
    int full = (n + 15) & ~15, r = n - (full - 16);
    if (n <= 16) { cbc_dec(key, klen, d, 16); return; }
    u8 x[16], *a = d + full - 32, *b = a + 16, prev[16];
    memcpy(x, a, 16);
    cbc_dec(key, klen, x, 16);
    memcpy(prev, x, 16);                            /* chybejici konec predposledniho bloku */
    memcpy(prev, b, r);
    for (int i = 0; i < r; i++) b[i] = x[i] ^ b[i];
    memcpy(a, prev, 16);
    cbc_dec(key, klen, d, full - 16);
}

static void hmac(const u8 *key, int klen, const void *a, int an, const void *b, int bn, u8 out[20])
{
    br_hmac_key_context k;
    br_hmac_context c;
    br_hmac_key_init(&k, &br_sha1_vtable, key, klen);
    br_hmac_init(&c, &k, 0);
    br_hmac_update(&c, a, an);
    if (bn) br_hmac_update(&c, b, bn);
    br_hmac_out(&c, out);
}

static void nfold(const u8 *in, int n, u8 out[16])  /* RFC 3961, 5.1 */
{
    int lcm = n * 16, byte = 0;
    for (int a = n, b = 16; ; ) { int t = a % b; if (!t) { lcm /= b; break; } a = b; b = t; }
    memset(out, 0, 16);
    for (int i = lcm - 1; i >= 0; i--) {
        int bit = ((n << 3) - 1 + ((n << 3) + 13) * (i / n) + ((n - i % n) << 3)) % (n << 3);
        byte += ((in[(n - 1 - (bit >> 3)) % n] << 8 | in[(n - (bit >> 3)) % n]) >> ((bit & 7) + 1)) & 0xFF;
        byte += out[i % 16];
        out[i % 16] = byte;
        byte >>= 8;
    }
    for (int i = 15; byte && i >= 0; i--) { byte += out[i]; out[i] = byte; byte >>= 8; }
}

static void derive(const u8 *key, int klen, const u8 *c, int n, u8 *out)
{
    u8 b[16];
    nfold(c, n, b);
    for (int i = 0; i < klen; i += 16) { cbc_enc(key, klen, b, 16); memcpy(out + i, b, 16); }
}

static void usage_key(const Key *k, u32 usage, u8 kind, u8 *out)
{
    u8 c[5];
    pb32(c, usage);
    c[4] = kind;                                    /* AA sifrovani, 55 kontrola, 99 podpis */
    derive(k->k, k->len, c, 5, out);
}

static int seal(const Key *k, u32 usage, const u8 *in, int n, u8 *out)        /* vraci delku; out n + 44 */
{
    u8 ke[32], ki[32], h[20];
    usage_key(k, usage, 0xAA, ke);
    usage_key(k, usage, 0x55, ki);
    memmove(out + 16, in, n);
    random(out, 16);
    hmac(ki, k->len, out, n + 16, NULL, 0, h);
    cts_enc(ke, k->len, out, n + 16);
    memcpy(out + n + 16, h, 12);
    return n + 28;
}

static int unseal(const Key *k, u32 usage, u8 *d, int n)      /* text zacina na d + 16; vraci delku, -1 = nesedi klic */
{
    u8 ke[32], ki[32], h[20], want[12], diff = 0;
    n -= 28;
    if (n < 0) return -1;
    usage_key(k, usage, 0xAA, ke);
    usage_key(k, usage, 0x55, ki);
    memcpy(want, d + n + 16, 12);
    cts_dec(ke, k->len, d, n + 16);
    hmac(ki, k->len, d, n + 16, NULL, 0, h);
    for (int i = 0; i < 12; i++) diff |= h[i] ^ want[i];
    return diff ? -1 : n;
}

static void checksum(const Key *k, u32 usage, const void *a, int an, const void *b, int bn, u8 out[12])
{
    u8 kc[32], h[20];
    usage_key(k, usage, 0x99, kc);
    hmac(kc, k->len, a, an, b, bn, h);
    memcpy(out, h, 12);
}

static void string_key(Key *k, int type, const char *pw, const char *salt, int sl, u32 iter)     /* PBKDF2 */
{
    br_hmac_key_context kc;
    br_hmac_context c;
    u8 t[32], u[20], x[20], n[4];
    k->type = type;
    k->len = type == 18 ? 32 : 16;
    br_hmac_key_init(&kc, &br_sha1_vtable, pw, strlen(pw));
    for (int i = 0; i * 20 < k->len; i++) {
        pb32(n, i + 1);
        br_hmac_init(&c, &kc, 0);
        br_hmac_update(&c, salt, sl);
        br_hmac_update(&c, n, 4);
        br_hmac_out(&c, u);
        memcpy(x, u, 20);
        for (u32 j = 1; j < iter; j++) {
            br_hmac_init(&c, &kc, 0);
            br_hmac_update(&c, u, 20);
            br_hmac_out(&c, u);
            for (int b = 0; b < 20; b++) x[b] ^= u[b];
        }
        memcpy(t + i * 20, x, k->len - i * 20 < 20 ? k->len - i * 20 : 20);
    }
    derive(t, k->len, (const u8 *)"kerberos", 8, k->k);
}

/* ---- cas: Kerberos chce UTC na 5 minut presne, hodiny pocitace ukazuji mistni cas. Rozdil rekne radic. ---- */
static int skew;

static int days(int y, int m, int d)
{
    if (m < 3) { y--; m += 12; }
    return 365 * (y - 2000) + (y - 2000) / 4 + (153 * (m - 3) + 2) / 5 + d;
}

static int clock(void)                              /* sekundy, do roku 2068 */
{
    DateTime t;
    rtc_read(&t);
    return days(t.year, t.mon, t.day) * 86400 + t.hour * 3600 + t.min * 60 + t.sec;
}

static void stamp(char *b)                          /* 20260514185800Z */
{
    int s = clock() + skew, d = s / 86400, y = 2000 + d / 366 - 1, m = 1;
    s %= 86400;
    while (days(y + 1, 1, 1) <= d) y++;
    while (m < 12 && days(y, m + 1, 1) <= d) m++;
    snprintf(b, 16, "%04d%02d%02d%02d%02d%02dZ", y, m, d - days(y, m, 1) + 1, s / 3600, s / 60 % 60, s % 60);
}

static void set_clock(R r)
{
    int v[6];
    static const u8 at[] = { 0, 4, 6, 8, 10, 12, 14 };
    if (r.end - r.p < 14) return;
    for (int i = 0; i < 6; i++) { v[i] = 0; for (int k = at[i]; k < at[i + 1]; k++) v[i] = v[i] * 10 + r.p[k] - '0'; }
    if (v[0] < 2017 || v[0] > 2067 || v[1] < 1 || v[1] > 12) return;
    skew = days(v[0], v[1], v[2]) * 86400 + v[3] * 3600 + v[4] * 60 + v[5] - clock();
}

/* ---- zpravy pro radic ---- */
static int get(void *b, int n)
{
    for (int k = 0; k < n;) {
        int r = tcp_recv((u8 *)b + k, n - k);
        if (r <= 0) return r ? r : fail("Řadič domény ukončil spojení");
        k += r;
    }
    return 0;
}

static int exchange(u32 dc, const W *w)             /* odpoved bude v rep; vraci delku */
{
    u8 h[4];
    if (w->bad) return fail("Požadavek na řadič domény je příliš dlouhý");
    int n = w->size - w->p, r = tcp_connect(dc, 88);
    if (r) return r;
    pb32(h, n);
    if ((r = tcp_send(h, 4)) > 0 && (r = tcp_send(w->b + w->p, n)) > 0 && !(r = get(h, 4))) {
        n = be32(h);
        r = n < 4 || n > (int)sizeof rep ? fail("Řadič domény poslal nesmyslnou odpověď") : get(rep, n);
    }
    tcp_close();
    return r < 0 ? r : n;
}

static void principal(W *w, int ctx, int type, const char *a, const char *b)
{
    int m = w->p;
    if (b) w_text(w, 0x1B, b);
    w_text(w, 0x1B, a);
    w_wrap(w, 0x30, m);
    w_wrap(w, 0xA1, m);
    w_cnum(w, 0xA0, type);
    w_wrap(w, 0x30, m);
    w_wrap(w, ctx, m);
}

static void body(W *w, const char *realm, const char *user, const char *s1, const char *s2, u32 nonce)
{
    int m = w->p;
    bool mail = user && strchr(user, '@');          /* jmeno jako e-mail: radic odpovi skutecnym jmenem uctu */
    w_num(w, 2, 17);
    w_num(w, 2, 18);
    w_wrap(w, 0x30, m);
    w_wrap(w, 0xA8, m);
    w_cnum(w, 0xA7, nonce);
    w_ctlv(w, 0xA5, 0x18, "20370913024805Z", 15);
    principal(w, 0xA3, 2, s1, s2);
    w_ctlv(w, 0xA2, 0x1B, realm, strlen(realm));
    if (user) principal(w, 0xA1, mail ? 10 : 1, user, NULL);
    w_ctlv(w, 0xA0, 3, mail ? "\0\0\1\0\0" : "\0\0\0\0\0", 5);
    w_wrap(w, 0x30, m);
}

static void encrypted(W *w, const Key *k, u32 usage, const W *plain)      /* EncryptedData */
{
    int m = w->p, n = seal(k, usage, plain->b + plain->p, plain->size - plain->p, work);
    w->bad |= plain->bad;
    w_ctlv(w, 0xA2, 4, work, n);
    w_cnum(w, 0xA0, k->type);
    w_wrap(w, 0x30, m);
}

static void request(W *w, int type, const u8 *bd, int bn, int patype, const W *pa)
{
    int m0, m;
    w_start(w, msg, sizeof msg);
    m0 = w->p;
    w_raw(w, bd, bn);
    w_wrap(w, 0xA4, m0);
    if (pa) {
        m = w->p;
        w_ctlv(w, 0xA2, 4, pa->b + pa->p, pa->size - pa->p);
        w_cnum(w, 0xA1, patype);
        w_wrap(w, 0x30, m);
        w_wrap(w, 0x30, m);
        w_wrap(w, 0xA3, m);
        w->bad |= pa->bad;
    }
    w_cnum(w, 0xA2, type);
    w_cnum(w, 0xA1, 5);
    w_wrap(w, 0x30, m0);
    w_wrap(w, 0x60 + type, m0);
}

static int refused(R r)                             /* KRB-ERROR -> kod */
{
    R x;
    int code = dig(r, &x, 0x7E, 0x30, 0xA6, 2, 0) ? (int)r_num(x) : 0;
    const char *t = code == KRB_UNKNOWN ? "Takový účet v doméně není" : code == KRB_BADPASS ? "Nesprávné heslo"
        : code == KRB_REVOKED ? "Doménový účet je zakázaný nebo zamčený" : code == KRB_EXPIRED ? "Heslo k doménovému účtu vypršelo, změňte ho na jiném počítači"
        : code == KRB_POLICY ? "Zásady domény teď přihlášení nedovolují" : code == 7 ? "Řadič domény takovou službu nezná"
        : code == 14 ? "Účet v doméně nemá klíč AES, pomůže změna hesla" : code == KRB_SKEW ? "Hodiny počítače a domény se rozcházejí" : NULL;
    if (t) fail("%s", t); else fail("Řadič domény požadavek odmítl (kód %d)", code);
    return code > 0 ? code : E_NET;
}

/* sul a pocet kol z ETYPE-INFO2; pas = obsah SEQUENCE OF PA-DATA */
static void salt_from(R pas, Ticket *t, int *type)
{
    int tag;
    R pa, x, e;
    while (r_next(&pas, &tag, &pa)) {
        if (!dig(pa, &x, 0xA1, 2, 0) || r_num(x) != 19 || !dig(pa, &x, 0xA2, 4, 0x30, 0)) continue;
        while (r_next(&x, &tag, &e)) {
            R v;
            if (!dig(e, &v, 0xA0, 2, 0) || (r_num(v) != 18 && r_num(v) != 17)) continue;
            *type = r_num(v);
            if (dig(e, &v, 0xA1, 0x1B, 0) && v.end - v.p < (int)sizeof t->salt) memcpy(t->salt, v.p, t->slen = v.end - v.p);
            if (dig(e, &v, 0xA2, 4, 0) && v.end - v.p == 4) t->iter = be32(v.p);
            return;
        }
    }
}

/* spolecny konec AS i TGS: listek a klic relace */
static int accept(R r, int app, const Key *k, u32 usage, u32 nonce, Ticket *t)
{
    R seq, x, c;
    if (!dig(r, &seq, app, 0x30, 0) || !r_get(seq, 0xA5, &x) || x.end - x.p > (int)sizeof t->ticket || !dig(seq, &c, 0xA6, 0x30, 0xA2, 4, 0))
        return fail("Řadič domény poslal nesmyslnou odpověď");
    memcpy(t->ticket, x.p, t->tlen = x.end - x.p);
    if (dig(seq, &x, 0xA3, 0x1B, 0)) r_str(x, t->realm, sizeof t->realm);
    if (dig(seq, &x, 0xA4, 0x30, 0xA1, 0x30, 0x1B, 0)) r_str(x, t->client, sizeof t->client);
    if (!dig(seq, &x, 0xA6, 0x30, 0xA0, 2, 0) || (int)r_num(x) != k->type) return fail("Řadič domény použil jinou šifru, než zná tenhle systém");
    int n = unseal(k, usage, (u8 *)c.p, c.end - c.p), tag;
    if (n < 0) return KRB_BADPASS;
    R e = { c.p + 16, c.p + 16 + n }, in;
    if (!r_next(&e, &tag, &in) || (tag != 0x79 && tag != 0x7A) || !r_get(in, 0x30, &in) || !dig(in, &x, 0xA2, 2, 0) || r_num(x) != nonce)
        return fail("Odpověď řadiče domény nepatří k našemu požadavku");
    if (!dig(in, &x, 0xA0, 0x30, 0xA0, 2, 0)) return fail("V odpovědi řadiče domény chybí klíč");
    t->key.type = r_num(x);
    if (!dig(in, &x, 0xA0, 0x30, 0xA1, 4, 0) || x.end - x.p != (t->key.type == 18 ? 32 : t->key.type == 17 ? 16 : -1)) return fail("Řadič domény použil neznámou šifru");
    memcpy(t->key.k, x.p, t->key.len = x.end - x.p);
    return 0;
}

int krb_login(u32 dc, const char *realm, const char *user, const char *pw, Ticket *t)
{
    static u8 bd[1024];
    u8 pl[64], pa[256];
    W b, w, p, e;
    R r, x;
    int type = 0;
    u32 nonce = rand32() >> 1;
    memset(t, 0, sizeof *t);
    strlcpy(t->realm, realm, sizeof t->realm);
    strlcpy(t->client, user, sizeof t->client);
    t->slen = snprintf(t->salt, sizeof t->salt, "%s%s", realm, user);
    t->iter = 4096;
    w_start(&b, bd, sizeof bd);
    body(&b, realm, user, "krbtgt", realm, nonce);
    if (b.bad) return fail("Jméno účtu nebo domény je příliš dlouhé");
    request(&w, 10, bd + b.p, b.size - b.p, 0, NULL);
    for (int round = 0; ; round++) {
        int n = exchange(dc, &w);
        if (n < 0) return n;
        r = (R){ rep, rep + n };
        if (r.p[0] == 0x6B) break;                  /* AS-REP */
        if (r.p[0] != 0x7E) return fail("Na portu 88 neodpovídá řadič domény");
        int code = refused(r);
        if (round > 2 || (code != KRB_PREAUTH && !(code == KRB_SKEW && round))) return code;
        if (dig(r, &x, 0x7E, 0x30, 0xA4, 0x18, 0)) set_clock(x);
        if (code == KRB_PREAUTH) {
            if (type) return code;                  /* uz jsme se prokazali, a zase nic */
            if (dig(r, &x, 0x7E, 0x30, 0xAC, 4, 0x30, 0)) salt_from(x, t, &type);
            if (!type) return refused((R){ (const u8 *)"\x7E\x07\x30\x05\xA6\x03\x02\x01\x0E", (const u8 *)"\x7E\x07\x30\x05\xA6\x03\x02\x01\x0E" + 9 });
            if (!t->iter || t->iter > 200000) return fail("Řadič domény chce příliš mnoho kol hesla");
            string_key(&t->own, type, pw, t->salt, t->slen, t->iter);
        }
        char now[16];
        stamp(now);
        w_start(&p, pl, sizeof pl);
        w_cnum(&p, 0xA1, 0);
        w_ctlv(&p, 0xA0, 0x18, now, 15);
        w_wrap(&p, 0x30, sizeof pl);
        w_start(&e, pa, sizeof pa);
        encrypted(&e, &t->own, 1, &p);
        request(&w, 10, bd + b.p, b.size - b.p, 2, &e);
    }
    if (!type) {                                    /* ucet bez overeni predem: sul prijde az tady */
        if (dig(r, &x, 0x6B, 0x30, 0xA2, 0x30, 0)) salt_from(x, t, &type);
        if (!type) type = 18;
        if (!t->iter || t->iter > 200000) return fail("Řadič domény chce příliš mnoho kol hesla");
        string_key(&t->own, type, pw, t->salt, t->slen, t->iter);
    }
    int code = accept(r, 0x6B, &t->own, 3, nonce, t);
    if (code > 0) fail("Nesprávné heslo");
    return code;
}

/* AP-REQ: listek a dukaz, ze zname jeho klic; sum = kontrolni soucet, sub = novy klic */
static void ap_req(W *w, const Ticket *t, u32 usage, int stype, const void *sum, int sn, const Key *sub, u32 seq, bool mutual)
{
    static u8 pl[1024];
    W p;
    char now[16];
    int m = w->p;
    stamp(now);
    w_start(&p, pl, sizeof pl);
    if (sub) {
        int k = p.p;
        w_cnum(&p, 0xA7, seq);
        k = p.p;
        w_ctlv(&p, 0xA1, 4, sub->k, sub->len);
        w_cnum(&p, 0xA0, sub->type);
        w_wrap(&p, 0x30, k);
        w_wrap(&p, 0xA6, k);
    }
    w_ctlv(&p, 0xA5, 0x18, now, 15);
    w_cnum(&p, 0xA4, rand32() % 1000000);
    int k = p.p;
    w_ctlv(&p, 0xA1, 4, sum, sn);
    w_cnum(&p, 0xA0, stype);
    w_wrap(&p, 0x30, k);
    w_wrap(&p, 0xA3, k);
    principal(&p, 0xA2, 1, t->client, NULL);
    w_ctlv(&p, 0xA1, 0x1B, t->realm, strlen(t->realm));
    w_cnum(&p, 0xA0, 5);
    w_wrap(&p, 0x30, sizeof pl);
    w_wrap(&p, 0x62, sizeof pl);

    encrypted(w, &t->key, usage, &p);
    w_wrap(w, 0xA4, m);
    k = w->p;
    w_raw(w, t->ticket, t->tlen);
    w_wrap(w, 0xA3, k);
    w_ctlv(w, 0xA2, 3, mutual ? "\0\x20\0\0\0" : "\0\0\0\0\0", 5);
    w_cnum(w, 0xA1, 14);
    w_cnum(w, 0xA0, 5);
    w_wrap(w, 0x30, m);
    w_wrap(w, 0x6E, m);
}

int krb_service(u32 dc, const Ticket *tgt, const char *service, const char *host, Ticket *t)
{
    static u8 bd[1024], pa[sizeof tgt->ticket + 2048];
    W b, p, w;
    u8 sum[12];
    u32 nonce = rand32() >> 1;
    memset(t, 0, sizeof *t);
    strlcpy(t->realm, tgt->realm, sizeof t->realm);
    strlcpy(t->client, tgt->client, sizeof t->client);
    w_start(&b, bd, sizeof bd);
    body(&b, tgt->realm, NULL, service, host, nonce);
    if (b.bad) return fail("Jméno serveru je příliš dlouhé");
    checksum(&tgt->key, 6, bd + b.p, b.size - b.p, NULL, 0, sum);
    w_start(&p, pa, sizeof pa);
    ap_req(&p, tgt, 7, tgt->key.type == 18 ? 16 : 15, sum, 12, NULL, 0, false);
    request(&w, 12, bd + b.p, b.size - b.p, 1, &p);
    int n = exchange(dc, &w);
    if (n < 0) return n;
    R r = { rep, rep + n };
    if (rep[0] != 0x6D) return rep[0] == 0x7E ? refused(r) : fail("Řadič domény poslal nesmyslnou odpověď");
    n = accept(r, 0x6D, &tgt->key, 8, nonce, t);
    return n > 0 ? fail("Odpověď řadiče domény je podvržená") : n;
}

const u8 *krb_open(const Ticket *t, const Ticket *own, const char *pw, char *client, int size, int *len)
{
    static u8 buf[sizeof t->ticket];
    R r = { t->ticket, t->ticket + t->tlen }, x, c, e, ad;
    Key k = own->own;
    int tag, n;
    if (!dig(r, &x, 0x61, 0x30, 0xA3, 0x30, 0xA0, 2, 0) || !dig(r, &c, 0x61, 0x30, 0xA3, 0x30, 0xA2, 4, 0)) return NULL;
    int type = r_num(x);
    if (type != 17 && type != 18) { fail("Řadič pro tenhle počítač používá zastaralou šifru %s. Připojte ho účtem správce domény", type == 23 ? "RC4" : "DES"); return NULL; }
    if (type != k.type) string_key(&k, type, pw, own->salt, own->slen, own->iter);
    memcpy(buf, c.p, n = c.end - c.p);
    fail("Totožnost řadiče domény se nepodařilo ověřit");
    if ((n = unseal(&k, 2, buf, n)) < 0) return NULL;
    e = (R){ buf + 16, buf + 16 + n };
    if (!dig(e, &e, 0x63, 0x30, 0) || !dig(e, &x, 0xA3, 0x30, 0xA1, 0x30, 0x1B, 0)) return NULL;
    r_str(x, client, size);
    if (!dig(e, &x, 0xA2, 0x1B, 0) || x.end - x.p != (int)strlen(t->realm) || memcmp(x.p, t->realm, x.end - x.p)) return NULL;
    fail("V lístku od řadiče domény chybí skupiny uživatele");
    if (!dig(e, &ad, 0xAA, 0x30, 0)) return NULL;
    while (r_next(&ad, &tag, &c)) {                 /* AD-IF-RELEVANT, uvnitr je AD-WIN2K-PAC */
        if (!dig(c, &x, 0xA0, 2, 0) || r_num(x) != 1 || !dig(c, &x, 0xA1, 4, 0x30, 0)) continue;
        R in;
        while (r_next(&x, &tag, &in)) {
            R v;
            if (dig(in, &v, 0xA0, 2, 0) && r_num(v) == 128 && dig(in, &v, 0xA1, 4, 0)) { *len = v.end - v.p; return v.p; }
        }
    }
    return NULL;
}

/* ---- LDAP ---- */
static struct { Key key; bool sub, on; u32 seq, peer; int id, n, used; } L;
static u8 lb[65536 * 2];                            /* rozsifrovane, jeste neprectene zpravy */
static u8 frame[65536 * 2];

static void gss_head(u8 *h, u8 flags, int ec, u32 seq)
{
    memset(h, 0, 16);
    h[0] = 5; h[1] = 4; h[2] = flags; h[3] = 0xFF;
    h[4] = ec >> 8; h[5] = ec;
    pb32(h + 12, seq);
}

static int gss_wrap(const u8 *d, int n, bool conf, u8 *out)
{
    u8 f = L.sub ? 4 : 0, h[16];
    if (conf) {
        gss_head(out, f | 2, 0, L.seq++);
        memmove(work + 16, d, n);                   /* seal() si dela misto pred textem */
        memcpy(work + 16 + n, out, 16);
        return 16 + seal(&L.key, 24, work + 16, n + 16, out + 16);
    }
    gss_head(h, f, 0, L.seq);
    memmove(out + 16, d, n);
    checksum(&L.key, 24, out + 16, n, h, 16, out + 16 + n);
    gss_head(out, f, 12, L.seq++);
    return n + 28;
}

static int gss_unwrap(u8 *t, int n, bool conf, u8 **text)     /* delka, -1 = podvrzene */
{
    if (n < 28 || t[0] != 5 || t[1] != 4 || !(t[2] & 1) || !(t[2] & 2) != !conf || !(t[2] & 4) != !L.sub) return -1;
    int ec = t[4] << 8 | t[5], rrc = t[6] << 8 | t[7];
    if (be32(t + 8) || be32(t + 12) != L.peer) return -1;       /* preskocena nebo zopakovana zprava */
    L.peer++;
    u8 *d = t + 16;
    n -= 16;
    if (rrc %= n) {
        if (n > (int)sizeof work) return -1;
        memcpy(work, d, rrc);
        memmove(d, d + rrc, n - rrc);
        memcpy(d + n - rrc, work, rrc);
    }
    t[6] = t[7] = 0;
    if (conf) {
        n = unseal(&L.key, 22, d, n) - 16 - ec;
        if (n < 0 || memcmp(d + 16 + n + ec, t, 16)) return -1;
        *text = d + 16;
        return n;
    }
    u8 sum[12];
    n -= 12;
    t[4] = t[5] = 0;
    if (ec != 12 || n < 0) return -1;
    checksum(&L.key, 22, d, n, t, 16, sum);
    *text = d;
    return memcmp(sum, d + n, 12) ? -1 : n;
}

W *ldap_new(int *mark)
{
    static W w;
    w_start(&w, msg, sizeof msg - 1024);
    *mark = w.p;
    return &w;
}

static int more(void)                               /* dalsi kus odpovedi do lb */
{
    if (!L.on) {
        int r = L.n < (int)sizeof lb ? tcp_recv(lb + L.n, sizeof lb - L.n) : -1;
        if (r <= 0) return r ? r : fail("Server LDAP ukončil spojení");
        L.n += r;
        return 0;
    }
    u8 h[4], *t;
    int r = get(h, 4);
    if (r) return r;
    u32 n = be32(h);
    if (n > sizeof frame) return fail("Server LDAP poslal příliš dlouhou zprávu");
    if ((r = get(frame, n))) return r;
    if ((r = gss_unwrap(frame, n, true, &t)) < 0) return fail("Zpráva od serveru LDAP je podvržená nebo poškozená");
    if (L.n + r > (int)sizeof lb) return fail("Server LDAP poslal příliš dlouhou zprávu");
    memcpy(lb + L.n, t, r);
    L.n += r;
    return 0;
}

static int receive(int *op, R *in)                  /* jedna zprava, plati do dalsiho volani */
{
    if (L.used) { memmove(lb, lb + L.used, L.n - L.used); L.n -= L.used; L.used = 0; }
    for (;;) {
        R r = { lb, lb + L.n }, m, x;
        int tag;
        if (L.n && r_next(&r, &tag, &m)) {
            L.used = r.p - lb;
            if (tag != 0x30 || !r_next(&m, &tag, &x) || tag != 2 || (int)r_num(x) != L.id || !r_next(&m, op, in))
                return fail("Server LDAP poslal nesmyslnou odpověď");
            return 0;
        }
        int e = more();
        if (e) return e;
    }
}

static int transmit(W *w, int op, int mark)
{
    static u8 out[sizeof msg + 128];
    w_wrap(w, op, mark);
    w_num(w, 2, ++L.id);
    w_wrap(w, 0x30, mark);
    if (w->bad) return fail("Požadavek na LDAP je příliš dlouhý");
    int n = mark - w->p, r;
    if (!L.on) return (r = tcp_send(w->b + w->p, n)) < 0 ? r : 0;
    n = gss_wrap(w->b + w->p, n, true, out + 4);
    pb32(out, n);
    return (r = tcp_send(out, n + 4)) < 0 ? r : 0;
}

static int result(R in)
{
    R x, d = { 0 };
    char t[100] = "";
    int tag;
    if (!r_next(&in, &tag, &x) || tag != 10) return fail("Server LDAP poslal nesmyslnou odpověď");
    int code = r_num(x);
    if (r_next(&in, &tag, &d) && r_next(&in, &tag, &d)) krb_852(d, t, sizeof t);
    if (code) fail(code == 50 ? "Na tohle nemá účet v doméně oprávnění" : code == 19 ? "Heslo nesplňuje pravidla domény (délka, složitost, stáří nebo opakování)"
                   : code == 68 ? "V doméně už takový účet je" : code == 32 ? "V doméně to není" : "LDAP: chyba %d %s", code, t);
    return code;
}

int ldap_call(W *w, int op, int mark)
{
    int got, r;
    R in;
    if ((r = transmit(w, op, mark)) || (r = receive(&got, &in))) return r;
    return result(in);
}

static int bind(const u8 *tok, int n, R *back)      /* jeden krok SASL; back = odpoved serveru */
{
    int m, op, r;
    W *w = ldap_new(&m);
    w_tlv(w, 4, tok, n);
    w_text(w, 4, "GSSAPI");
    w_wrap(w, 0xA3, m);
    w_tlv(w, 4, "", 0);
    w_num(w, 2, 3);
    R in;
    if ((r = transmit(w, 0x60, m)) || (r = receive(&op, &in))) return r;
    if (op != 0x61) return fail("Server LDAP poslal nesmyslnou odpověď");
    if (!r_get(in, 0x87, back)) *back = (R){ 0 };
    return result(in);
}

void ldap_close(void)
{
    int m;
    W *w = ldap_new(&m);
    if (L.on) transmit(w, 0x42, m);                 /* unbind */
    tcp_close();
    memset(&L, 0, sizeof L);
}

int ldap_open(u32 dc, const Ticket *t)
{
    static const u8 oid[] = { 6, 9, 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x12, 1, 2, 2 };
    static u8 tok[sizeof t->ticket + 2048];
    u8 sum[24] = { 16 }, *text;
    W w;
    R b, x;
    int r = tcp_connect(dc, 389), n;
    if (r) return r;
    memset(&L, 0, sizeof L);
    L.key.type = 18;
    L.key.len = 32;
    random(L.key.k, 32);
    L.seq = rand32() >> 2;
    sum[20] = 0x3E;                                 /* vzajemne overeni, poradi, podpis, sifrovani */
    w_start(&w, tok, sizeof tok);
    ap_req(&w, t, 11, 0x8003, sum, 24, &L.key, L.seq, true);
    w_raw(&w, "\1\0", 2);
    w_raw(&w, oid, sizeof oid);
    w_wrap(&w, 0x60, sizeof tok);
    if (w.bad) { r = fail("Lístek pro LDAP je příliš dlouhý"); goto bad; }
    if ((r = bind(tok + w.p, sizeof tok - w.p, &b)) != 14) { if (r >= 0) r = fail("Server LDAP odmítl přihlášení (kód %d)", r); goto bad; }

    r = fail("Server LDAP se neprokázal, může být podvržený");
    if (!r_get(b, 0x60, &x) || x.end - x.p < 14 || memcmp(x.p, oid, sizeof oid) || x.p[11] != 2 || x.p[12]) goto bad;
    x.p += 13;
    if (!dig(x, &x, 0x6F, 0x30, 0xA2, 0x30, 0xA2, 4, 0) || (n = unseal(&t->key, 12, (u8 *)x.p, x.end - x.p)) < 0) goto bad;
    x = (R){ x.p + 16, x.p + 16 + n };
    if (!dig(x, &x, 0x7B, 0x30, 0)) goto bad;
    R v;
    if (dig(x, &v, 0xA3, 2, 0)) L.peer = r_num(v);
    if (dig(x, &v, 0xA2, 0x30, 0xA1, 4, 0)) {       /* server si zvolil vlastni klic */
        R ty;
        if (!dig(x, &ty, 0xA2, 0x30, 0xA0, 2, 0) || v.end - v.p != (r_num(ty) == 18 ? 32 : r_num(ty) == 17 ? 16 : -1)) goto bad;
        L.key.type = r_num(ty);
        memcpy(L.key.k, v.p, L.key.len = v.end - v.p);
        L.sub = true;
    }
    if ((n = bind(NULL, 0, &b)) != 14) { r = n < 0 ? n : fail("Server LDAP odmítl přihlášení (kód %d)", n); goto bad; }
    r = fail("Server LDAP se neprokázal, může být podvržený");
    if (gss_unwrap((u8 *)b.p, b.end - b.p, false, &text) != 4) goto bad;
    if (!(text[0] & 4)) { r = fail("Server LDAP neumí šifrované spojení"); goto bad; }
    n = gss_wrap((const u8 *)"\4\1\0\0", 4, false, tok);          /* sifrovat, zpravy nejvys 64 KB */
    if ((r = bind(tok, n, &b))) { if (r > 0) r = fail("Server LDAP odmítl přihlášení (kód %d)", r); goto bad; }
    L.on = true;
    return 0;
bad:
    tcp_close();
    memset(&L, 0, sizeof L);
    return r;
}

void ldap_eq(W *w, const char *attr, const void *v, int n)
{
    int m = w->p;
    w_tlv(w, 4, v, n);
    w_text(w, 4, attr);
    w_wrap(w, 0xA3, m);
}

int ldap_search(W *w, int mark, const char *base, int scope, const char *const *attrs, void (*each)(const char *, R))
{
    static u8 filter[8192];
    int fn = mark - w->p, op, r, n = 0;
    R in, dn, at;
    if (w->bad || fn > (int)sizeof filter) return fail("Požadavek na LDAP je příliš dlouhý");
    memcpy(filter, w->b + w->p, fn);
    w = ldap_new(&mark);
    while (attrs[n]) n++;
    while (n--) w_text(w, 4, attrs[n]);
    w_wrap(w, 0x30, mark);
    w_raw(w, filter, fn);
    w_tlv(w, 1, "", 1);
    w_num(w, 2, 0);
    w_num(w, 2, 0);
    w_num(w, 10, 0);
    w_num(w, 10, scope);
    w_text(w, 4, base);
    if ((r = transmit(w, 0x63, mark))) return r;
    for (;;) {
        if ((r = receive(&op, &in))) return r;
        if (op == 0x65) return result(in);
        if (op != 0x64) continue;                   /* odkaz na jiny server */
        int t1, t2;
        char name[256];
        if (!r_next(&in, &t1, &dn) || !r_next(&in, &t2, &at)) return fail("Server LDAP poslal nesmyslnou odpověď");
        r_str(dn, name, sizeof name);
        if (each) each(name, at);
    }
}

bool ldap_attr(R at, const char *name, R *vals)
{
    int tag;
    R one, n;
    while (r_next(&at, &tag, &one)) {
        char t[64];
        if (!r_next(&one, &tag, &n)) return false;
        r_str(n, t, sizeof t);
        if (!stricmp(t, name)) return r_next(&one, &tag, vals);
    }
    return false;
}

/* ---- texty ---- */
const char *krb_utf8(const char *s, char *out, int size)
{
    int n = 0;
    for (; *s && n < size - 4; s++) n += utf8_put(*s, out + n);
    out[n] = 0;
    return out;
}

void krb_852(R r, char *out, int size)
{
    int n = 0;
    while (r.p < r.end && n < size - 1) {
        u32 u;
        int l = utf8_char(r.p, r.end - r.p, &u);
        if (!l) { l = 1; u = '?'; }
        out[n++] = u < 32 ? ' ' : uni_to_852(u);
        r.p += l;
    }
    out[n] = 0;
}
