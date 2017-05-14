/* Jazyky editoru: barvy, kontrola, zformatovani a zkratky (Emmet) */
#include "edit.h"

static const char *const names[] = { "Text", "HTML", "CSS", "JavaScript", "KalashScript" };
const char *lang_name(int l) { return names[l]; }

bool same_ci(const char *a, int n, const char *b)
{
    for (int i = 0; i < n; i++) if (!b[i] || tolow(a[i]) != tolow(b[i])) return false;
    return !b[n];
}

static bool in_list(const char *list, const char *s, int n)     /* slovo v seznamu "a b c" */
{
    while (*list) {
        int k = 0;
        while (list[k] && list[k] != ' ') k++;
        if (k == n) { int i = 0; while (i < n && tolow(s[i]) == (u8)list[i]) i++; if (i == n) return true; }
        list += k + (list[k] != 0);
    }
    return false;
}

int lang_of(const char *path)
{
    static const struct { const char *ext; u8 l; } m[] = {
        { "HTM", L_HTML }, { "SVG", L_HTML }, { "XML", L_HTML }, { "CSS", L_CSS }, { "JS", L_JS }, { "MJS", L_JS },
        { "JSN", L_JS }, { "JSO", L_JS }, { "KS", L_KS },
    };
    int n = strlen(path), e = n;
    while (e && path[e - 1] != '.' && path[e - 1] != '\\') e--;
    if (e && path[e - 1] == '.')
        for (unsigned i = 0; i < sizeof m / sizeof *m; i++) if (!stricmp(path + e, m[i].ext)) return m[i].l;
    return L_TEXT;
}

bool lang_void(const char *t, int n)
{
    return in_list("area base br col embed hr img input link meta source track wbr", t, n);
}

bool lang_flag(const char *a)                       /* atribut bez hodnoty */
{
    return in_list("hidden disabled checked required readonly selected multiple autofocus autoplay controls loop muted defer async open "
                   "novalidate download reversed draggable contenteditable", a, strlen(a));
}

/* ---- rozdeleni na useky ---- */
u8 lx_color(int k)
{
    static const u8 c[] = { 0x17, 0x13, 0x1A, 0x1E, 0x1D, 0x1F, 0x1B, 0x1B, 0x1F, 0x1F, 0x1E, 0x17 };
    return c[k];
}

static const char js_words[] = "const let var function return if else for while do of in new class extends super this static get set "
    "async await try catch finally throw switch case default break continue typeof instanceof delete void yield import export from as "
    "null undefined true false";

static bool ident(u8 c) { return wordch(c) || c == '$'; }

static bool at(const char *t, int len, int p, const char *s)
{
    int n = strlen(s);
    return p + n <= len && !strncmp(t + p, s, n);
}

/* </style> nebo </script> ukonci vlozeny jazyk kdekoliv, i v retezci */
static bool leaves(const Lx *s, const char *t, int len, int p)
{
    if (!s->embed || t[p] != '<' || p + 2 >= len || t[p + 1] != '/') return false;
    const char *w = s->lang == L_CSS ? "style" : "script";
    int n = strlen(w);
    return p + 2 + n <= len && same_ci(t + p + 2, n, w);
}

static int string(const Lx *s, const char *t, int len, int p, bool esc)     /* za koncovou uvozovku, nebo na konec radku */
{
    char q = t[p++];
    for (; p < len && t[p] != '\n' && !leaves(s, t, len, p); p++) {
        if (t[p] == '\\' && esc && p + 1 < len && t[p + 1] != '\n') p++;
        else if (t[p] == q) return p + 1;
    }
    return p;
}

static int until(const Lx *s, const char *t, int len, int p, const char *end, bool *found)      /* do konce radku */
{
    for (*found = false; p < len && t[p] != '\n' && !leaves(s, t, len, p); p++)
        if (at(t, len, p, end)) { *found = true; return p + strlen(end); }
    return p;
}

static int lx_html(Lx *s, const char *t, int len, int p, int *kind)
{
    char c = t[p];
    int e = p + 1;
    bool f;
    switch (s->in) {
    case H_COMMENT:
        *kind = K_COMMENT;
        e = until(s, t, len, p, "-->", &f);
        if (f) s->in = H_TEXT;
        return e > p ? e : p + 1;
    case H_NAME:
        s->in = H_TAG;
        if (!ident(c) && c != '!') return lx_html(s, t, len, p, kind);
        while (e < len && (ident(t[e]) || t[e] == '-' || t[e] == ':')) e++;
        s->name = p;
        s->nlen = e - p;
        s->alen = 0;
        s->pend = s->close ? 0 : same_ci(t + p, e - p, "script") ? L_JS : same_ci(t + p, e - p, "style") ? L_CSS : 0;
        *kind = K_TAG;
        return e;
    case H_TAG:
        *kind = K_PUNCT;
        if (c == '>') {
            s->in = H_TEXT;
            if (s->pend) { s->lang = s->pend; s->embed = true; s->pend = 0; s->depth = s->paren = 0; }
        } else if (c == '=') s->in = H_VAL;
        else if (c == '<') { s->in = H_NAME; s->close = p + 1 < len && t[p + 1] == '/'; if (s->close) e++; }
        else if (c == '"' || c == '\'') { s->in = H_QUOT; s->quote = c; *kind = K_STR; }
        else if (c != '/') {
            while (e < len && !strchr(" \t\r\n=></\"'", t[e])) e++;
            s->attr = p;
            s->alen = e - p;
            *kind = K_ATTR;
        }
        return e;
    case H_VAL:
        *kind = K_STR;
        if (c == '"' || c == '\'') { s->in = H_QUOT; s->quote = c; return e; }
        s->in = H_TAG;
        if (c == '>') return lx_html(s, t, len, p, kind);
        while (e < len && !strchr(" \t\r\n>", t[e])) e++;
        return e;
    case H_QUOT:
        *kind = K_STR;
        for (e = p; e < len && t[e] != '\n'; e++) if (t[e] == (char)s->quote) { s->in = H_TAG; return e + 1; }
        return e > p ? e : p + 1;
    }
    *kind = K_TEXT;
    if (at(t, len, p, "<!--")) { s->in = H_COMMENT; *kind = K_COMMENT; return p + 4; }
    if (c == '<' && p + 1 < len && (ident(t[p + 1]) || t[p + 1] == '/' || t[p + 1] == '!')) {
        s->in = H_NAME;
        s->close = t[p + 1] == '/';
        *kind = K_PUNCT;
        return e + s->close;
    }
    if (c == '&') {
        while (e < len && e < p + 12 && (ident(t[e]) || t[e] == '#')) e++;
        if (e < len && t[e] == ';' && e > p + 1) { *kind = K_NUM; return e + 1; }
        return p + 1;
    }
    while (e < len && t[e] != '<' && t[e] != '&' && t[e] != '\n') e++;
    return e;
}

static bool css_ident(u8 c) { return wordch(c) || c == '-'; }

/* zacina pravidlo uvnitr bloku, nebo deklarace? rozhodne zbytek radku */
static bool css_rule(const char *t, int len, int p)
{
    int last = 0;
    for (; p < len && t[p] != '\n' && t[p] != ';' && t[p] != '}'; p++) {
        if (t[p] == '{') return true;
        if (t[p] != ' ' && t[p] != '\r') last = t[p];
    }
    return last == ',';
}

static int lx_css(Lx *s, const char *t, int len, int p, int *kind)
{
    char c = t[p];
    int e = p + 1;
    bool f;
    if (s->in == C_COMMENT) {
        *kind = K_COMMENT;
        e = until(s, t, len, p, "*/", &f);
        if (f) s->in = s->back;
        return e > p ? e : p + 1;
    }
    *kind = K_PUNCT;
    if (at(t, len, p, "/*")) { s->back = s->in; s->in = C_COMMENT; *kind = K_COMMENT; return p + 2; }
    if (c == '"' || c == '\'') { *kind = K_STR; return string(s, t, len, p, true); }
    if (c == '{') { s->in = C_START; s->paren = 0; if (s->depth < 200) s->depth++; return e; }
    if (c == '}') { s->in = C_START; s->paren = 0; if (s->depth) s->depth--; return e; }
    if (c == ';') { if (!s->paren) s->in = C_START; return e; }
    if (c == '(') { s->paren++; return e; }
    if (c == ')') { if (s->paren) s->paren--; return e; }
    if (s->in == C_START) s->in = c == '@' || !s->depth || css_rule(t, len, p) ? C_SEL : C_PROP;
    if (c == ':') { if (s->in == C_PROP) s->in = C_VAL; return e; }
    if (c == '@') { while (e < len && css_ident(t[e])) e++; *kind = K_KEY; return e; }
    if (s->in == C_VAL && c == '!') { while (e < len && css_ident(t[e])) e++; *kind = K_KEY; return e; }
    if (s->in == C_VAL && c == '#') { while (e < len && css_ident(t[e])) e++; *kind = K_NUM; return e; }
    if (isdig(c) || ((c == '-' || c == '.') && e < len && isdig(t[e]))) {
        while (e < len && (wordch(t[e]) || t[e] == '.' || t[e] == '%')) e++;
        *kind = K_NUM;
        return e;
    }
    if (css_ident(c)) {
        while (e < len && css_ident(t[e])) e++;
        if (s->in == C_PROP) { s->name = p; s->nlen = e - p; *kind = K_PROP; }
        else if (s->in == C_VAL) *kind = e < len && t[e] == '(' ? K_FUNC : K_VAL;
        else *kind = K_TAG;
        return e;
    }
    return e;
}

static int lx_code(Lx *s, const char *t, int len, int p, int *kind)     /* JavaScript a KalashScript */
{
    char c = t[p];
    int e = p + 1;
    bool ks = s->lang == L_KS, f;
    if (s->in == J_COMMENT) {
        *kind = K_COMMENT;
        e = until(s, t, len, p, "*/", &f);
        if (f) s->in = J_CODE;
        return e > p ? e : p + 1;
    }
    if (s->in == J_TMPL) {
        *kind = K_STR;
        for (e = p; e < len && t[e] != '\n' && !leaves(s, t, len, e); e++) {
            if (t[e] == '\\' && e + 1 < len && t[e + 1] != '\n') e++;
            else if (t[e] == '`') { s->in = J_CODE; return e + 1; }
        }
        return e > p ? e : p + 1;
    }
    if (at(t, len, p, "//") || (ks && c == '#')) { *kind = K_COMMENT; e = until(s, t, len, p, "\n", &f); return e > p ? e : p + 1; }
    if (!ks && at(t, len, p, "/*")) { s->in = J_COMMENT; *kind = K_COMMENT; return p + 2; }
    if (!ks && c == '`') { s->in = J_TMPL; *kind = K_STR; return e; }
    if (c == '"' || c == '\'') { *kind = K_STR; return string(s, t, len, p, !ks || c == '"'); }
    if (isdig(c)) { while (e < len && (wordch(t[e]) || t[e] == '.')) e++; *kind = K_NUM; return e; }
    if (ident(c)) {
        while (e < len && ident(t[e])) e++;
        *kind = (ks ? script_keyword(t + p, e - p) : in_list(js_words, t + p, e - p)) && !(p && t[p - 1] == '.') ? K_KEY
              : e < len && t[e] == '(' ? K_FUNC : K_IDENT;
        return e;
    }
    *kind = K_PUNCT;
    return e;
}

int lx_next(Lx *s, const char *t, int len, int p, int *kind)
{
    int e = p + 1;
    *kind = K_TEXT;
    if (t[p] == '\n') return e;
    if (t[p] == ' ' || t[p] == '\t' || t[p] == '\r') {
        while (e < len && (t[e] == ' ' || t[e] == '\t')) e++;
        return e;
    }
    if (leaves(s, t, len, p)) { s->lang = L_HTML; s->embed = false; s->in = H_TEXT; }
    switch (s->lang) {
    case L_HTML: return lx_html(s, t, len, p, kind);
    case L_CSS: return lx_css(s, t, len, p, kind);
    case L_JS: case L_KS: return lx_code(s, t, len, p, kind);
    }
    while (e < len && t[e] != '\n') e++;
    return e;
}

/* ---- zanoreni znacek a zavorek ---- */
typedef struct { int pos, nlen, ind; char ch; } Open;       /* ch 0 = znacka na pos, delka nlen */
typedef struct {
    Open st[256];
    int n, ind;                                     /* ind = odsazeni aktualniho radku */
    int tag, tlen, tind, popped;                    /* rozepsana znacka a jeji radek; odsazeni naposledy zavrene */
    bool close, again;                              /* novy <li> zavrel predchozi */
    const char *err;                                /* prvni chyba */
    int epos;
    char ebuf[120];
} Nest;

static void bad(Nest *n, int pos, const char *fmt, const char *t, int len)
{
    char b[24];
    if (n->err) return;
    strlcpy(b, t, len + 1 < (int)sizeof b ? len + 1 : (int)sizeof b);
    snprintf(n->ebuf, sizeof n->ebuf, fmt, b);
    n->err = n->ebuf;
    n->epos = pos;
}

static void push(Nest *n, int pos, int nlen, char ch, int ind)
{
    if (n->n == 256) return;
    n->st[n->n++] = (Open){ pos, nlen, ind, ch };
}

static bool optional(const char *t, const Open *o)          /* koncovou znacku lze vynechat */
{
    return !o->ch && in_list("html head body p li td th tr dt dd option thead tbody tfoot", t + o->pos, o->nlen);
}

/* zapocita usek p..e; before = stav pred nim */
static void nest(Nest *n, const Lx *before, const char *t, int p, int e, int kind)
{
    char c = t[p];
    if (before->lang == L_HTML) {
        if (kind == K_TAG) { n->tag = p; n->tlen = e - p; n->tind = n->ind; n->close = before->close; return; }
        if (kind != K_PUNCT || c != '>' || !n->tlen) return;
        const char *s = t + n->tag;
        int len = n->tlen, i = n->n;
        n->tlen = 0;
        if (*s == '!' || (!n->close && (lang_void(s, len) || t[p - 1] == '/'))) return;
        if (!n->close && i && optional(t, &n->st[i - 1]) && n->st[i - 1].nlen == len && !strncmp(t + n->st[i - 1].pos, s, len)) {
            n->tind = n->popped = n->st[i - 1].ind - 1;
            n->again = true;
            n->n--;
        }
        if (!n->close) { push(n, n->tag, len, 0, n->tind + !same_ci(s, len, "html")); return; }
        while (i && !n->st[i - 1].ch && !(n->st[i - 1].nlen == len && !strncmp(t + n->st[i - 1].pos, s, len)) && optional(t, &n->st[i - 1])) i--;
        if (i && !n->st[i - 1].ch && n->st[i - 1].nlen == len) {
            int k = 0;
            while (k < len && tolow(t[n->st[i - 1].pos + k]) == tolow(s[k])) k++;
            if (k == len) { n->popped = n->st[i - 1].ind - !same_ci(s, len, "html"); n->n = i - 1; return; }
        }
        for (i = n->n; i; i--) if (!n->st[i - 1].ch && n->st[i - 1].nlen == len && !strncmp(t + n->st[i - 1].pos, s, len)) break;
        if (i) {                                    /* uvnitr zustala jina otevrena */
            Open *o = &n->st[n->n - 1];
            while (o > n->st + i && optional(t, o)) o--;
            bad(n, o->pos, o->ch ? "Závorka %s není uzavřená" : "Značka <%s> není uzavřená", t + o->pos, o->ch ? 1 : o->nlen);
            n->popped = n->st[i - 1].ind - 1;
            n->n = i - 1;
        } else bad(n, n->tag, "Značka </%s> nemá začátek", s, len);
        return;
    }
    if (kind != K_PUNCT) return;
    if (c == '(' || c == '[' || c == '{') { push(n, p, 1, c == '(' ? ')' : c == '[' ? ']' : '}', n->ind + 1); return; }
    if (c != ')' && c != ']' && c != '}') return;
    if (n->n && n->st[n->n - 1].ch == c) { n->popped = n->st[--n->n].ind - 1; return; }
    if (n->n && n->st[n->n - 1].ch) bad(n, n->st[n->n - 1].pos, "Závorka %s není uzavřená", t + n->st[n->n - 1].pos, 1);
    else bad(n, p, "Závorka %s je navíc", t + p, 1);
}

int lang_check(const char *t, int len, int lang, char *msg, int size)
{
    static Nest n;
    Lx s = { .lang = lang };
    if (lang == L_KS) {
        int line = script_check(t, msg, size), p = 0;
        if (!line) return -1;
        while (--line > 0 && p < len) { while (p < len && t[p] != '\n') p++; if (p < len) p++; }
        return p;
    }
    memset(&n, 0, sizeof n);
    int opened = 0;
    for (int p = 0, e, kind; p < len && !n.err; p = e) {
        Lx b = s;
        e = lx_next(&s, t, len, p, &kind);
        if (b.lang != L_HTML && s.lang == L_HTML && n.n && n.st[n.n - 1].ch)       /* konec <style>/<script> */
            bad(&n, n.st[n.n - 1].pos, "Závorka %s není uzavřená", t + n.st[n.n - 1].pos, 1);
        if (b.lang == L_CSS && s.lang == L_HTML) b = s;
        nest(&n, &b, t, p, e, kind);
        if ((s.lang == L_HTML && ((s.in == H_QUOT && b.in != H_QUOT) || (s.in == H_COMMENT && b.in != H_COMMENT))) ||
            (s.lang == L_JS && s.in && !b.in) || (s.lang == L_CSS && s.in == C_COMMENT && b.in != C_COMMENT)) opened = p;
        if (kind == K_STR && s.lang != L_HTML && s.in != J_TMPL && b.in != J_TMPL && (e - p < 2 || t[e - 1] != t[p]))
            bad(&n, p, "Text není ukončen uvozovkou", "", 0);
        if (s.lang == L_CSS && kind == K_PUNCT) {
            if (b.in == C_PROP && (t[p] == ';' || t[p] == '}')) bad(&n, p, "Ve vlastnosti chybí dvojtečka", "", 0);
            if (b.in == C_VAL && t[p] == ':' && !b.paren) bad(&n, p, "Na předchozím řádku nejspíš chybí středník", "", 0);
        }
    }
    if (!n.err && s.lang == L_HTML && s.in == H_QUOT) bad(&n, opened, "Hodnota atributu není ukončena uvozovkou", "", 0);
    if (!n.err && ((s.lang == L_HTML && s.in == H_COMMENT) || (s.lang == L_CSS && s.in == C_COMMENT) || (s.lang == L_JS && s.in == J_COMMENT)))
        bad(&n, opened, "Komentář není ukončen", "", 0);
    if (!n.err && s.lang == L_JS && s.in == J_TMPL) bad(&n, opened, "Text ve zpětných uvozovkách není ukončen", "", 0);
    for (int i = n.n; i && !n.err; i--) {
        Open *o = &n.st[i - 1];
        if (!optional(t, o)) bad(&n, o->pos, o->ch ? "Závorka %s není uzavřená" : "Značka <%s> není uzavřená", t + o->pos, o->ch ? 1 : o->nlen);
    }
    if (!n.err) return -1;
    strlcpy(msg, n.err, size);
    return n.epos;
}

/* odsadi radky podle zanoreni, jinak do textu nesaha */
int lang_format(const char *t, int len, int lang, char *out, int max)
{
    static Nest n;
    Lx s = { .lang = lang };
    int o = 0, step = lang == L_KS ? 4 : 2;
    memset(&n, 0, sizeof n);
    for (int p = 0; p < len;) {
        int e = p, q, kind;
        while (e < len && t[e] != '\n') e++;
        bool raw = (s.lang == L_HTML && (s.in == H_COMMENT || s.in == H_QUOT)) || (s.lang == L_JS && s.in) || (s.lang == L_CSS && s.in == C_COMMENT);
        for (int i = 0; i < n.n; i++)
            if (!n.st[i].ch && in_list("pre textarea", t + n.st[i].pos, n.st[i].nlen)) raw = true;
        q = p;
        if (!raw) while (q < e && (t[q] == ' ' || t[q] == '\t')) q++;
        int ind = n.n ? n.st[n.n - 1].ind : 0, end = e;
        if (!raw && q < e && ((s.lang == L_HTML && s.in == H_TAG) || (s.lang == L_CSS && s.in == C_VAL) || (s.lang == L_JS && t[q] == '.'))) ind++;
        n.ind = ind;
        bool lead = true;
        for (int i = q, k; i < e; i = k) {
            Lx b = s;
            int depth = n.n;
            k = lx_next(&s, t, len, i, &kind);
            if (b.lang != L_HTML && s.lang == L_HTML) b = s;
            nest(&n, &b, t, i, k, kind);
            if (!lead || t[i] == ' ' || t[i] == '\t') continue;
            if (n.n < depth || n.again) { ind = n.ind = n.popped; n.again = false; }
            else if (s.lang != L_HTML || s.in == H_TEXT) lead = false;
        }
        if (e < len) lx_next(&s, t, len, e, &kind);
        if (ind < 0) ind = 0;
        if (!raw) while (end > q && (t[end - 1] == ' ' || t[end - 1] == '\t')) end--;
        if (o + ind * step + end - q + 1 > max) return -1;
        if (!raw && end > q) for (int i = 0; i < ind * step; i++) out[o++] = ' ';
        memcpy(out + o, t + q, end - q);
        o += end - q;
        if (e < len) out[o++] = '\n';
        p = e + 1;
    }
    return o;
}

/* ---- zkratky: ul>li.polozka*3>a{Odkaz $} ---- */
typedef struct { char tag[24], id[24], cls[64], attr[96], text[96]; int mult, child, next; } El;
static El els[64];
static int nels, climb, depth_ab;
static const char *ap, *aend;
static bool abad;

static void take(char *d, int size, char stop)      /* do uzaviraci zavorky */
{
    int n = strlen(d);
    for (; ap < aend && *ap != stop; ap++) if (n < size - 1) d[n++] = *ap;
    d[n] = 0;
    if (ap < aend) ap++; else abad = true;
}

static void word(char *d, int size)
{
    int n = strlen(d);
    while (ap < aend && (wordch(*ap) || *ap == '-' || *ap == '$')) { if (n < size - 1) d[n++] = *ap; ap++; }
    d[n] = 0;
}

static int chain(void)
{
    int first = -1, last = -1;
    if (++depth_ab > 20) { abad = true; return -1; }
    while (!abad) {
        int i = nels;
        if (nels == 64) { abad = true; break; }
        El *e = &els[nels++];
        memset(e, 0, sizeof *e);
        e->mult = 1;
        e->child = e->next = -1;
        const char *s = ap;
        if (ap < aend && *ap == '(') {              /* skupina = prvek bez znacky */
            ap++;
            e->tag[0] = '(';
            e->child = chain();
            climb = 0;
            if (ap < aend && *ap == ')') ap++; else abad = true;
        } else {
            word(e->tag, sizeof e->tag);
            for (bool more = true; more && ap < aend;) switch (*ap) {
            case '#': ap++; word(e->id, sizeof e->id); break;
            case '.': ap++; if (e->cls[0]) strlcpy(e->cls + strlen(e->cls), " ", 2); word(e->cls, sizeof e->cls); break;
            case '[': ap++; take(e->attr, sizeof e->attr, ']'); break;
            case '{': ap++; take(e->text, sizeof e->text, '}'); break;
            default: more = false;
            }
        }
        if (ap == s) { abad = true; break; }
        if (ap < aend && *ap == '*') {
            for (ap++, e->mult = 0; ap < aend && isdig(*ap); ap++) e->mult = e->mult * 10 + *ap - '0';
            if (e->mult < 1 || e->mult > 100) { abad = true; break; }
        }
        if (last >= 0) els[last].next = i; else first = i;
        last = i;
        if (ap < aend && *ap == '>') {
            ap++;
            e->child = chain();
            if (climb) { if (--climb) break; continue; }        /* ^ = o uroven vys */
        }
        if (ap < aend && *ap == '+') { ap++; continue; }
        if (ap < aend && *ap == '^') { while (ap < aend && *ap == '^') { climb++; ap++; } break; }
        break;
    }
    depth_ab--;
    return first;
}

static char *xo;
static int  xn, xmax, xcur;
static void emit(const char *s, int num)            /* $ = poradove cislo */
{
    char b[12];
    for (; *s; s++) {
        if (*s == '$' && num) { snprintf(b, sizeof b, "%d", num); for (char *p = b; *p; p++) if (xn < xmax) xo[xn++] = *p; }
        else if (xn < xmax) xo[xn++] = *s; else abad = true;
    }
}
static void attrs(const char *a, int num)           /* hodnoty bez uvozovek do nich zabalit */
{
    bool open = false, quote = false;
    for (char c[2] = { 0 }; *a; a++) {
        c[0] = *a;
        if (*a == '"') quote = !quote;
        if (open && *a == ' ') { emit("\"", 0); open = false; }
        emit(c, num);
        if (*a == '=' && !quote && a[1] != '"') { emit("\"", 0); open = true; }
    }
    if (open) emit("\"", 0);
}
static void line(int ind) { if (xn) emit("\n", 0); for (int i = 0; i < ind; i++) emit("  ", 0); }

static void element(int i, int ind, const char *parent, int num)
{
    static const struct { const char *tag, *attr; } def[] = {
        { "a", "href=\"\"" }, { "img", "src=\"\" alt=\"\"" }, { "input", "type=\"text\" name=\"\"" }, { "link", "rel=\"stylesheet\" href=\"\"" },
        { "script", "src=\"\"" }, { "form", "action=\"\" method=\"post\"" }, { "label", "for=\"\"" }, { "button", "type=\"button\"" },
        { "iframe", "src=\"\"" }, { "video", "src=\"\" controls" }, { "select", "name=\"\"" }, { "textarea", "name=\"\" rows=\"4\"" },
        { "meta", "name=\"\" content=\"\"" },
    };
    for (; i >= 0; i = els[i].next) for (int k = 1; k <= els[i].mult && !abad; k++) {
        El *e = &els[i];
        int m = e->mult > 1 ? k : num;
        if (e->tag[0] == '(') { element(e->child, ind, parent, m); continue; }
        const char *tag = e->tag[0] ? !strcmp(e->tag, "btn") ? "button" : e->tag
                        : in_list("ul ol", parent, strlen(parent)) ? "li" : !strcmp(parent, "table") ? "tr" : !strcmp(parent, "tr") ? "td"
                        : !strcmp(parent, "select") ? "option" : "div";
        line(ind);
        emit("<", 0); emit(tag, m);
        if (e->id[0]) { emit(" id=\"", 0); emit(e->id, m); emit("\"", 0); }
        if (e->cls[0]) { emit(" class=\"", 0); emit(e->cls, m); emit("\"", 0); }
        const char *a = e->attr;
        for (unsigned d = 0; d < sizeof def / sizeof *def && !*a; d++) if (!strcmp(def[d].tag, tag)) a = def[d].attr;
        if (*a) {
            emit(" ", 0);
            int s = xn;
            attrs(a, m);
            for (; s + 1 < xn && xcur < 0; s++) if (xo[s] == '"' && xo[s + 1] == '"') xcur = s + 1;    /* prvni prazdna hodnota */
        }
        emit(">", 0);
        if (lang_void(tag, strlen(tag))) continue;
        emit(e->text, m);
        if (e->child >= 0) { element(e->child, ind + 1, tag, m); line(ind); }
        else if (!e->text[0] && xcur < 0) xcur = xn;
        emit("</", 0); emit(tag, m); emit(">", 0);
    }
}

static bool html_tag(const char *s, int n)
{
    return in_list("html head body title meta link style script div span p a img h1 h2 h3 h4 h5 h6 ul ol li dl dt dd table thead tbody "
        "tfoot tr td th form input button btn label select option optgroup textarea fieldset legend header footer nav main section article "
        "aside figure figcaption picture source video audio iframe canvas svg br hr strong em b i u small mark code pre blockquote details "
        "summary dialog template time progress meter output datalist address kbd sub sup", s, n);
}

static int expand_css(const char *s, int n, char *out, int max)
{
    static const char *const t[] = { "m margin", "mt margin-top", "mr margin-right", "mb margin-bottom", "ml margin-left", "p padding",
        "pt padding-top", "pr padding-right", "pb padding-bottom", "pl padding-left", "w width", "h height", "maw max-width",
        "miw min-width", "mah max-height", "mih min-height", "fz font-size", "fw font-weight", "lh line-height", "br border-radius",
        "t top", "r right", "b bottom", "l left", "z z-index", "o opacity", "g gap", "bw border-width", "ls letter-spacing",
        "fl flex", "or order" };
    static const char *const full[] = { "db display: block", "dn display: none", "df display: flex", "dg display: grid",
        "dib display: inline-block", "dif display: inline-flex", "tac text-align: center", "tal text-align: left", "tar text-align: right",
        "tdn text-decoration: none", "ttu text-transform: uppercase", "poa position: absolute", "por position: relative",
        "pof position: fixed", "pos position: sticky", "oh overflow: hidden", "oa overflow: auto", "cup cursor: pointer",
        "jcc justify-content: center", "jcsb justify-content: space-between", "aic align-items: center", "fdc flex-direction: column",
        "fww flex-wrap: wrap", "mxa margin: 0 auto", "bn border: none", "bsbb box-sizing: border-box", "lsn list-style: none",
        "fwb font-weight: bold", "bd border: 1px solid #ccc", "bgc background-color: #", "bg background: #", "c color: #",
        "ff font-family: system-ui, sans-serif", "tr transition: 0.2s", "bs box-shadow: 0 2px 8px #0003" };
    int k = 0;
    while (k < n && s[k] >= 'a' && s[k] <= 'z') k++;
    if (k == n) {
        for (unsigned i = 0; i < sizeof full / sizeof *full; i++) {
            const char *sp = strchr(full[i], ' ');
            if (sp - full[i] == n && !strncmp(full[i], s, n)) return snprintf(out, max, "%s;", sp + 1);
        }
        return 0;
    }
    for (unsigned i = 0; i < sizeof t / sizeof *t; i++) {
        const char *sp = strchr(t[i], ' ');
        if (sp - t[i] != k || strncmp(t[i], s, k)) continue;
        int o = snprintf(out, max, "%s:", sp + 1);
        bool plain = strchr("zo", s[0]) || !strncmp(t[i], "fw ", 3) || !strncmp(t[i], "lh ", 3) || !strncmp(t[i], "fl ", 3);
        for (int p = k; p < n && o < max - 16;) {   /* m10-20 = 10px 20px */
            int b = p;
            if (s[p] == '-' && p == k) p++;
            while (p < n && (isdig(s[p]) || s[p] == '.')) p++;
            if (p == b || !isdig(s[p - 1])) return 0;
            out[o++] = ' ';
            memcpy(out + o, s + b, p - b);
            o += p - b;
            const char *unit = p < n && s[p] == 'p' ? "%" : p < n && s[p] == 'e' ? "em" : p < n && s[p] == 'r' ? "rem" : NULL;
            if (unit) p++;
            if (unit || (!plain && !(p - b == 1 && s[b] == '0'))) { strlcpy(out + o, unit ? unit : "px", 4); o += strlen(out + o); }
            if (p < n && s[p] == '-') p++; else if (p < n) return 0;
        }
        strlcpy(out + o, ";", 2);
        return o + 1;
    }
    return 0;
}

int lang_expand(const char *s, int n, int lang, char *out, int max, int *cur)
{
    *cur = -1;
    if (n < 1) return 0;
    if (lang == L_CSS) {
        int r = expand_css(s, n, out, max);
        if (r > 1 && out[r - 2] == '#') *cur = r - 1;
        return r;
    }
    if (lang != L_HTML) return 0;
    if (n == 1 && *s == '!') {
        static const char page[] = "<!doctype html>\n<html lang=\"cs\">\n<head>\n  <meta charset=\"utf-8\">\n"
            "  <meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n  <title>Stránka</title>\n"
            "  <link rel=\"stylesheet\" href=\"style.css\">\n</head>\n<body>\n  ";
        strlcpy(out, page, max);
        *cur = strlen(out);
        strlcpy(out + *cur, "\n</body>\n</html>\n", max - *cur);
        return strlen(out);
    }
    int k = 0;
    while (k < n && wordch(s[k])) k++;
    if (k ? !html_tag(s, k) : !strchr(".#(", *s)) return 0;
    if (!k && n < 2) return 0;
    ap = s; aend = s + n;
    nels = climb = depth_ab = 0;
    abad = false;
    int first = chain();
    if (abad || ap != aend || first < 0) return 0;
    xo = out; xn = 0; xmax = max; xcur = -1;
    element(first, 0, "", 0);
    if (abad) return 0;
    *cur = xcur;
    return xn;
}
