/* HTTP server na pozadi (prikaz SERVE): slozka nebo jeden soubor. Nahravat jde, jen kdyz je
 * nastavene heslo: PUT s hlavickou X-Heslo (vlastni hlavicku cizi stranka bez svoleni neposle).
 * Do stranek HTML pripise skript, ktery se pta na cislo zmeny; jakmile se nektery
 * z uz odeslanych souboru zmeni, cislo stoupne a prohlizec stranku nacte znovu.
 * Vse bezi z net_poll(), takze nic z toho nesmi cekat. */
#include "kernel.h"

enum { W_FREE, W_REQ, W_BODY, W_SEND, W_CLOSE };
typedef struct {
    int phase;
    char line[1024];                                /* prvni radek pozadavku */
    int ll;
    bool line_done, head, conv, live;
    int eoh;                                        /* kolik znaku z \r\n\r\n uz prislo */
    char out[1600];                                 /* hlavicka a kratke telo */
    int olen, opos;
    char path[PATHMAX];                             /* posilany soubor */
    u32 sig, off;
    Ent e;
    int mlen, mpos;                                 /* telo z page[] */
    int tpos;                                       /* pripsany skript */
    u32 since, gen;                                 /* gen = cislo zmeny v dobe odeslani stranky */
    char hl[200], pass[100];                        /* rozectena hlavicka; X-Heslo */
    int hn;
    u32 blen;                                       /* delka tela pozadavku, NOLEN = neuvedena */
    bool over, expect;
} Web;
#define NOLEN 0xFFFFFFFF
static Web w[NSRV];

static char root[PATHMAX], secret[PATHMAX];
static struct { int owner; u32 got; int n; char to[PATHMAX], tmp[PATHMAX]; } up = { .owner = -1 };     /* jedno nahravani naraz */
static u8  upbuf[65536];
static int bad_pass;                                /* spatnych hesel v rade */
static u32 bad_at;
static Cred who;                                    /* cizimi pravy nez spoustejiciho se nic neposle */
static bool as_system;
static bool running, single, reload, listing;
static u16  port;
static u32  gen;                                    /* cislo zmeny */

static struct { char path[PATHMAX]; u32 sig; } seen[128];   /* co uz si prohlizec vzal */
static int nseen;

typedef struct { DateTime t; int status; char path[60]; } Hit;
static Hit hits[64];
static u32 nhits;

static char page[96 * 1024];                        /* vypis slozky */
static int  page_owner = -1;

#define LIVE_URL "/__kalash/zmeny"
#define UP_URL   "/__kalash/nahrat"
static char script[640];                            /* misto ######## prijde cislo zmeny */
static int  script_len, script_gen;

/* ---- zmeny souboru ---- */
static u32 mix(u32 h, u32 v) { return (h ^ v) * 16777619u; }

static u32 signature(const char *path)              /* 0 = neexistuje */
{
    Ent e;
    Dir d;
    if (fs_stat(path, &e)) return 0;
    u32 h = mix(mix(mix(2166136261u, e.size), e.clus), (u32)e.date << 16 | e.time);
    if ((e.attr & A_DIR) && !fs_opendir(path, &d))
        while (fs_next(&d, &e)) {
            for (const char *p = e.name; *p; p++) h = mix(h, *p);
            h = mix(h, e.attr & A_DIR ? 1 : e.size);
        }
    return h | 1;
}

static void watch(const char *path, u32 sig)
{
    int i = 0;
    while (i < nseen && strcmp(seen[i].path, path)) i++;
    if (i == 128) return;
    if (i == nseen) { nseen++; strlcpy(seen[i].path, path, PATHMAX); seen[i].sig = sig; }
}

static void check_changes(bool now)
{
    static u32 last;
    if (!now && ticks - last < 30) return;
    last = ticks;
    for (int i = 0; i < nseen; i++) {
        u32 s = signature(seen[i].path);
        if (s == seen[i].sig) continue;
        seen[i].sig = s;
        gen++;
    }
}

/* ---- typy souboru ---- */
static const char *mime(const char *name, bool *text)
{
    static const struct { const char *ext, *type; bool text; } t[] = {
        { "HTM", "text/html", true }, { "CSS", "text/css", true }, { "JS", "text/javascript", true }, { "MJS", "text/javascript", true },
        { "JSN", "application/json", true }, { "JSO", "application/json", true }, { "SVG", "image/svg+xml", true },
        { "XML", "text/xml", true }, { "CSV", "text/csv", true }, { "TXT", "text/plain", true }, { "MD", "text/plain", true },
        { "KS", "text/plain", true }, { "BAT", "text/plain", true }, { "LOG", "text/plain", true }, { "PNG", "image/png", false },
        { "JPG", "image/jpeg", false }, { "JPE", "image/jpeg", false }, { "GIF", "image/gif", false }, { "WEB", "image/webp", false },
        { "ICO", "image/x-icon", false }, { "PDF", "application/pdf", false }, { "WOF", "font/woff2", false }, { "TTF", "font/ttf", false },
        { "MP3", "audio/mpeg", false }, { "WAV", "audio/wav", false }, { "MP4", "video/mp4", false } };
    const char *x = strchr(name, '.');
    *text = false;
    for (unsigned i = 0; x && i < sizeof t / sizeof *t; i++) if (!strcmp(x + 1, t[i].ext)) { *text = t[i].text; return t[i].type; }
    return "application/octet-stream";
}

/* Editor uklada CP852, z internetu prijde UTF-8: poznat a pripadne za chodu prevest. */
static void text_scan(const Ent *e, bool *conv, u32 *len)
{
    static u8 b[4096];
    u32 total = 0;
    int need = 0;
    bool utf = true;
    char o[3];
    for (u32 off = 0; off < e->size; off += sizeof b) {
        int n = fs_read(e, off, b, sizeof b);
        if (n <= 0) break;
        for (int i = 0; i < n; i++) {
            u8 c = b[i];
            total += utf8_put(c, o);
            if (need) { if ((c & 0xC0) != 0x80) utf = false; need--; }
            else if (c >= 0xF0) need = 3;
            else if (c >= 0xE0) need = 2;
            else if (c >= 0xC2) need = 1;
            else if (c >= 0x80) utf = false;
            if (need && !utf) need = 0;
        }
    }
    *conv = !utf || need;
    *len = *conv ? total : e->size;
}

/* ---- odpovedi ---- */
static const char *reason(int s)
{
    return s == 200 ? "OK" : s == 204 ? "No Content" : s == 301 ? "Moved Permanently" : s == 400 ? "Bad Request" : s == 403 ? "Forbidden"
         : s == 201 ? "Created" : s == 409 ? "Conflict" : s == 429 ? "Too Many Requests" : s == 507 ? "Insufficient Storage" : s == 411 ? "Length Required"
         : s == 404 ? "Not Found" : s == 405 ? "Method Not Allowed" : s == 503 ? "Service Unavailable" : "Error";
}

static void copy_script(const Web *c, char *o, int from, int n)
{
    char g[9];
    snprintf(g, sizeof g, "%08X", c->gen);
    memcpy(o, script + from, n);
    for (int i = 0; i < 8; i++) if (script_gen + i >= from && script_gen + i < from + n) o[script_gen + i - from] = g[i];
}

static void header(Web *c, int status, const char *type, u32 len, const char *extra)
{
    c->olen = snprintf(c->out, sizeof c->out, "HTTP/1.1 %d %s\r\nServer: " OS_NAME "/" OS_VER "\r\nContent-Type: %s\r\nContent-Length: %u\r\n"
                       "Cache-Control: no-store\r\nConnection: close\r\n%s\r\n", status, reason(status), type, len, extra);
    c->opos = 0;
    c->phase = W_SEND;
}

static void hit(const char *path, int status)
{
    Hit *h = &hits[nhits++ % 64];
    rtc_read(&h->t);
    h->status = status;
    strlcpy(h->path, path, sizeof h->path);
}

static void small(Web *c, int status, const char *msg)      /* kratka zprava */
{
    char b[1200], text[200];
    int m = 0;
    for (; *msg && m < (int)sizeof text - 4; msg++) m += utf8_put(*msg, text + m);
    text[m] = 0;
    int n = snprintf(b, sizeof b - sizeof script, "<!doctype html><meta charset=utf-8><title>%d</title><body style=\"font:16px system-ui;background:#0c101c;"
                     "color:#e8ecf4;display:grid;place-content:center;height:90vh;text-align:center\"><h1>%d</h1><p>%s</p>", status, status, text);
    if (c->live) { copy_script(c, b + n, 0, script_len); n += script_len; }
    header(c, status, "text/html; charset=utf-8", n, "");
    if (!c->head) { memcpy(c->out + c->olen, b, n); c->olen += n; }
}

/* ---- adresa -> soubor ---- */
static int hexd(u8 c) { c = toup(c); return isdig(c) ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

/* Cast adresy zkrati na nazev 8.3 (index.html -> INDEX.HTM, jquery.min.js -> JQUERY.JS). */
static bool short_name(const char *s, int n, char *out)
{
    int dot = -1, k = 0;
    if (n == 2 && s[0] == '.' && s[1] == '.') return false;
    for (int i = 0; i < n; i++) if (s[i] == '.') dot = i;
    for (int i = 0; i < n && s[i] != '.' && k < 8; i++) if (s[i] != ' ') out[k++] = s[i];
    if (!k) return false;
    if (dot >= 0 && dot + 1 < n) {
        out[k++] = '.';
        for (int i = dot + 1, e = 0; i < n && e < 3; i++, e++) out[k++] = s[i];
    }
    out[k] = 0;
    return true;
}

static bool in_system(const char *abs)
{
    if (abs[1] && abs[2] == ':') abs += 3;
    return !strncmp(abs, "\\SYSTEM", 7) && (!abs[7] || abs[7] == '\\');
}

/* "%C5%BE" a UTF-8 -> CP852; -1 = nesmysl */
static int decode(const char *url, char *t, int size)
{
    static u8 raw[1024];
    int n = 0, k = 0;
    for (; *url && *url != '?' && *url != '#' && n < (int)sizeof raw - 1; url++) {
        if (*url == '%' && hexd(url[1]) >= 0 && hexd(url[2]) >= 0) { raw[n++] = hexd(url[1]) << 4 | hexd(url[2]); url += 2; }
        else raw[n++] = *url;
    }
    for (int i = 0, l; i < n && k < size - 1; i += l) {
        u32 u;
        l = utf8_char(raw + i, n - i, &u);
        if (!l || u < 32) return -1;
        t[k++] = uni_to_852(u);
    }
    t[k] = 0;
    return k;
}

/* vraci 0 a absolutni cestu, nebo stavovy kod */
static int map_url(const char *url, char *abs)
{
    static char t[1024];
    int k = decode(url, t, sizeof t);
    if (k < 0 || strchr(t, '\\') || strchr(t, ':')) return 400;
    char p[PATHMAX * 2];
    int o = strlen(strcmp(root, "\\") ? root : "");
    memcpy(p, root, o);
    for (int i = 0; i < k;) {
        int j = i;
        while (j < k && t[j] != '/') j++;
        if (j > i && !(j == i + 1 && t[i] == '.')) {
            char name[16];
            if (!short_name(t + i, j - i, name)) return 403;
            if (o + (int)strlen(name) + 2 > PATHMAX) return 404;
            o += snprintf(p + o, sizeof p - o, "\\%s", name);
        }
        i = j + 1;
    }
    p[o] = 0;
    if (single) { if (k > 1) return 404; strlcpy(abs, root, PATHMAX); return 0; }
    if (fs_abspath(o ? p : "\\", abs)) return 404;
    return in_system(abs) ? 403 : 0;
}

/* ---- vypis slozky ---- */
static int esc(char *o, int room, const char *s, bool url)
{
    int n = 0;
    for (; *s && n + 12 < room; s++) {
        char u[3];
        int k = utf8_put(*s, u);
        for (int i = 0; i < k; i++) {
            u8 c = u[i];
            if (url && (c >= 128 || strchr("%#?&\"'<> +", c))) n += snprintf(o + n, room - n, "%%%02X", c);
            else if (c == '&' || c == '<' || c == '>') n += snprintf(o + n, room - n, "&#%d;", c);
            else o[n++] = c;
        }
    }
    o[n] = 0;
    return n;
}

/* formular pod vypisem: soubory posle po jednom, na prepsani se zepta */
static const char upload_form[] =
    "<h1 style=\"margin-top:36px\">Nahrát soubory do %s</h1><p><input type=file id=f multiple> <input type=password id=h placeholder=Heslo> <button id=b>Nahrát</button><pre id=o></pre>"
    "<script>b.onclick=async()=>{b.disabled=true;o.textContent='';let ok=1;for(const x of f.files){o.textContent+=x.name+' ... ';let r,p='';"
    "for(;;){try{r=await fetch('%s'+encodeURIComponent(x.name),{method:'PUT',body:x,headers:{'X-Heslo':encodeURIComponent(h.value),'X-Prepsat':p}})}catch(e){r=null;break}"
    "if(r.status!=409||!confirm(await r.text()+' Přepsat?'))break;p='1'}"
    "if(r&&r.status==201)o.textContent+='uloženo jako '+await r.text()+'\\n';else{ok=0;o.textContent+=(r?r.status==409?'vynecháno':await r.text():'spojení se přerušilo')+'\\n';if(r&&r.status!=409)break}}"
    "b.disabled=false;if(ok&&f.files.length)setTimeout(()=>location.reload(),1200)}</script>";

static int make_listing(const char *abs, bool form)
{
    static Ent list[1024];
    int c = fs_list(abs, NULL, list, 1024), n;
    char num[16];
    n = snprintf(page, sizeof page, "<!doctype html><html lang=cs><meta charset=utf-8><meta name=viewport content=\"width=device-width\"><title>" OS_NAME "</title><style>"
        "body{font:15px/1.6 system-ui;background:#0c101c;color:#c9d1e0;max-width:760px;margin:40px auto;padding:0 20px}h1{font-size:20px;color:#fff}"
        "table{width:100%%;border-collapse:collapse}td{padding:7px 10px;border-top:1px solid #1e2740}td+td{text-align:right;color:#7f8ba3}"
        "a{color:#8ee3f8;text-decoration:none}a:hover{text-decoration:underline}footer{margin-top:24px;color:#56607a;font-size:13px}</style><h1>");
    n += esc(page + n, sizeof page - n, abs + (strlen(root) > 1 ? strlen(root) : 0), false);
    n += snprintf(page + n, sizeof page - n, "</h1><table>");
    if (strcmp(abs, root)) n += snprintf(page + n, sizeof page - n, "<tr><td><a href=\"../\">..</a><td>");
    for (int i = 0; i < c && n < (int)sizeof page - 600; i++) {
        const Ent *e = &list[i];
        bool dir = e->attr & A_DIR;
        char full[PATHMAX];
        path_join(full, abs, e->name);
        if (is_dots(e) || in_system(full)) continue;
        n += snprintf(page + n, sizeof page - n, "<tr><td><a href=\"");
        n += esc(page + n, sizeof page - n, e->name, true);
        n += snprintf(page + n, sizeof page - n, dir ? "/\">" : "\">");
        n += esc(page + n, sizeof page - n, e->name, false);
        n += snprintf(page + n, sizeof page - n, dir ? "/</a><td>" : "</a><td>%s B", fmt_num(e->size, num));
    }
    n += snprintf(page + n, sizeof page - n, "</table>");
    if (form) {                                     /* form = adresa neni slozka, ktera se vypisuje */
        char u[PATHMAX * 3 + 4] = "/", t[PATHMAX * 2];
        esc(t, sizeof t, abs + (strlen(root) > 1 ? strlen(root) : 0), false);
        for (const char *p = abs + strlen(root); *p;) {
            char part[16];
            int l = 0;
            while (*p == '\\') p++;
            while (*p && *p != '\\' && l < 15) part[l++] = *p++;
            part[l] = 0;
            if (l) { esc(u + strlen(u), sizeof u - strlen(u), part, true); strlcpy(u + strlen(u), "/", 2); }
        }
        static char f[sizeof upload_form + 600];
        snprintf(f, sizeof f, upload_form, "########", u);
        for (const char *p = f; *p && n < (int)sizeof page - 600; p++) {
            if (!strncmp(p, "########", 8)) { n += snprintf(page + n, sizeof page - n, "%s", t[0] ? t : "/"); p += 7; }
            else n += utf8_put(*p, page + n);
        }
    }
    return n + snprintf(page + n, sizeof page - n, "<footer>" OS_NAME " " OS_VER "</footer>");
}

/* ---- nahravani ---- */
static void say(Web *c, int status, const char *t)   /* kratka odpoved pro skript; t je CP852 */
{
    char o[400];
    int n = 0;
    for (; *t && n < (int)sizeof o - 4; t++) n += utf8_put(*t, o + n);
    c->live = false;
    c->mlen = c->path[0] = 0;
    header(c, status, "text/plain; charset=utf-8", n, "");
    memcpy(c->out + c->olen, o, n);
    c->olen += n;
}

static void up_drop(void)
{
    if (up.owner >= 0) fs_delete(up.tmp);
    up.owner = -1;
}

static void up_begin(int i, const char *url)
{
    Web *c = &w[i];
    char pw[40], abs[PATHMAX], name[16], m[120];
    Ent e;
    int st = 0;
    if (bad_pass >= 5 && ticks - bad_at < 3000) { say(c, 429, "Příliš mnoho špatných hesel, zkuste to za půl minuty."); return; }
    if (decode(c->pass, pw, sizeof pw) < 0 || !auth_secret_ok(pw, secret)) {
        bad_pass++;
        bad_at = ticks;
        log_event("WARN", "HTTP: špatné heslo pro nahrání z %s", net_ipstr(srv_peer(i), name));
        say(c, 403, "Nesprávné heslo.");
        hit(url, 403);
        return;
    }
    bad_pass = 0;
    const char *p = "\\";
    if (single || (st = map_url(url, abs)) || fs_is_root(abs)) { say(c, st ? st : 403, "Sem soubor uložit nejde, název se nedá použít."); return; }
    if (abs[1] && abs[2] == ':') p = abs + 3; else p = abs;
    if (!strncmp(p, "\\EFI", 4) || !strcmp(p, "\\AUTOEXEC.BAT")) { say(c, 403, "Tenhle soubor patří systému."); return; }
    if (c->blen == NOLEN) { say(c, 411, "Chybí délka souboru."); return; }
    if (up.owner >= 0 || fs_frozen) { say(c, 503, "Právě se nahrává něco jiného, zkuste to za chvíli."); return; }
    if (c->blen / 1024 + 64 > fs_free_kb(abs)) { say(c, 507, "Na disku není dost místa."); return; }
    int r = fs_stat(abs, &e);
    snprintf(m, sizeof m, "Soubor %pP už existuje.", abs);
    if (!r && ((e.attr & (A_DIR | A_RO)) || !c->over)) { say(c, e.attr & (A_DIR | A_RO) ? 403 : 409, m); return; }
    strlcpy(up.to, abs, sizeof up.to);
    strlcpy(up.tmp, abs, sizeof up.tmp);
    int k = strlen(abs);
    while (abs[k - 1] != '\\') k--;
    strlcpy(up.tmp + k, "$NAHRAVA.TMP", sizeof up.tmp - k);
    if ((r == E_OK || r == E_NOTFOUND)) r = fs_write(up.tmp, "", 0);
    if (r) { say(c, 403, fs_error(r)); return; }
    up.owner = i;
    up.got = up.n = 0;
    c->phase = W_BODY;
    if (c->expect && srv_space(i) > 64) srv_write(i, "HTTP/1.1 100 Continue\r\n\r\n", 25);
}

static void up_data(int i, const u8 *b, int n)
{
    Web *c = &w[i];
    if ((u32)n > c->blen - up.got) n = c->blen - up.got;
    memcpy(upbuf + up.n, b, n);
    up.n += n;
    up.got += n;
    c->since = ticks;
    bool all = up.got == c->blen;
    if (!all && up.n + 4096 <= (int)sizeof upbuf) return;
    int r = up.n ? fs_append(up.tmp, upbuf, up.n) : E_OK;
    up.n = 0;
    if (!r && !all) return;
    if (!r) {
        r = fs_delete(up.to);
        if (!r || r == E_NOTFOUND) r = fs_rename(up.tmp, up.to);
    }
    if (r) { up_drop(); say(c, r == E_FULL ? 507 : 403, fs_error(r)); return; }
    char m[PATHMAX + 8], ip[16];
    up.owner = -1;
    log_event("AUDIT", "HTTP: nahráno %pP z %s", up.to, net_ipstr(srv_peer(i), ip));
    snprintf(m, sizeof m, "%pP", up.to);
    say(c, 201, m);
    hit(up.to, 201);
}

static void header_line(Web *c)
{
    static const char *const names[] = { "content-length:", "x-heslo:", "x-prepsat:", "expect:" };
    c->hl[c->hn] = 0;
    for (int k = 0; k < 4; k++) {
        int l = strlen(names[k]), i = 0;
        while (i < l && tolow(c->hl[i]) == (u8)names[k][i]) i++;
        if (i < l) continue;
        const char *v = c->hl + l;
        while (*v == ' ') v++;
        if (k == 1) strlcpy(c->pass, v, sizeof c->pass);
        if (k == 2) c->over = *v == '1';
        if (k == 3) c->expect = true;
        if (k == 0) {
            u32 n = 0;
            for (; isdig(*v) && n < 200000000; v++) n = n * 10 + *v - '0';
            c->blen = n < 2000000000 ? n : NOLEN;
        }
    }
    c->hn = 0;
}

/* ---- zpracovani pozadavku ---- */
static void respond(int i)
{
    Web *c = &w[i];
    char *url = c->line, *q, abs[PATHMAX], type[64];
    int st;
    bool text;
    u32 len;
    c->head = !strncmp(url, "HEAD ", 5);
    c->live = reload;
    if (secret[0] && !strncmp(url, "PUT /", 5)) {
        url += 4;
        if ((q = strchr(url, ' '))) *q = 0;
        up_begin(i, url);
        return;
    }
    if (!c->head && strncmp(url, "GET ", 4)) { small(c, 405, "Tento server umí jen čtení."); hit(url, 405); return; }
    url += c->head ? 5 : 4;
    while (url[0] == '/' && url[1] == '/') url++;   /* "//x" by v presmerovani znamenalo cizi server */
    if ((q = strchr(url, ' '))) *q = 0;
    if (!strncmp(url, LIVE_URL, sizeof LIVE_URL - 1)) {
        char b[12];
        check_changes(false);
        snprintf(b, sizeof b, "%08X", gen);
        header(c, 200, "text/plain", 8, "");
        if (!c->head) { memcpy(c->out + c->olen, b, 8); c->olen += 8; }
        return;
    }
    check_changes(true);
    c->gen = gen;
    if (!strcmp(url, UP_URL) && secret[0] && !single) {       /* formular i pro slozku, kde je INDEX.HTM */
        if (page_owner >= 0) { small(c, 503, "Zkuste to za chvíli."); return; }
        c->live = false;
        c->mlen = make_listing(root, true);
        header(c, 200, "text/html; charset=utf-8", c->mlen, "");
        if (c->head) c->mlen = 0; else page_owner = i;
        return;
    }
    if (url[0] != '/') { small(c, 400, "Neplatný požadavek."); hit(url, 400); return; }
    if ((st = map_url(url, abs))) goto bad;
    if (fs_stat(abs, &c->e)) { watch(abs, 0); st = 404; goto bad; }
    if (c->e.attr & A_DIR) {
        int l = 0;
        while (url[l] && url[l] != '?' && url[l] != '#') l++;
        if (!l || url[l - 1] != '/') {              /* bez lomitka by nefungovaly relativni odkazy */
            char to[1100];
            url[l] = 0;
            snprintf(to, sizeof to, "Location: %s/\r\n", url);
            header(c, 301, "text/plain", 0, to);
            hit(url, 301);
            return;
        }
        char idx[PATHMAX];
        path_join(idx, abs, "INDEX.HTM");
        if (strlen(abs) < 100 && fs_stat(idx, &c->e) == E_OK && !(c->e.attr & A_DIR)) strlcpy(abs, idx, sizeof abs);
        else {
            if (strlen(abs) < 100) watch(idx, 0);
            watch(abs, signature(abs));
            if (!listing) { st = 403; goto bad; }
            if (page_owner >= 0) { small(c, 503, "Zkuste to za chvíli."); return; }
            c->mlen = make_listing(abs, secret[0]);
            c->mpos = 0;
            header(c, 200, "text/html; charset=utf-8", c->mlen + (c->live ? script_len : 0), "");
            if (c->head) c->mlen = c->live = 0; else page_owner = i;
            hit(url, 200);
            return;
        }
    }
    const char *m = mime(c->e.name, &text);
    c->sig = signature(abs);
    watch(abs, c->sig);
    c->conv = false;
    len = c->e.size;
    if (text && c->e.size <= 1024 * 1024) text_scan(&c->e, &c->conv, &len);
    c->live = c->live && !strcmp(m, "text/html");
    snprintf(type, sizeof type, "%s%s", m, text ? "; charset=utf-8" : "");
    header(c, 200, type, len + (c->live ? script_len : 0), "");
    strlcpy(c->path, abs, sizeof c->path);
    if (c->head) c->path[0] = c->live = 0;
    c->off = 0;
    hit(url, 200);
    return;
bad:
    if (st == 404 && !strcmp(url, "/favicon.ico")) { header(c, 204, "text/plain", 0, ""); return; }
    small(c, st, st == 404 ? "Soubor tu není. Jakmile ho vytvoříte, stránka se sama načte." : st == 403 ? "Sem server nepustí." : "Neplatná adresa.");
    hit(url, st);
}

static void pump(int i)                             /* poslat, co se vejde */
{
    static u8 b[4096];
    static char cv[3 * 4096];
    Web *c = &w[i];
    int room;
    while ((room = srv_space(i)) > 64) {
        int n;
        if (c->opos < c->olen) {
            n = c->olen - c->opos < room ? c->olen - c->opos : room;
            srv_write(i, c->out + c->opos, n);
            c->opos += n;
        } else if (c->mpos < c->mlen) {
            n = c->mlen - c->mpos < room ? c->mlen - c->mpos : room;
            srv_write(i, page + c->mpos, n);
            c->mpos += n;
        } else if (c->path[0] && c->off < c->e.size) {
            if (signature(c->path) != c->sig) { srv_abort(i); return; }     /* prepsan uprostred, jeho clustery uz nejsou jeho */
            int max = c->conv ? room / 3 : room;
            n = fs_read(&c->e, c->off, b, max < (int)sizeof b ? max : (int)sizeof b);
            if (n <= 0) { srv_abort(i); return; }
            c->off += n;
            if (c->conv) {
                int k = 0;
                for (int j = 0; j < n; j++) k += utf8_put(b[j], cv + k);
                srv_write(i, cv, k);
            } else srv_write(i, b, n);
        } else if (c->live && c->path[0] + c->mlen && c->tpos < script_len) {
            n = script_len - c->tpos < room ? script_len - c->tpos : room;
            copy_script(c, (char *)b, c->tpos, n);
            srv_write(i, b, n);
            c->tpos += n;
        } else {
            if (page_owner == i) page_owner = -1;
            srv_close(i);
            c->phase = W_CLOSE;
            c->since = ticks;
            return;
        }
    }
}

void web_accept(int i)
{
    if (page_owner == i) page_owner = -1;
    memset(&w[i], 0, sizeof w[i]);
    w[i].phase = W_REQ;
    w[i].since = ticks;
    w[i].blen = NOLEN;
    if (up.owner == i) up_drop();
}

void web_poll(void)
{
    static u8 b[4096];
    if (!running) return;
    const Cred *old = acting;
    acting = as_system ? NULL : &who;
    for (int i = 0; i < NSRV; i++) {
        Web *c = &w[i];
        if (c->phase == W_FREE) continue;
        if (!srv_open(i)) { if (page_owner == i) page_owner = -1; if (up.owner == i) up_drop(); c->phase = W_FREE; continue; }
        if (c->phase == W_REQ) {
            int n = srv_read(i, b, sizeof b), k = 0;
            for (; k < n && c->eoh < 4; k++) {
                if (c->line_done && b[k] != '\r') { if (b[k] == '\n') header_line(c); else if (c->hn < (int)sizeof c->hl - 1) c->hl[c->hn++] = b[k]; }
                if (b[k] == '\n') c->line_done = true;
                else if (!c->line_done && b[k] != '\r' && c->ll < (int)sizeof c->line - 1) c->line[c->ll++] = b[k];
                c->eoh = b[k] == (c->eoh & 1 ? '\n' : '\r') ? c->eoh + 1 : b[k] == '\r';
            }
            if (c->eoh == 4) { c->line[c->ll] = 0; respond(i); c->since = ticks; if (c->phase == W_BODY) up_data(i, b + k, n - k); }
            else if (srv_eof(i) || ticks - c->since > 3000) { srv_abort(i); c->phase = W_FREE; }
        }
        else if (c->phase == W_BODY) {
            int n = srv_read(i, b, sizeof b);
            if (n) up_data(i, b, n);
            else if (srv_eof(i) || ticks - c->since > 3000) { up_drop(); srv_abort(i); c->phase = W_FREE; }
        }
        if (c->phase == W_SEND) {
            u32 left = srv_space(i);
            pump(i);
            if (left != (u32)srv_space(i)) c->since = ticks;
            else if (ticks - c->since > 3000) srv_abort(i);         /* klient necte */
        } else if (c->phase == W_CLOSE) {
            if (srv_read(i, b, sizeof b) && c->blen != NOLEN) c->since = ticks;     /* odmitnute nahravani: odpoved si prohlizec precte az na konci */
            if (srv_done(i) || ticks - c->since > 500) { srv_abort(i); c->phase = W_FREE; }
        }
    }
    acting = old;
}

/* ---- ovladani ---- */
bool web_running(void) { return running; }

bool web_serves(const char *path)
{
    int n = strlen(root);
    if (!running) return false;
    if (single) return !strcmp(root, path);
    return n < 2 || (!strncmp(root, path, n) && path[n] == '\\');
}

void web_stop(void)
{
    if (!running) return;
    running = false;
    up_drop();
    tcp_listen(0);
    page_owner = -1;
    log_event("INFO", "HTTP server zastaven");
}

const char *web_start(const char *path, int p, bool live, bool dirs, const char *pass)   /* NULL = bezi, jinak popis chyby */
{
    char abs[PATHMAX];
    Ent e;
    int r = fs_abspath(path, abs);
    if (!r) r = fs_stat(abs, &e);
    if (r) return fs_error(r);
    if (in_system(abs)) return "Složka \\SYSTEM se nesmí zveřejnit";
    if (p < 1 || p > 65535) return "Neplatný port";
    if (net_up(false)) return net_error;
    web_stop();
    memset(w, 0, sizeof w);
    as_system = !acting;
    if (acting) who = *acting;
    strlcpy(root, abs, sizeof root);
    strlcpy(secret, pass, sizeof secret);
    bad_pass = 0;
    single = !(e.attr & A_DIR);
    port = p;
    reload = live;
    listing = dirs;
    nseen = 0;
    nhits = 0;
    gen = rand32();                                 /* po restartu serveru se stranky nactou znovu */
    script_len = snprintf(script, sizeof script, "\n<script>/* " OS_NAME ": obnovi stranku po zmene souboru */(function(){var v='########';function t(){"
        "fetch('" LIVE_URL "',{cache:'no-store'}).then(function(r){return r.text()}).then(function(s){"
        "if(s!==v&&s.length===8)location.reload()}).catch(function(){}).then(function(){setTimeout(t,700)})}"
        "t()})()</script>");
    script_gen = strchr(script, '#') - script;
    tcp_listen(port);
    running = true;
    log_event("INFO", "HTTP server: %pP, port %d", root, port);
    return NULL;
}

void web_session(Ses *s, char *lost, int size)
{
    char path[PATHMAX];
    int was = ses_int(s, running, 0, 1), p = ses_int(s, port, 1, 65535);
    bool live = ses_int(s, reload, 0, 1), dirs = ses_int(s, listing, 0, 1);
    strlcpy(path, root, sizeof path);
    ses_str(s, path, sizeof path);
    char pass[PATHMAX];
    strlcpy(pass, secret, sizeof pass);
    ses_str(s, pass, sizeof pass);
    if (!s->load || !was || running) return;
    const char *e = web_start(path, p, live, dirs, pass);
    if (e) snprintf(lost + strlen(lost), size - strlen(lost), "HTTP server se nespustil: %s\n", e);
}

/* adresa pro prohlizec na PC, pokud spousteci skript presmeroval port */
bool web_pc_url(char *b, int size)
{
    if (!host_port || port != host_guest_port || net.ip != host_guest_ip) return false;
    if (host_port == 80) strlcpy(b, "http://localhost/", size); else snprintf(b, size, "http://localhost:%d/", host_port);
    return true;
}

void web_status(void)
{
    char b[48], ip[16];
    if (!running) { kprintf("Server neběží. Spuštění: SERVE složka   nebo   SERVE soubor\n"); return; }
    kprintf(" Zveřejněno:     %pP (%s, %s)\n", root, single ? "jeden soubor" : "složka", secret[0] && !single ? "nahrávání s heslem" : "jen pro čtení");
    if (web_pc_url(b, sizeof b)) {
        kprintf(" V prohlížeči:   ");
        term_color((term_base & 0xF0) | 0x0B);
        kprintf("%s\n", b);
        term_color(term_base);
        if (secret[0] && !single) kprintf(" Nahrávání:      %s%s\n", b, UP_URL + 1);
    } else if (host_port) kprintf(" V prohlížeči:   z PC zatím ne; port %d uložte v SETTINGS a restartujte\n", port);
    kprintf(" Adresa v síti:  http://%s", net_ipstr(net.ip, ip));
    if (port != 80) kprintf(":%d", port);
    kprintf("/\n Obnovování:     %s\n", reload ? "stránka se sama načte po změně souboru" : "vypnuto");
    int n = nhits < 64 ? nhits : 64, max = TERM_ROWS - 10;
    if (n > max) n = max > 0 ? max : 0;
    if (n) kprintf("\n Poslední požadavky (celkem %u):\n", nhits);
    for (u32 k = nhits - n; k != nhits; k++) {
        Hit *h = &hits[k % 64];
        kprintf("  %02d:%02d:%02d  ", h->t.hour, h->t.min, h->t.sec);
        term_color((term_base & 0xF0) | (h->status < 400 ? 0x0A : 0x0C));
        kprintf("%d", h->status);
        term_color(term_base);
        kprintf("  %s\n", h->path);
    }
}
