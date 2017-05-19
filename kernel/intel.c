/* Inteligence: naseptavac podle jazyka a mista, ve kterem se pise.
 * Obecna slova: slovniky \SYSTEM\SLOVA, soubory ??_WORDS.TXT (poprve se vytvori z balicku dat),
 * znacky, vlastnosti a funkce: HTML.TXT, CSS.TXT, JS.TXT z balicku, a slova z otevrenych souboru. */
#include "edit.h"

/* ---- slovniky ---- */
#define DIR "\\SYSTEM\\SLOVA"
#define MAXLIST 8
#define TEXT (1024 * 1024)
#define MAXWORD 60000
static struct { char title[20]; char code[4]; int first, n; } lists[MAXLIST];
static char text[TEXT];
static const char *words[MAXWORD];
static int  nlists, nwords, tused;
static bool loaded;

u8 fold(u8 c)
{
    static const char from[] = "áčďéěíňóřšťúůýžäöüôľĺŕ", to[] = "acdeeinorstuuyzaouollr";
    c = tolow(c);
    if (c < 128) return c;
    const char *p = strchr(from, c);
    return p ? to[p - from] : c;
}

static void add_list(const char *title, const char *code, const char *src, int len)     /* slova oddelena mezerou nebo radkem */
{
    if (nlists == MAXLIST || tused + len + 1 > TEXT) return;
    char *p = text + tused, *end = p + len;
    memcpy(p, src, len);
    *end = 0;
    tused += len + 1;
    strlcpy(lists[nlists].title, title, sizeof lists[0].title);
    strlcpy(lists[nlists].code, code, sizeof lists[0].code);
    lists[nlists].first = nwords;
    while (p < end) {
        while (p < end && (u8)*p <= ' ') p++;
        if (*p == '#' && (p == text + tused - len - 1 || p[-1] == '\n')) { while (p < end && *p != '\n') p++; continue; }
        if (p >= end) break;
        if (nwords < MAXWORD) words[nwords++] = p;
        while (p < end && (u8)*p > ' ') p++;
        *p++ = 0;
    }
    lists[nlists].n = nwords - lists[nlists].first;
    nlists++;
}

static const char *code_words[3];                   /* HTML, CSS, JS: texty z balicku */

int words_lists(void)
{
    static const char *const files[] = { "CS_WORDS.TXT", "EN_WORDS.TXT" };
    static Ent found[MAXLIST];
    static char buf[256 * 1024];
    char path[PATHMAX];
    Ent e;
    if (loaded) return nlists;
    loaded = true;
    const Cred *o = sys_on();
    for (int i = 0; i < 2; i++) {                   /* na disk, aby si je clovek mohl upravit */
        int n;
        const char *p = pack_get(files[i], &n);
        path_join(path, DIR, files[i]);
        if (!p || fs_stat(path, &e) == E_OK) continue;
        if (sys_write(path, p, n) == E_NOPATH && fs_mkdir(DIR) == E_OK) sys_write(path, p, n);
    }
    int n = fs_list(DIR, "*_WORDS.TXT", found, MAXLIST);
    for (int i = 0; i < n; i++) {
        char code[4];
        path_join(path, DIR, found[i].name);
        if ((found[i].attr & A_DIR) || found[i].size > sizeof buf || fs_read(&found[i], 0, buf, found[i].size) < 0) continue;
        strlcpy(code, found[i].name, 3);
        add_list(!strcmp(code, "CS") ? "Čeština" : !strcmp(code, "EN") ? "Angličtina" : found[i].name, code, buf, found[i].size);
    }
    if (n <= 0) for (int i = 0; i < 2; i++) {       /* disk jen pro cteni nebo plny */
        int k;
        const char *p = pack_get(files[i], &k);
        if (p) add_list(i ? "Angličtina" : "Čeština", i ? "EN" : "CS", p, k);
    }
    static const char *const web[] = { "HTML.TXT", "CSS.TXT", "JS.TXT" }, *const names[] = { "HTML", "CSS", "JavaScript" };
    for (int i = 0; i < 3; i++) {
        int o = 0, k = 0;
        const char *p = pack_get(web[i], &k);
        code_words[i] = p ? p : "";
        while (p && *p) {                           /* do seznamu: obecna slova, u CSS nazvy vlastnosti */
            int l = 0, w = 0;
            while (p[l] && p[l] != '\n') l++;
            while (w < l && p[w] != ' ') w++;
            bool ctx = w && p[w - 1] == ':';
            if (*p != '#' && (!ctx || (i == 1 && *p != '*')) && o + l + 1 < (int)sizeof buf) {
                memcpy(buf + o, p, ctx ? w - 1 : l);
                o += ctx ? w - 1 : l;
                buf[o++] = '\n';
            }
            p += l + (p[l] != 0);
        }
        add_list(names[i], "", buf, o);
    }
    sys_off(o);
    return nlists;
}

const char *words_title(int l) { return lists[l].title; }
int words_count(int l) { return lists[l].n; }
const char *words_get(int l, int i) { return words[lists[l].first + i]; }

/* ---- navrhy ---- */
#define MAXC 6
enum { M_WORD, M_TAG, M_CLOSE, M_ATTR, M_PROP };    /* co se po doplneni pripise */
static char cand[MAXC][64];
static int  ncand, pick, plen, mode;                /* plen = napsany zacatek slova pred kurzorem */
static bool natural;                                /* bezny text: hacky a velikost pismen netreba psat */

void intel_hide(void) { ncand = 0; }
bool intel_active(void) { return ncand > 0; }
void intel_move(int d) { pick = (pick + d + ncand) % ncand; }

static bool starts(const char *w, int wn, const char *pre, int n, bool loose)
{
    if (wn < n) return false;
    for (int i = 0; i < n; i++) if (loose ? fold(w[i]) != fold(pre[i]) : tolow(w[i]) != tolow(pre[i])) return false;
    return true;
}

static void offer(const char *w, int n)
{
    if (ncand == MAXC || n > 60 || n < 1) return;
    for (int i = 0; i < ncand; i++) if (same_ci(w, n, cand[i])) return;
    const char *pre = D->t + D->cur - plen;
    if (n == plen && !strncmp(w, pre, n)) return;   /* uz je napsane */
    memcpy(cand[ncand], w, n);
    cand[ncand][n] = 0;
    if (natural && plen && toup(pre[0]) == (u8)pre[0] && tolow(pre[0]) != (u8)pre[0]) {     /* Velke, VSECHNA */
        bool all = plen > 1;
        for (int i = 0; i < plen; i++) if (tolow(pre[i]) == (u8)pre[i]) all = false;
        for (int i = 0; i < (all ? n : 1); i++) cand[ncand][i] = toup(cand[ncand][i]);
    }
    ncand++;
}

/* slova z radku "klic: a b c"; klic NULL = obecne radky. Vrati, jestli klic existuje. */
static bool from_code(int file, const char *key, int klen)
{
    const char *p = code_words[file], *pre = D->t + D->cur - plen;
    bool hit = false;
    while (p && *p) {
        int w = 0;
        while (p[w] && p[w] != ' ' && p[w] != '\n') w++;
        bool ctx = w && p[w - 1] == ':', use = *p != '#' && (key ? ctx && w - 1 == klen && !strncmp(p, key, klen) : !ctx);
        if (use) {
            hit = true;
            if (key) p += w;
            while (*p && *p != '\n') {
                while (*p == ' ') p++;
                for (w = 0; p[w] && p[w] != ' ' && p[w] != '\n'; ) w++;
                if (w && starts(p, w, pre, plen, false)) offer(p, w);
                p += w;
            }
        }
        while (*p && *p != '\n') p++;
        if (*p) p++;
    }
    return hit;
}

static void from_props(void)                        /* CSS: nazvy vlastnosti jsou klice */
{
    const char *pre = D->t + D->cur - plen;
    for (const char *p = code_words[1]; p && *p;) {
        int w = 0;
        while (p[w] && p[w] != ' ' && p[w] != '\n') w++;
        if (*p != '#' && *p != '*' && w && p[w - 1] == ':' && starts(p, w - 1, pre, plen, false)) offer(p, w - 1);
        while (*p && *p != '\n') p++;
        if (*p) p++;
    }
}

static bool part(u8 c, bool dash) { return wordch(c) || (dash && c == '-'); }

static void from_docs(int min, int max, bool dash)  /* slova, ktera uz jsou v otevrenych souborech */
{
    const char *pre = D->t + D->cur - plen;
    for (int d = 0; doc_at(d) && max; d++) {
        Doc *x = doc_at(d);
        for (int i = 0; i < x->len && max;) {
            if (!part(x->t[i], dash)) { i++; continue; }
            int b = i, was = ncand;
            while (i < x->len && part(x->t[i], dash)) i++;
            if (i - b < min || i - b <= plen || (x == D && i == D->cur) || fold(x->t[b]) != fold(pre[0]) || isdig(x->t[b])) continue;
            if (starts(x->t + b, i - b, pre, plen, natural)) offer(x->t + b, i - b);
            max -= ncand - was;
        }
    }
}

/* cesky, nebo anglicky? podle slov pred kurzorem; poradi slovniku */
static void language(int *order, int *n)
{
    static int last[MAXLIST], count, where = -1;    /* pri psani jednoho slova se nemeni */
    static Doc *doc;
    int hits[MAXLIST] = { 0 };
    if (doc == D && where == D->cur - plen && plen > 2) { memcpy(order, last, sizeof last); *n = count; return; }
    doc = D;
    where = D->cur - plen;
    *n = 0;
    for (int l = 0; l < nlists; l++) if (lists[l].code[0]) order[(*n)++] = l;
    int p = D->cur - plen;
    for (int k = 0; k < 12 && p > 0; k++) {
        while (p > 0 && !wordch(D->t[p - 1])) p--;
        int e = p;
        while (p > 0 && wordch(D->t[p - 1])) p--;
        if (e - p < 2) continue;
        for (int j = 0; j < *n; j++) {
            int l = order[j];
            for (int i = 0; i < lists[l].n; i++) {
                const char *w = words_get(l, i);        /* slova konci nulou, delku netreba */
                if (starts(w, 99, D->t + p, e - p, true) && !w[e - p]) { hits[l] += k < 4 ? 2 : 1; break; }
            }
        }
    }
    for (int i = 1; i < *n; i++)                    /* stejne: poradi podle nazvu souboru, tedy CS prvni */
        for (int j = i; j && hits[order[j]] > hits[order[j - 1]]; j--) { int t = order[j]; order[j] = order[j - 1]; order[j - 1] = t; }
    memcpy(last, order, sizeof last);
    count = *n;
}

static void from_words(void)
{
    int order[MAXLIST], n;
    const char *pre = D->t + D->cur - plen;
    language(order, &n);
    for (int k = 0; k < n; k++) {
        int limit = k + 1 < n ? MAXC - 2 : MAXC;    /* dve mista pro druhy jazyk */
        for (int loose = 0; loose < 2; loose++)
            for (int i = 0; i < lists[order[k]].n && ncand < limit; i++) {
                const char *w = words_get(order[k], i);
                if (starts(w, 99, pre, plen, loose) && w[plen]) offer(w, strlen(w));
            }
    }
}

static void next_word(void)                         /* co po stejnem slove nasledovalo minule */
{
    int e = D->cur - 1, b = e;
    while (b > 0 && wordch(D->t[b - 1])) b--;
    if (e - b < 2) return;
    for (int d = 0; doc_at(d) && ncand < 3; d++) {
        Doc *x = doc_at(d);
        for (int i = x->len - (e - b) - 1; i >= 0 && ncand < 3; i--) {
            if (tolow(x->t[i]) != tolow(D->t[b]) || (x == D && i == b) || (i && wordch(x->t[i - 1]))) continue;
            if (!starts(x->t + i, e - b, D->t + b, e - b, false) || x->t[i + e - b] != ' ') continue;
            int s = i + e - b + 1, k = s;
            while (k < x->len && wordch(x->t[k])) k++;
            if (k > s) offer(x->t + s, k - s);
        }
    }
}

static void plain(void)                             /* bezny text */
{
    natural = true;
    if (!plen) { if (D->cur && D->t[D->cur - 1] == ' ') next_word(); return; }
    if (plen < 2) return;
    from_docs(4, 2, false);
    from_words();
}

/* nejblizsi neuzavrena znacka pred kurzorem */
static int open_tag(int upto, int *n)
{
    static struct { int pos, n; } st[64];
    int k = 0, name = 0, nn = 0;
    bool close = false;
    Lx s = { .lang = D->lang };
    for (int p = 0, e, kind; p < upto; p = e) {
        e = lx_next(&s, D->t, upto, p, &kind);
        if (kind == K_TAG && (s.lang == L_HTML)) { name = p; nn = e - p; close = s.close; }
        if (kind != K_PUNCT || D->t[p] != '>' || !nn || (s.lang != L_HTML && !s.embed)) continue;
        if (D->t[name] == '!' || lang_void(D->t + name, nn) || D->t[p - 1] == '/') { nn = 0; continue; }
        if (!close) { if (k < 64) { st[k].pos = name; st[k++].n = nn; } }
        else for (int i = k; i; i--) if (st[i - 1].n == nn && !strncmp(D->t + st[i - 1].pos, D->t + name, nn)) { k = i - 1; break; }
        nn = 0;
    }
    if (!k) return -1;
    *n = st[k - 1].n;
    return st[k - 1].pos;
}

static int back(bool dash) { int n = 0; while (n < D->cur && part(D->t[D->cur - n - 1], dash)) n++; return n; }

void intel_update(void)
{
    ncand = pick = plen = 0;
    mode = M_WORD;
    natural = false;
    if (!cfg.intel || D->ro || (D->cur < D->len && wordch(D->t[D->cur]))) return;
    words_lists();
    int start, c = D->cur;
    const char *t = D->t;
    Lx s = doc_lx(c, &start);                       /* stav pred usekem, ktery konci u kurzoru */
    switch (s.lang) {
    case L_HTML:
        plen = back(true);
        if (s.in == H_NAME) {
            if (s.close) {
                int n, p = open_tag(start - 2, &n);
                if (p >= 0 && starts(t + p, n, t + c - plen, plen, false)) offer(t + p, n);
                mode = M_CLOSE;
            } else { mode = M_TAG; from_code(0, NULL, 0); }
        } else if (s.in == H_TAG && (plen ? t[c - plen - 1] == ' ' || t[c - plen - 1] == '\n' : t[c - 1] == ' ')) {
            mode = M_ATTR;
            from_code(0, t + s.name, s.nlen);
            from_code(0, "*", 1);
        } else if (s.in == H_QUOT || s.in == H_VAL) {
            char key[32];
            key[0] = 0;
            if (s.alen < 30) { memcpy(key, t + s.attr, s.alen); strlcpy(key + s.alen, "=", 2); }
            if (!from_code(0, key, s.alen + 1) && plen) from_docs(3, MAXC, true);
        } else if (s.in == H_TEXT || s.in == H_COMMENT) { plen = back(false); plain(); }
        break;
    case L_CSS:
        plen = back(true);
        if (s.in == C_COMMENT) { plen = back(false); plain(); }
        else if (s.in == C_VAL) {
            if (c && (t[c - 1] == ' ' || t[c - 1] == ':' || plen)) from_code(1, t + s.name, s.nlen);
            if (plen) from_docs(3, 2, true);
        } else if (s.depth && plen && s.in != C_SEL) { mode = M_PROP; from_props(); }
        else if (plen || (c && t[c - 1] == '@')) {
            if (c - plen > 0 && t[c - plen - 1] == '@') { plen++; from_code(1, NULL, 0); }
            else { from_docs(2, 3, true); from_code(0, NULL, 0); }
        }
        break;
    case L_JS: case L_KS: {
        int kind, e = start < c ? lx_next(&s, t, c, start, &kind) : c;
        if (start < c && (kind == K_COMMENT || (kind == K_STR && e == c))) { plen = back(false); plain(); break; }
        plen = back(false);
        int b = c - plen;
        if (plen && isdig(t[b])) { plen = 0; break; }
        if (b && t[b - 1] == '.' && s.lang == L_JS) {
            int q = b - 1;
            while (q && (wordch(t[q - 1]) || t[q - 1] == '$')) q--;
            char key[40];
            if (b - q < 38) { memcpy(key, t + q, b - q); if (b - q > 1) from_code(2, key, b - q); }
            from_code(2, ".", 1);
            from_docs(3, MAXC, false);
            break;
        }
        if (!plen) break;
        from_docs(3, 3, false);
        if (s.lang == L_JS) { from_code(2, NULL, 0); break; }
        static const char *const kw[] = { "if", "else", "while", "for", "func", "return", "break", "continue", "let", "true", "false", "null", "try", "catch", "step", "not", "and" };
        for (unsigned i = 0; i < sizeof kw / sizeof *kw; i++) if (starts(kw[i], strlen(kw[i]), t + b, plen, false)) offer(kw[i], strlen(kw[i]));
        for (int i = 0; script_builtin(i); i++) {
            char f[24];
            snprintf(f, sizeof f, "%s(", script_builtin(i));
            if (starts(f, strlen(f) - 1, t + b, plen, false)) offer(f, strlen(f));
        }
        break;
    }
    default: plen = back(false); plain();
    }
}

void intel_accept(void)
{
    char b[80];
    int n = strlen(cand[pick]), at = D->cur - plen, back = 0;
    const char *t = D->t;
    if (!ncand) return;
    char after = D->cur < D->len ? t[D->cur] : '\n';
    strlcpy(b, cand[pick], sizeof b);
    if (mode == M_CLOSE && after != '>') b[n++] = '>';
    else if (mode == M_ATTR && after != '=' && !lang_flag(b)) { memcpy(b + n, "=\"\"", 3); n += 3; back = b[n - 4] == '-' ? 3 : 1; }
    else if (mode == M_PROP && after != ':') {
        b[n++] = ':'; b[n++] = ' ';
        if (after == '\n') { b[n++] = ';'; back = 1; }
    } else if (b[n - 1] == '(' && after == '\n') { b[n++] = ')'; back = 1; }
    if (!doc_put(at, D->cur, b, n)) return;
    D->cur -= back;
    intel_update();                                 /* rovnou hodnoty vlastnosti nebo atributu */
    if (mode == M_WORD && !back) intel_hide();
}

void intel_draw(int cx, int cy, int left, int top, int right, int bottom)
{
    if (!ncand) return;
    int w = 0, h = ncand, n;
    const char *pre = D->t + D->cur - plen;
    if (starts(cand[pick], strlen(cand[pick]), pre, plen, false))   /* zbytek slova sede za kurzorem */
        for (int i = plen; cand[pick][i] && cx + i - plen <= right; i++) v_put(cx + i - plen, cy, cand[pick][i], 0x18, BL_NONE);
    for (int i = 0; i < ncand; i++) if ((n = strlen(cand[i])) > w) w = n;
    w += 7;
    int x = cx - plen - 1, y = cy + 1;
    if (y + h - 1 > bottom) y = cy - h;
    if (y < top) return;                            /* malo mista: staci sedy text */
    if (x + w - 1 > right) x = right - w + 1;
    if (x < left) x = left;
    for (int i = 0; i < h; i++) {
        u8 a = i == pick ? 0x2F : 0x70;
        v_fill(x, y + i, w, 1, ' ', a);
        v_text(x + 1, y + i, cand[i], a, BL_NONE);
        if (i == pick) v_text(x + w - 4, y + i, "Tab", 0x2E, BL_NONE);
    }
}

/* ---- psani: odsazeni a uzavirani ---- */
bool intel_typed(int c)
{
    if (!cfg.intel) return false;
    int cur = D->cur, start;
    const char *t = D->t;
    char after = cur < D->len ? t[cur] : '\n', b[260];
    bool free = strchr(" \t\r\n)]};,<>", after);
    Lx s = doc_lx(cur, &start);
    bool code = s.lang == L_CSS || s.lang == L_JS || s.lang == L_KS;
    if (c == '\n') {                                /* odsadit jako predchozi, po { o stupen vic */
        int p = bol(cur), n = 0, k = 1;
        while (p + n < cur && n < 200 && (t[p + n] == ' ' || t[p + n] == '\t')) n++;
        int step = s.lang == L_KS ? 4 : 2;
        char prev = cur ? t[cur - 1] : 0;
        bool deep = code && prev && strchr("{[(", prev), between = after && strchr("}])", after);
        if (prev == '>' && after == '<' && cur + 1 < D->len && t[cur + 1] == '/') deep = between = true;
        b[0] = '\n';
        memcpy(b + k, t + p, n);
        k += n;
        if (deep) { for (int i = 0; i < step; i++) b[k++] = ' '; }
        int end = k;
        if (deep && between) { b[k++] = '\n'; memcpy(b + k, t + p, n); k += n; }
        if (!doc_put(cur, cur, b, k)) return true;
        D->cur = cur + end;
        return true;
    }
    if (c == after && strchr(s.lang == L_CSS ? ")]}\"';" : ")]}\"'>", c) && (code || s.in != H_TEXT)) { D->cur++; return true; }      /* uz tam je */
    if (c == '>' && s.lang == L_HTML && (s.in == H_TAG || s.in == H_NAME) && !s.close && cur && t[cur - 1] != '/' && t[cur - 1] != '=') {
        int name = s.name, n = s.nlen;
        if (s.in == H_NAME) { name = start; n = cur - start; }
        if (n < 1 || n > 60 || t[name] == '!' || lang_void(t + name, n)) return false;
        int k = snprintf(b, sizeof b, "></");
        memcpy(b + k, t + name, n);
        k += n;
        b[k++] = '>';
        if (!doc_put(cur, cur, b, k)) return true;
        D->cur = cur + 1;
        return true;
    }
    if (c == '=' && s.lang == L_HTML && s.in == H_TAG && free) {
        if (doc_put(cur, cur, "=\"\"", 3)) D->cur--;
        return true;
    }
    if (!code || !free) return false;
    int kind = K_TEXT;
    if (start < cur) lx_next(&s, t, cur, start, &kind);
    if (kind == K_STR || kind == K_COMMENT) return false;
    const char *pairs = "()[]{}\"\"''``";
    for (int i = 0; pairs[i]; i += 2) if (pairs[i] == c) {
        if (i > 4 && cur && wordch(t[cur - 1])) return false;
        if (doc_put(cur, cur, pairs + i, 2)) D->cur--;
        return true;
    }
    return false;
}
