/* HTTP/1.1 klient a TLS 1.2 (knihovna BearSSL, koreny v cacerts.inc) */
#include "kernel.h"
#include "bearssl.h"
#include "cacerts.inc"

static int fail(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(net_error, sizeof net_error, fmt, ap);
    va_end(ap);
    return E_NET;
}

/* ---- nahoda: RDRAND (je-li) + kolisani citace taktu mezi prerusenimi ---- */
static br_hmac_drbg_context drbg;
static bool seeded;

static u32 tsc(void) { u32 lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return lo ^ hi << 16; }

static void seed(void)
{
    u32 a = 1, b, c, d, pool[4];
    br_sha256_context h;
    u8 out[32];
    DateTime t;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    bool rdrand = c >> 30 & 1, has_tsc = d >> 4 & 1;
    br_sha256_init(&h);
    rtc_read(&t);
    br_sha256_update(&h, &t, sizeof t);
    br_sha256_update(&h, net.mac, 6);
    for (int i = 0; i < (rdrand ? 16 : 128); i++) {
        pool[0] = has_tsc ? tsc() : 0;
        pool[1] = usec();
        pool[2] = kbd_count;
        pool[3] = 0;
        if (rdrand) {
            u8 ok = 0;
            for (int k = 0; k < 20 && !ok; k++) __asm__ volatile("rdrand %0; setc %1" : "=r"(pool[3]), "=qm"(ok));
        } else cpu_idle();
        br_sha256_update(&h, pool, sizeof pool);
    }
    br_sha256_out(&h, out);
    br_hmac_drbg_init(&drbg, &br_sha256_vtable, out, sizeof out);
    seeded = true;
}

static void random_bytes(void *b, u32 n)
{
    u32 mix[2] = { tsc(), kbd_count };
    if (!seeded) seed();
    br_hmac_drbg_update(&drbg, mix, sizeof mix);
    br_hmac_drbg_generate(&drbg, b, n);
}

u32 rand32(void) { u32 r; random_bytes(&r, 4); return r; }

static int seeder(const br_prng_class **ctx)
{
    u8 b[48];
    random_bytes(b, sizeof b);
    (*ctx)->update(ctx, b, sizeof b);
    return 1;
}
br_prng_seeder br_prng_seeder_system(const char **name) { if (name) *name = "kalashos"; return seeder; }

/* ---- TLS ---- */
static br_ssl_client_context sc;
static br_x509_minimal_context xc;
static u8 iobuf[BR_SSL_BUFSIZE_BIDI];
static br_sslio_context ioc;
static bool tls;

static int low_read(void *c, unsigned char *b, size_t n) { (void)c; int r = tcp_recv(b, n); return r > 0 ? r : -1; }
static int low_write(void *c, const unsigned char *b, size_t n) { (void)c; int r = tcp_send(b, n); return r > 0 ? r : -1; }

/* /K: overeni certifikatu probehne, ale jeho chyba se odpusti */
static const br_x509_class *lax_vt;
static br_x509_class lax;
static unsigned lax_end(const br_x509_class **ctx) { (void)ctx; xc.vtable = &br_x509_minimal_vtable; br_x509_minimal_vtable.end_chain(&xc.vtable); xc.vtable = lax_vt; return 0; }
static const br_x509_pkey *lax_pkey(const br_x509_class *const *ctx, unsigned *u)
{
    (void)ctx;
    if (u) *u = BR_KEYTYPE_KEYX | BR_KEYTYPE_SIGN;
    return &xc.pkey;
}

static const char *tls_error(int e)
{
    switch (e) {
    case BR_ERR_X509_NOT_TRUSTED:     return "certifikát nevydala důvěryhodná autorita";
    case BR_ERR_X509_EXPIRED:         return "certifikát teď neplatí (zkontrolujte i DATE)";
    case BR_ERR_X509_BAD_SERVER_NAME: return "certifikát je pro jiný server";
    case BR_ERR_X509_BAD_SIGNATURE:   return "certifikát má neplatný podpis";
    case BR_ERR_BAD_VERSION: case BR_ERR_RECV_FATAL_ALERT + 70: return "server neumí TLS 1.2";
    case BR_ERR_RECV_FATAL_ALERT + 40: return "server odmítl nabídnuté šifry (nejspíš vyžaduje TLS 1.3)";
    }
    return NULL;
}

static int tls_fail(void)
{
    int e = br_ssl_engine_last_error(&sc.eng);
    const char *m = tls_error(e);
    if (m) return fail("Zabezpečení: %s", m);
    if (e == BR_ERR_IO || !e) { if (!net_error[0]) fail("Server spojení předčasně ukončil"); return E_NET; }
    return fail("Zabezpečení: chyba TLS %d", e);
}

static int tls_start(const char *host, bool insecure)
{
    DateTime t;
    br_ssl_client_init_full(&sc, &xc, TAs, TAs_NUM);
    rtc_read(&t);
    int y = t.year, m = t.mon;                      /* dny od 1. 1. roku 0 */
    if (m < 3) { y--; m += 12; }
    u32 days = 365 * y + y / 4 - y / 100 + y / 400 + (153 * (m - 3) + 2) / 5 + t.day - 1 + 60;
    br_x509_minimal_set_time(&xc, days, t.hour * 3600 + t.min * 60 + t.sec);
    if (insecure) {
        lax = br_x509_minimal_vtable;
        lax.end_chain = lax_end;
        lax.get_pkey = lax_pkey;
        lax_vt = xc.vtable = &lax;
    }
    br_ssl_engine_set_buffer(&sc.eng, iobuf, sizeof iobuf, 1);
    net_error[0] = 0;
    if (!br_ssl_client_reset(&sc, host, 0)) return tls_fail();
    br_sslio_init(&ioc, &sc.eng, low_read, NULL, low_write, NULL);
    return br_sslio_flush(&ioc) < 0 ? tls_fail() : E_OK;
}

static int io_write(const void *b, int n)
{
    if (!tls) return tcp_send(b, n);
    return br_sslio_write_all(&ioc, b, n) < 0 || br_sslio_flush(&ioc) < 0 ? tls_fail() : n;
}

static int io_read(void *b, int max)                /* 0 = radny konec */
{
    if (!tls) return tcp_recv(b, max);
    int r = br_sslio_read(&ioc, b, max);
    if (r > 0) return r;
    return br_ssl_engine_last_error(&sc.eng) == BR_ERR_OK ? 0 : tls_fail();
}

static void io_close(void)
{
    if (tls && br_ssl_engine_current_state(&sc.eng) != BR_SSL_CLOSED) {
        br_ssl_engine_close(&sc.eng);               /* poslat close_notify, na odpoved necekat */
        size_t n;
        u8 *p;
        while ((p = br_ssl_engine_sendrec_buf(&sc.eng, &n))) {
            if (tcp_send(p, n) < 0) break;
            br_ssl_engine_sendrec_ack(&sc.eng, n);
        }
    }
    tcp_close();
}

/* ---- cteni s bufferem ---- */
static u8  rb[8192];
static int rpos, rlen;

static int fill(void)
{
    int r = io_read(rb, sizeof rb);
    rpos = 0;
    rlen = r > 0 ? r : 0;
    return r;
}

static int read_line(char *out, int size)           /* delka, < 0 chyba */
{
    int n = 0;
    for (;;) {
        if (rpos == rlen) { int r = fill(); if (r < 0) return r; if (!r) return fail("Server spojení předčasně ukončil"); }
        char c = rb[rpos++];
        if (c == '\n') break;
        if (n < size - 1) out[n++] = c;             /* prilis dlouhou hlavicku oriznout */
    }
    if (n && out[n - 1] == '\r') n--;
    out[n] = 0;
    return n;
}

/* ---- URL ---- */
typedef struct { bool tls; char host[128]; u16 port; char path[1024]; } Url;

static int parse_url(const char *s, Url *u, const Url *base)
{
    for (const char *p = s; *p; p++)
        if ((u8)*p <= ' ' || (u8)*p >= 127) return fail("V adrese nesmí být mezery ani diakritika (použijte %%20 apod.)");
    if (base && s[0] == '/' && s[1] != '/') { *u = *base; strlcpy(u->path, s, sizeof u->path); goto path; }
    if (base && !(s[0] == '/' && s[1] == '/') && !strchr(s, ':')) {     /* relativni k adresari */
        *u = *base;
        int n = 0;
        for (int i = 0; u->path[i] && u->path[i] != '?'; i++) if (u->path[i] == '/') n = i + 1;
        strlcpy(u->path + n, s, sizeof u->path - n);
        goto path;
    }
    if (base && s[0] == '/') { u->tls = base->tls; s += 2; }
    else {
        char sch[9];
        strlcpy(sch, s, sizeof sch);
        for (char *p = sch; *p; p++) *p = tolow(*p);
        if (!strncmp(sch, "https://", 8)) { u->tls = true; s += 8; }
        else if (!strncmp(sch, "http://", 7)) { u->tls = false; s += 7; }
        else if (strchr(s, ':') && strncmp(strchr(s, ':'), "://", 3) == 0) return fail("Umím jen http:// a https://");
        else u->tls = false;                        /* "example.com/x" */
    }
    int n = 0;
    while (*s && *s != '/' && *s != ':' && *s != '?' && *s != '#') {
        if (*s == '@' || n >= (int)sizeof u->host - 1) return fail("Neplatná adresa serveru");
        u->host[n++] = tolow(*s++);
    }
    u->host[n] = 0;
    if (!n) return fail("V adrese chybí jméno serveru");
    u->port = u->tls ? 443 : 80;
    if (*s == ':') {
        s++;
        int p = parse_int(&s);
        if (p < 1 || p > 65535 || (*s && *s != '/' && *s != '?' && *s != '#')) return fail("Neplatný port");
        u->port = p;
    }
    if (strlen(s) >= sizeof u->path - 1) return fail("Adresa je příliš dlouhá");
    snprintf(u->path, sizeof u->path, "%s%s", *s == '/' ? "" : "/", s);
path:;
    char *h = strchr(u->path, '#');
    if (h) *h = 0;
    if (!u->path[0]) strlcpy(u->path, "/", sizeof u->path);
    return E_OK;
}

/* ---- pozadavek ---- */
static const char *header(const char *line, const char *name)
{
    int i = 0;
    for (; name[i]; i++) if (tolow(line[i]) != (u8)name[i]) return NULL;
    if (line[i] != ':') return NULL;
    for (i++; line[i] == ' '; i++) { }
    return line + i;
}

static int deliver(HttpReq *q, int max)             /* preda nejvys max bajtu; 0 = konec spojeni */
{
    if (rpos == rlen) { int r = fill(); if (r <= 0) return r; }
    int n = rlen - rpos;
    if (n > max) n = max;
    int r = q->sink(q, rb + rpos, n);
    if (r) return r;
    rpos += n;
    q->received += n;
    return n;
}

static int once(HttpReq *q, const Url *u, bool post, char *location, int locsize)
{
    static char line[2048], req[2048];
    u32 ip;
    char port[8] = "";
    int r = net_resolve(u->host, &ip);
    if (r || (r = tcp_connect(ip, u->port))) return r;
    tls = u->tls;
    rpos = rlen = 0;
    if (tls && (r = tls_start(u->host, q->insecure))) return r;
    if (u->port != (u->tls ? 443 : 80)) snprintf(port, sizeof port, ":%u", u->port);
    int n = snprintf(req, sizeof req, "%s %s HTTP/1.1\r\nHost: %s%s\r\nUser-Agent: " OS_NAME "/" OS_VER "\r\nAccept: */*\r\n"
                     "Accept-Encoding: identity\r\nConnection: close\r\n", post ? "POST" : "GET", u->path, u->host, port);
    if (post) n += snprintf(req + n, sizeof req - n, "Content-Type: %.80s\r\nContent-Length: %d\r\n", q->type, q->blen);
    n += snprintf(req + n, sizeof req - n, "\r\n");
    if (n >= (int)sizeof req) return fail("Adresa je příliš dlouhá");
    if ((r = io_write(req, n)) < 0) return r;
    if (post && q->blen && (r = io_write(q->body, q->blen)) < 0) return r;

    int status;
    bool chunked;
    do {                                            /* 100 Continue preskocit */
        if ((r = read_line(line, sizeof line)) < 0) return r;
        const char *p = line + 9;
        if (strncmp(line, "HTTP/1.", 7) || r < 12 || (status = parse_int(&p)) < 100) return fail("Server neodpověděl protokolem HTTP");
        chunked = false;
        q->length = -1;
        location[0] = 0;
        for (int i = 0;; i++) {
            const char *v;
            if ((r = read_line(line, sizeof line)) < 0) return r;
            if (!r) break;
            if (i > 200) return fail("Příliš mnoho hlaviček");
            if ((v = header(line, "content-length"))) {
                u32 len = 0;
                for (; isdig(*v); v++) { if (len > 200000000) return fail("Soubor je příliš velký"); len = len * 10 + *v - '0'; }
                q->length = len;
            } else if ((v = header(line, "transfer-encoding"))) chunked = tolow(v[0]) == 'c';
            else if ((v = header(line, "location"))) strlcpy(location, v, locsize);
        }
    } while (status < 200);
    if (location[0] && (status == 301 || status == 302 || status == 303 || status == 307 || status == 308)) return status;
    location[0] = 0;
    if (status == 204 || status == 304) return status;
    if (chunked) {
        q->length = -1;
        for (;;) {
            u32 left = 0;
            int i = 0;
            if ((r = read_line(line, sizeof line)) < 0) return r;
            for (; (isdig(line[i]) || (toup(line[i]) >= 'A' && toup(line[i]) <= 'F')) && i < 7; i++)
                left = left * 16 + (isdig(line[i]) ? line[i] - '0' : toup(line[i]) - 'A' + 10);
            if (!i) return fail("Poškozená odpověď serveru");
            if (!left) return status;
            while (left) {
                if ((r = deliver(q, left)) < 0) return r;
                if (!r) return fail("Server spojení předčasně ukončil");
                left -= r;
            }
            if ((r = read_line(line, sizeof line)) < 0) return r;
        }
    }
    while (q->length < 0 || q->received < q->length) {
        r = deliver(q, q->length < 0 ? (int)sizeof rb : q->length - q->received);
        if (r < 0) return r;
        if (!r) {
            if (q->length < 0) return status;
            return fail("Staženo jen %d z %d bajtů, server skončil dřív", q->received, q->length);
        }
    }
    return status;
}

int http_request(HttpReq *q)                        /* stavovy kod HTTP, nebo chyba < 0 */
{
    static Url u, next;
    static char location[1024];
    static bool busy;
    bool post = q->body != NULL;
    if (busy) return fail("Jiné stahování už běží");
    int r = parse_url(q->url, &u, NULL);
    if (r) return r;
    busy = true;
    for (int hops = 0;; hops++) {
        net_error[0] = 0;
        q->received = 0;
        r = once(q, &u, post, location, sizeof location);
        io_close();
        if (r < 0 || !location[0]) break;
        if (hops == 8) { r = fail("Příliš mnoho přesměrování"); break; }
        if (r != 307 && r != 308) post = false;
        int status = r;
        if ((r = parse_url(location, &next, &u))) break;
        if (u.tls && !next.tls) { r = fail("Server přesměroval z https na nezabezpečené http (%d)", status); break; }
        u = next;
    }
    busy = false;
    return r;
}

/* ---- stazeni do souboru ---- */
#define DLBUF (128 * 1024)
static u8 dl[DLBUF];
typedef struct { HttpReq q; int n; char tmp[PATHMAX]; bool show; u32 last, start; } Download;

static int dl_flush(Download *d)
{
    int r = d->n ? fs_append(d->tmp, dl, d->n) : E_OK;
    d->n = 0;
    if (r) fail("Nelze zapsat na disk: %s", fs_error(r));
    return r ? E_NET : E_OK;
}

static int dl_sink(HttpReq *q, const u8 *b, int n)
{
    Download *d = (Download *)q;
    if (d->n + n > DLBUF) { int r = dl_flush(d); if (r) return r; }
    memcpy(dl + d->n, b, n);
    d->n += n;
    if (d->show && ticks - d->last >= 10) {
        char s[80], num[16];
        d->last = ticks;
        if (q->length > 0) {
            int pct = q->length > 1000000 ? q->received / (q->length / 100) : q->received * 100 / q->length;
            int k = snprintf(s, sizeof s, " %3d %% [", pct);
            for (int i = 0; i < 30; i++) s[k++] = i < pct * 30 / 100 ? 0xDB : 0xB0;
            snprintf(s + k, sizeof s - k, "] %s KB   ", fmt_num(q->received / 1024, num));
        } else snprintf(s, sizeof s, " Staženo %s KB   ", fmt_num(q->received / 1024, num));
        v_text(term_left + term_x, term_y, s, (term_base & 0xF0) | 0x0A, BL_NONE);
    }
    return 0;
}

/* vraci pocet bajtu, chyba < 0; puvodni soubor se nahradi az po uspechu */
int http_download(const char *url, const char *path, bool insecure, bool show)
{
    static Download d;
    char abs[PATHMAX];
    Ent e;
    int r = fs_abspath(path, abs);
    if (r) return fail("%s: %s", path, fs_error(r));
    if (fs_stat(abs, &e) == E_OK && (e.attr & (A_DIR | A_RO))) return fail("%s nelze přepsat", path);
    memset(&d, 0, sizeof d);
    strlcpy(d.tmp, abs, sizeof d.tmp);
    int k = strlen(d.tmp);
    while (k && d.tmp[k - 1] != '\\') k--;
    strlcpy(d.tmp + k, "$STAHUJI.TMP", sizeof d.tmp - k);
    if ((r = fs_write(d.tmp, "", 0))) return fail("Nelze zapsat na disk: %s", fs_error(r));
    d.q.url = url;
    d.q.insecure = insecure;
    d.q.sink = dl_sink;
    d.show = show;
    r = http_request(&d.q);
    if (show) v_fill(term_left + term_x, term_y, term_cols - term_x, 1, ' ', term_base);
    if (r >= 0) { int f = dl_flush(&d); if (f) r = f; }
    if (r >= 400) r = fail("Server vrátil chybu %d%s", r, r == 404 ? " (stránka neexistuje)" : "");
    if (r >= 0) {
        fs_delete(abs);
        r = fs_rename(d.tmp, abs);
        if (r) r = fail("Nelze zapsat na disk: %s", fs_error(r));
    }
    if (r < 0) { fs_delete(d.tmp); return r; }
    log_event("AUDIT", "staženo %.70s do C:%s", url, abs);
    return d.q.received;
}
