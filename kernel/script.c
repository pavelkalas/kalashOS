/* KalashScript - interpret skriptu .KS
 *
 * Text -> strom (Node) -> primo provadeni. Hodnoty: cislo (32 bit), text, pole, mapa, null.
 * Texty, pole a mapy maji pocitadlo odkazu. Pamet je ze spolecneho bloku, ktery se po
 * skonceni nejvyssiho skriptu cely zahodi, takze chyba (longjmp) nic neztrati. */
#include "kernel.h"

/* ---- pamet: bloky velikosti 2^k ---- */
#define POOL (8u * 1024 * 1024)
#define MAXSTR (1024 * 1024)
#define MAXARGS 16
typedef struct { u8 *base; u32 size, top; void *bucket[24]; } Pool;
static u8    main_mem[POOL] __attribute__((aligned(16)));
static Pool  main_pool = { main_mem, POOL, 0, { 0 } }, *pool = &main_pool;      /* terminal KalashScriptu ma vlastni */

enum { V_NULL, V_INT, V_STR, V_ARR, V_MAP };
typedef struct Arr Arr;
typedef struct Map Map;
typedef struct { int ref, len; char d[]; } Str;
typedef struct { u8 t; union { int i; Str *s; Arr *a; Map *m; }; } V;
struct Arr { int ref, n, cap; V *v; };
struct Map { int ref; Arr *k, *v; };                /* klice (texty) a hodnoty v poradi vlozeni */

enum { N_CONST, N_VAR, N_BIN, N_AND, N_OR, N_NOT, N_NEG, N_CALL, N_INDEX, N_LIST, N_ASSIGN,
       N_IF, N_WHILE, N_FOR, N_EACH, N_BLOCK, N_RETURN, N_BREAK, N_CONTINUE, N_FUNC,
       N_COND, N_MAP, N_TRY };
typedef struct Node {
    u8 type, local;
    u16 op;
    int line;
    const char *name;
    V val;
    struct Node *a, *b, *c, *d, *next;
    struct Node *fn;                                /* N_CALL: nalezena funkce */
    int bi;                                         /* N_CALL: vestavena + 1 */
    struct Node *all;                               /* vsechny uzly od zacatku rozboru */
} Node;

typedef struct { const char **name; V *val; int n, cap; } Env;
enum { T_EOF, T_NL, T_NUM, T_STR, T_NAME, T_OP };

typedef struct Try { void *jb[5]; struct Try *up; Env *env; int depth; } Try;

typedef struct State {
    void *jb[5];
    const char *src, *p, *file;
    int tok, op, num, line, nest, depth;
    const char *name;
    Str *str;
    char **names;
    int nnames;
    Node *funcs;
    Env globals, *env;
    V ret;
    Arr *args;
    bool ended;                                     /* exit() - neni to chyba */
    bool repl, quiet, kept;                         /* terminal; jen kontrola; radek definoval funkci */
    Node *all;
    Pool *pool;
    Try *tr;                                        /* nejblizsi try { } */
    char err[200];
    struct State *up;
} State;

static State *S;
int script_error_line;
bool script_stopped;
static u32 seed;

static void raise(const char *m, bool fatal) __attribute__((noreturn));
static void raise(const char *m, bool fatal)
{
    if (S->tr && !fatal) {
        strlcpy(S->err, m, sizeof S->err);
        __builtin_longjmp(S->tr->jb, 1);
    }
    script_error_line = S->line;
    script_stopped = fatal;
    if (S->quiet) { strlcpy(S->err, m, sizeof S->err); __builtin_longjmp(S->jb, 1); }
    if (term_x) kerr("\n");
    if (S->repl) kerr("%s\n", m);
    else kerr("%s, řádek %d: %s\n", S->file, S->line, m);
    __builtin_longjmp(S->jb, 1);
}

static void die(const char *fmt, ...) __attribute__((noreturn, format(printf, 1, 2)));
static void die(const char *fmt, ...)
{
    char m[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(m, sizeof m, fmt, ap);
    va_end(ap);
    raise(m, false);
}

/* Ctrl+C nejde zachytit pres try */
static void stop(void) __attribute__((noreturn));
static void stop(void) { raise("Přerušeno klávesou Ctrl+C", true); }

static void *mem(u32 n)
{
    int k = 5;
    while ((1u << k) < n + 8) if (++k >= 23) die("Příliš velký blok paměti");
    u32 *p = pool->bucket[k];
    if (p) pool->bucket[k] = *(void **)(p + 2);
    else {
        if (pool->top + (1u << k) > pool->size) die("Došla paměť pro skripty");
        p = (u32 *)(pool->base + pool->top);
        pool->top += 1u << k;
        p[0] = k;
    }
    memset(p + 2, 0, n);
    return p + 2;
}

static void mfree(void *q)
{
    if (!q) return;
    u32 k = ((u32 *)q)[-2];
    *(void **)q = pool->bucket[k];
    pool->bucket[k] = (u32 *)q - 2;
}

/* ---- hodnoty ---- */
static V vint(int i) { return (V){ .t = V_INT, .i = i }; }
static V vnull(void) { return (V){ .t = V_NULL }; }

static Str *snew(int len)
{
    if (len > MAXSTR) die("Text je příliš dlouhý (max. 1 MB)");
    Str *s = mem(sizeof *s + len + 1);
    s->ref = 1;
    s->len = len;
    return s;
}

static V vstrn(const char *p, int n)
{
    V v = { .t = V_STR };
    v.s = snew(n);
    memcpy(v.s->d, p, n);
    return v;
}
static V vstr(const char *p) { return vstrn(p, strlen(p)); }

static V varr(int cap)
{
    V v = { .t = V_ARR };
    v.a = mem(sizeof(Arr));
    v.a->ref = 1;
    v.a->cap = cap < 4 ? 4 : cap;
    v.a->v = mem(v.a->cap * sizeof(V));
    return v;
}

static V keep(V v)
{
    if (v.t == V_STR) v.s->ref++;
    else if (v.t == V_ARR) v.a->ref++;
    else if (v.t == V_MAP) v.m->ref++;
    return v;
}

static void drop(V v)
{
    if (v.t == V_STR) { if (!--v.s->ref) mfree(v.s); }
    else if (v.t == V_ARR && !--v.a->ref) {
        for (int i = 0; i < v.a->n; i++) drop(v.a->v[i]);
        mfree(v.a->v);
        mfree(v.a);
    } else if (v.t == V_MAP && !--v.m->ref) {
        drop((V){ .t = V_ARR, .a = v.m->k });
        drop((V){ .t = V_ARR, .a = v.m->v });
        mfree(v.m);
    }
}

static void apush(Arr *a, V v)                      /* prebira v */
{
    if (a->n == a->cap) {
        V *n = mem(a->cap * 2 * sizeof(V));
        memcpy(n, a->v, a->n * sizeof(V));
        mfree(a->v);
        a->v = n;
        a->cap *= 2;
    }
    a->v[a->n++] = v;
}

static V vmap(void)
{
    V v = { .t = V_MAP };
    v.m = mem(sizeof(Map));
    v.m->ref = 1;
    v.m->k = varr(8).a;
    v.m->v = varr(8).a;
    return v;
}

static int mfind(const Map *m, const Str *k)
{
    for (int i = 0; i < m->k->n; i++) {
        const Str *x = m->k->v[i].s;
        if (x == k || (x->len == k->len && !memcmp(x->d, k->d, k->len))) return i;
    }
    return -1;
}

static void mset(Map *m, Str *k, V v)               /* prebira v, klic si podrzi */
{
    int i = mfind(m, k);
    if (i < 0) { apush(m->k, keep((V){ .t = V_STR, .s = k })); apush(m->v, v); return; }
    V old = m->v->v[i];
    m->v->v[i] = v;
    drop(old);
}

static bool truth(V v) { return v.t == V_MAP ? v.m->k->n > 0 : v.t == V_INT ? v.i != 0 : v.t == V_STR ? v.s->len > 0 : v.t == V_ARR ? v.a->n > 0 : false; }

static V concat(const char *a, int an, const char *b, int bn)
{
    V r = { .t = V_STR };
    r.s = snew(an + bn);
    memcpy(r.s->d, a, an);
    memcpy(r.s->d + an, b, bn);
    return r;
}

static V append(V a, const char *b, int bn)         /* spotrebuje a */
{
    V r = concat(a.s->d, a.s->len, b, bn);
    drop(a);
    return r;
}

static V tostr(V v, int level)                      /* nova hodnota, v zustava */
{
    char b[16];
    if (v.t == V_STR) return keep(v);
    if (v.t == V_NULL) return vstr("null");
    if (v.t == V_INT) { snprintf(b, sizeof b, "%d", v.i); return vstr(b); }
    if (level > 4) return vstr(v.t == V_MAP ? "{...}" : "[...]");
    if (v.t == V_MAP) {
        V r = vstr("{");
        for (int i = 0; i < v.m->k->n; i++) {
            Str *k = v.m->k->v[i].s;
            if (i) r = append(r, ", ", 2);
            r = append(r, k->d, k->len);
            r = append(r, ": ", 2);
            V e = tostr(v.m->v->v[i], level + 1);
            r = append(r, e.s->d, e.s->len);
            drop(e);
        }
        return append(r, "}", 1);
    }
    V r = vstr("[");
    for (int i = 0; i < v.a->n; i++) {
        if (i) r = append(r, ", ", 2);
        V e = tostr(v.a->v[i], level + 1);
        r = append(r, e.s->d, e.s->len);
        drop(e);
    }
    return append(r, "]", 1);
}

static const char *tname(V v) { static const char *n[] = { "null", "číslo", "text", "pole", "mapa" }; return n[v.t]; }

static int scmp(const Str *a, const Str *b)
{
    int n = a->len < b->len ? a->len : b->len, c = memcmp(a->d, b->d, n);
    return c ? c : a->len - b->len;
}

static bool equal(V a, V b)
{
    if (a.t != b.t) return false;
    return a.t == V_INT ? a.i == b.i : a.t == V_STR ? !scmp(a.s, b.s) : a.t == V_ARR ? a.a == b.a : a.t == V_MAP ? a.m == b.m : true;
}

/* ---- lexer ---- */
static const char *const keywords[] = { "if", "else", "while", "for", "to", "step", "in", "func", "return", "break",
    "continue", "let", "and", "or", "not", "true", "false", "null", "try", "catch", NULL };

bool script_keyword(const char *s, int len)
{
    for (int i = 0; keywords[i]; i++)
        if ((int)strlen(keywords[i]) == len && !strncmp(keywords[i], s, len)) return true;
    return false;
}

static bool alpha(u8 c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || toup(c) != tolow(c); }

static const char *intern(const char *s, int len)
{
    for (int i = 0; i < S->nnames; i++)
        if (!strncmp(S->names[i], s, len) && !S->names[i][len]) return S->names[i];
    if (S->nnames >= 1024) die("Příliš mnoho různých jmen (max. 1024)");
    char *n = mem(len + 1);
    memcpy(n, s, len);
    return S->names[S->nnames++] = n;
}

static int hexval(u8 c) { c = toup(c); return isdig(c) ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

static void next(void)
{
    const char *p = S->p;
    for (;;) {
        if (*p == ' ' || *p == '\t' || *p == '\r') p++;
        else if (*p == '\n' && S->nest) { S->line++; p++; }
        else if (*p == '#' || (*p == '/' && p[1] == '/')) while (*p && *p != '\n') p++;
        else break;
    }
    if (!*p) S->tok = T_EOF;
    else if (*p == '\n' || *p == ';') { S->tok = T_NL; S->op = *p++; }
    else if (isdig(*p)) {
        u32 n = 0;
        if (*p == '0' && (p[1] == 'x' || p[1] == 'X')) for (p += 2; hexval(*p) >= 0; p++) n = n * 16 + hexval(*p);
        else for (; isdig(*p); p++) n = n * 10 + (*p - '0');
        if (alpha(*p)) die("Neplatné číslo");
        if (*p == '.' && isdig(p[1])) die("Desetinná čísla jazyk neumí, jen celá");
        S->tok = T_NUM;
        S->num = n;
    } else if (alpha(*p)) {
        const char *s = p;
        while (alpha(*p) || isdig(*p)) p++;
        S->tok = T_NAME;
        S->name = intern(s, p - s);
    } else if (*p == '"' || *p == '\'') {
        char q = *p++;
        const char *e = p;
        while (*e && *e != q && *e != '\n') e += *e == '\\' && q == '"' && e[1] && e[1] != '\n' ? 2 : 1;
        if (*e != q) die("Text není ukončen uvozovkou");
        S->str = snew(e - p);
        int n = 0;
        for (; p < e; p++) {
            char c = *p;
            if (c == '\\' && q == '"') {
                c = *++p;
                if (c == 'n') c = '\n';
                else if (c == 't') c = '\t';
                else if (c == 'x' && hexval(p[1]) >= 0 && hexval(p[2]) >= 0) { c = hexval(p[1]) << 4 | hexval(p[2]); p += 2; }
                else if (c != '\\' && c != '"' && c != '\'') die("Neznámá sekvence \\%c (zpětné lomítko se píše \\\\)", c);
            }
            S->str->d[n++] = c;
        }
        S->str->d[n] = 0;
        S->str->len = n;
        p = e + 1;
        S->tok = T_STR;
    } else {
        S->tok = T_OP;
        S->op = (u8)*p++;
        if (*p == '=' && strchr("=!<>+-*/%", S->op)) S->op |= *p++ << 8;
        else if ((*p == '&' && S->op == '&') || (*p == '|' && S->op == '|')) S->op |= *p++ << 8;
    }
    S->p = p;
}

#define OP2(a, b) ((a) | (b) << 8)
static bool isop(int op) { return S->tok == T_OP && S->op == op; }
static bool iskw(const char *k) { return S->tok == T_NAME && !strcmp(S->name, k); }
static void skip_nl(void) { while (S->tok == T_NL) { if (S->op == '\n') S->line++; next(); } }

static void need_op(int op)
{
    if (!isop(op)) die("Očekávám '%c'", op);
    next();
}
static void open(void) { S->nest++; next(); }
static void close(int op)
{
    if (!isop(op)) die("Chybí '%c'", op);
    S->nest--;
    next();
}

/* ---- parser ---- */
static Node *node(int type)
{
    Node *n = mem(sizeof *n);
    n->type = type;
    n->line = S->line;
    n->all = S->all;
    S->all = n;
    return n;
}

static Node *expr(void);
static Node *block(void);

static Node *list_until(int end)                    /* a, b, c<end> */
{
    Node *first = NULL, **t = &first;
    while (!isop(end)) {
        *t = expr();
        t = &(*t)->next;
        if (!isop(',')) break;
        next();
    }
    close(end);
    return first;
}

static Node *primary(void)
{
    Node *n;
    if (S->tok == T_NUM) { n = node(N_CONST); n->val = vint(S->num); next(); }
    else if (S->tok == T_STR) { n = node(N_CONST); n->val.t = V_STR; n->val.s = S->str; next(); }
    else if (isop('(')) { open(); n = expr(); close(')'); }
    else if (isop('[')) { n = node(N_LIST); open(); n->a = list_until(']'); }
    else if (isop('{')) {                           /* mapa { klic: hodnota, "text": hodnota } */
        n = node(N_MAP);
        open();
        for (Node **t = &n->a; !isop('}');) {
            Node *e = node(N_CONST);
            char b[16];
            if (S->tok == T_NAME) e->val = vstr(S->name);
            else if (S->tok == T_STR) e->val = (V){ .t = V_STR, .s = S->str };
            else if (S->tok == T_NUM) { snprintf(b, sizeof b, "%d", S->num); e->val = vstr(b); }
            else die("Očekávám klíč mapy");
            next();
            need_op(':');
            e->a = expr();
            *t = e;
            t = &e->next;
            if (!isop(',')) break;
            next();
        }
        close('}');
    }
    else if (iskw("true") || iskw("false")) { n = node(N_CONST); n->val = vint(iskw("true")); next(); }
    else if (iskw("null")) { n = node(N_CONST); next(); }
    else if (S->tok == T_NAME) {
        if (script_keyword(S->name, strlen(S->name))) die("Nečekané slovo '%s'", S->name);
        n = node(N_VAR);
        n->name = S->name;
        next();
        if (isop('(')) { n->type = N_CALL; open(); n->a = list_until(')'); }
    } else if (S->tok == T_OP) die("Nečekaný znak '%c'", S->op & 0xFF);
    else die("Neúplný výraz");
    while (isop('[') || isop('.')) {
        Node *x = node(N_INDEX);
        x->a = n;
        if (isop('[')) { open(); x->b = expr(); close(']'); }
        else {                                      /* m.klic = m["klic"] */
            next();
            if (S->tok != T_NAME) die("Za tečkou očekávám klíč mapy");
            x->b = node(N_CONST);
            x->b->val = vstr(S->name);
            next();
        }
        n = x;
    }
    return n;
}

static Node *unary(void)
{
    if (!isop('-')) return primary();
    Node *n = node(N_NEG);
    next();
    if (++S->depth > 200) die("Příliš složitý výraz");
    n->a = unary();
    S->depth--;
    return n;
}

static int level(void)
{
    if (S->tok != T_OP) return 0;
    switch (S->op) {
    case '*': case '/': case '%': return 3;
    case '+': case '-': return 2;
    case '<': case '>': case OP2('=', '='): case OP2('!', '='): case OP2('<', '='): case OP2('>', '='): return 1;
    }
    return 0;
}

static Node *binary(int min)
{
    Node *l = unary();
    for (int p; (p = level()) >= min && p;) {
        Node *n = node(N_BIN);
        n->op = S->op;
        next();
        skip_nl();
        n->a = l;
        n->b = binary(p + 1);
        l = n;
    }
    return l;
}

static Node *not_expr(void)
{
    if (!iskw("not") && !isop('!')) return binary(1);
    Node *n = node(N_NOT);
    next();
    if (++S->depth > 200) die("Příliš složitý výraz");
    n->a = not_expr();
    S->depth--;
    return n;
}

static Node *and_expr(void)
{
    Node *l = not_expr();
    while (iskw("and") || isop(OP2('&', '&'))) {
        Node *n = node(N_AND);
        next(); skip_nl();
        n->a = l;
        n->b = not_expr();
        l = n;
    }
    return l;
}

static Node *expr(void)
{
    if (++S->depth > 200) die("Příliš složitý výraz");
    Node *l = and_expr();
    while (iskw("or") || isop(OP2('|', '|'))) {
        Node *n = node(N_OR);
        next(); skip_nl();
        n->a = l;
        n->b = and_expr();
        l = n;
    }
    if (isop('?')) {                                /* podminka ? ano : ne */
        Node *n = node(N_COND);
        next(); skip_nl();
        n->a = l;
        n->b = expr();
        skip_nl();
        need_op(':');
        skip_nl();
        n->c = expr();
        l = n;
    }
    S->depth--;
    return l;
}

static const char *new_name(void)
{
    if (S->tok != T_NAME || script_keyword(S->name, strlen(S->name))) die("Očekávám jméno");
    const char *n = S->name;
    next();
    return n;
}

static Node *statement(bool top)
{
    Node *n;
    if (iskw("if")) {
        n = node(N_IF);
        next();
        n->a = expr();
        n->b = block();
        const char *p = S->p;                       /* else muze byt az na dalsim radku */
        int tok = S->tok, op = S->op, line = S->line;
        skip_nl();
        if (iskw("else")) {
            next();
            n->c = iskw("if") ? statement(false) : block();
        } else { S->p = p; S->tok = tok; S->op = op; S->line = line; }
        return n;
    }
    if (iskw("try")) {
        n = node(N_TRY);
        next();
        n->a = block();
        skip_nl();
        if (!iskw("catch")) die("Za blokem try chybí catch");
        next();
        if (!isop('{')) n->name = new_name();
        n->b = block();
        return n;
    }
    if (iskw("while")) { n = node(N_WHILE); next(); n->a = expr(); n->b = block(); return n; }
    if (iskw("for")) {
        n = node(N_FOR);
        next();
        n->name = new_name();
        if (iskw("in")) { n->type = N_EACH; next(); n->a = expr(); }
        else {
            need_op('=');
            n->a = expr();
            if (!iskw("to")) die("Ve for chybí 'to'");
            next();
            n->b = expr();
            if (iskw("step")) { next(); n->c = expr(); }
        }
        n->d = block();
        return n;
    }
    if (iskw("func")) {
        if (!top) die("Funkci lze definovat jen mimo jiné bloky");
        n = node(N_FUNC);
        const char *from = S->p - 4;                /* i se slovem func */
        next();
        n->name = new_name();
        Node *old = S->funcs;
        while (old && old->name != n->name) old = old->next;
        if (old && !S->repl) die("Funkce %s už existuje", n->name);
        if (!isop('(')) die("Za jménem funkce chybí '('");
        open();
        n->a = list_until(')');
        for (Node *a = n->a; a; a = a->next) { if (a->type != N_VAR) die("Parametr musí být jméno"); n->op++; }
        n->b = block();
        S->kept = true;
        if (S->repl) {                              /* zapis funkce pro obnoveni relace */
            const char *end = S->p;
            while (end > from && end[-1] != '}') end--;
            V text = vstrn(from, end - from);
            Node *f = old ? old : n;
            drop(f->val);
            f->val = text;
        }
        if (old) { old->a = n->a; old->b = n->b; old->op = n->op; }     /* v terminalu lze funkci zadat znovu */
        else { n->next = S->funcs; S->funcs = n; }
        return node(N_BLOCK);
    }
    if (iskw("return")) {
        n = node(N_RETURN);
        next();
        if (S->tok != T_NL && S->tok != T_EOF && !isop('}')) n->a = expr();
        return n;
    }
    if (iskw("break")) { n = node(N_BREAK); next(); return n; }
    if (iskw("continue")) { n = node(N_CONTINUE); next(); return n; }
    bool let = iskw("let");
    if (let) next();
    Node *l = expr();
    int op = S->tok == T_OP ? S->op : 0;
    if (op == '=' || (op >> 8 == '=' && strchr("+-*/%", op & 0xFF))) {
        if (l->type != N_VAR && l->type != N_INDEX) die("Vlevo od = musí být proměnná, prvek pole nebo klíč mapy");
        n = node(N_ASSIGN);
        n->local = let;
        n->op = op == '=' ? 0 : op & 0xFF;
        next();
        n->a = l;
        n->b = expr();
        return n;
    }
    if (let) die("Za let chybí =");
    return l;
}

static Node *statements(bool top)
{
    Node *b = node(N_BLOCK), **t = &b->a;
    for (;;) {
        skip_nl();
        if (S->tok == T_EOF || (!top && isop('}'))) return b;
        *t = statement(top);
        t = &(*t)->next;
        if (S->tok != T_NL && S->tok != T_EOF && !(isop('}') && !top)) die("Očekávám konec řádku");
    }
}

static Node *block(void)
{
    skip_nl();
    if (!isop('{')) die("Očekávám '{'");
    if (++S->depth > 100) die("Příliš hluboko vnořené bloky");
    int line = S->line;
    next();
    Node *b = statements(false);
    if (!isop('}')) { S->line = line; die("Blok není ukončen znakem '}'"); }
    next();
    S->depth--;
    return b;
}

/* ---- promenne ---- */
static V *env_find(Env *e, const char *name)
{
    for (int i = e->n - 1; i >= 0; i--) if (e->name[i] == name) return &e->val[i];
    return NULL;
}

static V *lookup(const char *name)
{
    V *v = env_find(S->env, name);
    return v || S->env == &S->globals ? v : env_find(&S->globals, name);
}

static V *env_add(Env *e, const char *name)
{
    if (e->n == e->cap) {
        int c = e->cap ? e->cap * 2 : 8;
        const char **n = mem(c * sizeof *n);
        V *v = mem(c * sizeof *v);
        if (e->n) { memcpy(n, e->name, e->n * sizeof *n); memcpy(v, e->val, e->n * sizeof *v); }
        mfree(e->name);
        mfree(e->val);
        e->name = n; e->val = v; e->cap = c;
    }
    e->name[e->n] = name;
    e->val[e->n] = vnull();
    return &e->val[e->n++];
}

static void set_var(const char *name, V v, bool local)      /* prebira v */
{
    V *p = local ? env_find(S->env, name) : lookup(name);
    if (!p) p = env_add(S->env, name);
    V old = *p;
    *p = v;
    drop(old);
}

/* ---- vyhodnoceni ---- */
typedef V (*Builtin)(V *a, int n);
typedef struct { const char *name; int min, max; Builtin fn; } BI;
static const BI builtins[];
static int nbuiltins(void);
static V eval(Node *n);
enum { F_NONE, F_BREAK, F_CONTINUE, F_RETURN };
static int exec(Node *n);

static void tick(void)                              /* mezi prikazy: Ctrl+C a blikani */
{
    static u32 last;
    if (kbd_break) stop();
    if (ticks != last) { last = ticks; ui_idle(); }
}

static V binop(int op, V a, V b)                    /* spotrebuje a, b */
{
    V r;
    if (op == OP2('=', '=') || op == OP2('!', '=')) r = vint(equal(a, b) == (op == OP2('=', '=')));
    else if (op == '+' && (a.t == V_STR || b.t == V_STR)) {
        V x = tostr(a, 0), y = tostr(b, 0);
        r = concat(x.s->d, x.s->len, y.s->d, y.s->len);
        drop(x);
        drop(y);
    } else if (op == '+' && a.t == V_ARR && b.t == V_ARR) {
        r = varr(a.a->n + b.a->n);
        for (int i = 0; i < a.a->n; i++) apush(r.a, keep(a.a->v[i]));
        for (int i = 0; i < b.a->n; i++) apush(r.a, keep(b.a->v[i]));
    } else if (a.t == V_STR && b.t == V_STR && ((op & 0xFF) == '<' || (op & 0xFF) == '>')) {
        int c = scmp(a.s, b.s);
        r = vint(op == '<' ? c < 0 : op == '>' ? c > 0 : (op & 0xFF) == '<' ? c <= 0 : c >= 0);
    } else {
        if (a.t != V_INT || b.t != V_INT) die("Operaci '%c' nelze použít na %s a %s", op & 0xFF, tname(a), tname(b));
        int x = a.i, y = b.i;
        switch (op) {
        case '+': x = (u32)x + (u32)y; break;
        case '-': x = (u32)x - (u32)y; break;
        case '*': x = (u32)x * (u32)y; break;
        case '/': case '%':
            if (!y) die("Dělení nulou");
            if (y == -1) x = op == '/' ? (int)(0u - (u32)x) : 0;    /* INT_MIN / -1 by shodilo procesor */
            else x = op == '/' ? x / y : x % y;
            break;
        case '<': x = x < y; break;
        case '>': x = x > y; break;
        case OP2('<', '='): x = x <= y; break;
        case OP2('>', '='): x = x >= y; break;
        default: die("Neznámý operátor");
        }
        return vint(x);
    }
    drop(a);
    drop(b);
    return r;
}

static int index_of(V i, int n)
{
    if (i.t != V_INT) die("Index musí být číslo, ne %s", tname(i));
    int k = i.i < 0 ? i.i + n : i.i;                /* -1 = posledni */
    if (k < 0 || k >= n) die("Index %d je mimo rozsah (délka %d)", i.i, n);
    return k;
}

static V run_func(Node *fn, V *a, int argc)         /* parametry prebira */
{
    if (argc != fn->op) die("%s: čekám %d parametrů, dostal jsem %d", fn->name, fn->op, argc);
    Env e = { 0 }, *old = S->env;
    int i = 0;
    for (Node *p = fn->a; p; p = p->next) *env_add(&e, p->name) = a[i++];
    S->env = &e;
    V r = exec(fn->b) == F_RETURN ? S->ret : vnull();
    S->ret = vnull();
    S->env = old;
    for (i = 0; i < e.n; i++) drop(e.val[i]);
    mfree(e.name);
    mfree(e.val);
    return r;
}

static V run_builtin(const BI *b, V *a, int argc)
{
    if (argc < b->min || argc > b->max) die("%s: chybný počet parametrů (%d)", b->name, argc);
    V r = b->fn(a, argc);
    for (int i = 0; i < argc; i++) drop(a[i]);
    return r;
}

static void resolve(const char *name, Node **fn, int *bi)
{
    for (Node *f = S->funcs; f; f = f->next) if (!strcmp(f->name, name)) { *fn = f; return; }
    for (int i = 0; i < nbuiltins(); i++) if (!strcmp(builtins[i].name, name)) { *bi = i + 1; return; }
    die("Neznámá funkce %s", name);
}

static V invoke(const char *name, V *a, int argc)   /* funkce podle jmena v textu */
{
    Node *fn = NULL;
    int bi = 0;
    resolve(name, &fn, &bi);
    return fn ? run_func(fn, a, argc) : run_builtin(&builtins[bi - 1], a, argc);
}

static V call(Node *n)
{
    V a[MAXARGS];
    int argc = 0;
    for (Node *x = n->a; x; x = x->next) {
        if (argc == MAXARGS) die("Funkce může mít nejvýš %d parametrů", MAXARGS);
        a[argc++] = eval(x);
    }
    S->line = n->line;
    if (!n->fn && !n->bi) resolve(n->name, &n->fn, &n->bi);
    return n->bi ? run_builtin(&builtins[n->bi - 1], a, argc) : run_func(n->fn, a, argc);
}

static V eval(Node *n)
{
    V a, b, r;
    if (++S->depth > 4000) die("Příliš hluboká rekurze");
    S->line = n->line;
    switch (n->type) {
    case N_CONST: r = keep(n->val); break;
    case N_VAR: {
        V *v = lookup(n->name);
        if (!v) die("Neznámá proměnná %s", n->name);
        r = keep(*v);
        break;
    }
    case N_BIN:
        a = eval(n->a);
        b = eval(n->b);
        S->line = n->line;
        r = binop(n->op, a, b);
        break;
    case N_AND: case N_OR: {
        a = eval(n->a);
        bool t = truth(a);
        drop(a);
        if (t == (n->type == N_AND)) { b = eval(n->b); t = truth(b); drop(b); }
        r = vint(t);
        break;
    }
    case N_NOT: a = eval(n->a); r = vint(!truth(a)); drop(a); break;
    case N_NEG: r = binop('-', vint(0), eval(n->a)); break;
    case N_CALL: r = call(n); break;
    case N_LIST:
        r = varr(4);
        for (Node *x = n->a; x; x = x->next) apush(r.a, eval(x));
        break;
    case N_MAP:
        r = vmap();
        for (Node *x = n->a; x; x = x->next) mset(r.m, x->val.s, eval(x->a));
        break;
    case N_COND:
        a = eval(n->a);
        r = eval(truth(a) ? n->b : n->c);
        drop(a);
        break;
    case N_INDEX:
        a = eval(n->a);
        b = eval(n->b);
        S->line = n->line;
        if (a.t == V_ARR) r = keep(a.a->v[index_of(b, a.a->n)]);
        else if (a.t == V_STR) r = vstrn(a.s->d + index_of(b, a.s->len), 1);
        else if (a.t == V_MAP) {
            V k = tostr(b, 0);
            int i = mfind(a.m, k.s);
            r = i < 0 ? vnull() : keep(a.m->v->v[i]);
            drop(k);
        } else die("%s nelze indexovat", tname(a));
        drop(a);
        drop(b);
        break;
    default: die("Chyba interpretu");
    }
    S->depth--;
    return r;
}

static void assign(Node *n)
{
    if (n->a->type == N_VAR) {
        V v = eval(n->b);
        S->line = n->line;
        if (n->op) {
            V *old = lookup(n->a->name);
            if (!old) die("Neznámá proměnná %s", n->a->name);
            v = binop(n->op, keep(*old), v);
        }
        set_var(n->a->name, v, n->local);
        return;
    }
    V arr = eval(n->a->a), idx = eval(n->a->b), v = eval(n->b);
    S->line = n->line;
    if (arr.t == V_MAP) {
        V k = tostr(idx, 0);
        int at = mfind(arr.m, k.s);
        if (n->op && at >= 0) v = binop(n->op, keep(arr.m->v->v[at]), v);
        else if (n->op && n->op != '+') die("Klíč %s v mapě není", k.s->d);     /* += na novem klici zacina od nuly */
        mset(arr.m, k.s, v);
        drop(k);
        drop(idx);
        drop(arr);
        return;
    }
    if (arr.t != V_ARR) die("Měnit po prvcích lze jen pole a mapu, ne %s", tname(arr));
    int i = index_of(idx, arr.a->n);
    if (n->op) v = binop(n->op, keep(arr.a->v[i]), v);
    V old = arr.a->v[i];
    arr.a->v[i] = v;
    drop(old);
    drop(arr);
}

static int loop_num(Node *n)
{
    V v = eval(n);
    if (v.t != V_INT) die("Meze cyklu for musí být čísla");
    return v.i;
}

static bool cond(Node *n) { V v = eval(n); bool t = truth(v); drop(v); return t; }

static __attribute__((noinline)) int run_try(Node *n)
{
    Try t = { .up = S->tr, .env = S->env, .depth = S->depth };
    if (__builtin_setjmp(t.jb)) {
        S->tr = t.up;
        S->env = t.env;
        S->depth = t.depth;
        S->ret = vnull();
        if (n->name) set_var(n->name, vstr(S->err), false);
        return exec(n->b);
    }
    S->tr = &t;
    int f = exec(n->a);
    S->tr = t.up;
    return f;
}

static int exec(Node *n)
{
    int f = F_NONE;
    if (++S->depth > 4000) die("Příliš hluboká rekurze");
    S->line = n->line;
    tick();
    switch (n->type) {
    case N_BLOCK: for (Node *s = n->a; s && !f; s = s->next) f = exec(s); break;
    case N_ASSIGN: assign(n); break;
    case N_IF:
        if (cond(n->a)) f = exec(n->b);
        else if (n->c) f = exec(n->c);
        break;
    case N_WHILE:
        while (cond(n->a)) {
            f = exec(n->b);
            if (f == F_BREAK || f == F_RETURN) break;
        }
        break;
    case N_FOR: {
        int i = loop_num(n->a), to = loop_num(n->b), st = n->c ? loop_num(n->c) : 1;
        if (!st) die("Krok cyklu nesmí být 0");
        while (st > 0 ? i <= to : i >= to) {
            set_var(n->name, vint(i), false);
            f = exec(n->d);
            if (f == F_BREAK || f == F_RETURN) break;
            int nx = (u32)i + (u32)st;
            if (st > 0 ? nx < i : nx > i) break;    /* preteceni */
            i = nx;
        }
        break;
    }
    case N_EACH: {
        V l = eval(n->a);
        S->line = n->line;
        if (l.t == V_MAP) {                         /* klice; kopie, aby slo mapu v cyklu menit */
            V k = varr(l.m->k->n);
            for (int i = 0; i < l.m->k->n; i++) apush(k.a, keep(l.m->k->v[i]));
            drop(l);
            l = k;
        }
        if (l.t != V_ARR && l.t != V_STR) die("for ... in potřebuje pole, mapu nebo text");
        for (int i = 0; i < (l.t == V_ARR ? l.a->n : l.s->len); i++) {
            set_var(n->name, l.t == V_ARR ? keep(l.a->v[i]) : vstrn(l.s->d + i, 1), false);
            f = exec(n->d);
            if (f == F_BREAK || f == F_RETURN) break;
        }
        drop(l);
        break;
    }
    case N_TRY: f = run_try(n); break;
    case N_RETURN: {
        V v = n->a ? eval(n->a) : vnull();
        S->ret = v;
        f = F_RETURN;
        S->depth--;
        return f;
    }
    case N_BREAK: S->depth--; return F_BREAK;
    case N_CONTINUE: S->depth--; return F_CONTINUE;
    default: drop(eval(n));
    }
    S->depth--;
    /* cyklus spotrebuje break/continue, blok a if je predavaji dal */
    if (n->type == N_WHILE || n->type == N_FOR || n->type == N_EACH) return f == F_RETURN ? f : F_NONE;
    return f;
}

/* ---- vestavene funkce ---- */
static int I(V *a, int k) { if (a[k].t != V_INT) die("%d. parametr má být číslo, ne %s", k + 1, tname(a[k])); return a[k].i; }
static Str *T(V *a, int k) { if (a[k].t != V_STR) die("%d. parametr má být text, ne %s", k + 1, tname(a[k])); return a[k].s; }
static Arr *L(V *a, int k) { if (a[k].t != V_ARR) die("%d. parametr má být pole, ne %s", k + 1, tname(a[k])); return a[k].a; }
#define ARGS V *a, int n
#define NOUSE (void)a; (void)n

static void emit(ARGS)
{
    for (int i = 0; i < n; i++) {
        V s = tostr(a[i], 0);
        if (i) term_putc(' ');
        for (int k = 0; k < s.s->len; k++) term_putc(s.s->d[k]);
        drop(s);
    }
}
static V f_print(ARGS) { emit(a, n); term_putc('\n'); return vnull(); }
static V f_out(ARGS) { emit(a, n); return vnull(); }
static V f_cls(ARGS) { NOUSE; term_clear(); return vnull(); }

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static V f_at(ARGS)
{
    (void)n;
    term_x = clamp(I(a, 0), 0, term_cols - 1);
    term_y = TERM_TOP + clamp(I(a, 1), 0, TERM_ROWS - 1);
    return vnull();
}
static u8 ink = 0x07;
static V f_color(ARGS) { ink = n ? I(a, 0) : term_base; term_color(ink); return vnull(); }
static V f_frame(ARGS) { (void)n; v_hold(I(a, 0)); return vnull(); }

static V f_put(ARGS)                                /* bez posunu obrazovky, orizne se */
{
    (void)n;
    int x = I(a, 0), y = I(a, 1);
    V s = tostr(a[2], 0);
    if (y >= 0 && y < TERM_ROWS)
        for (int i = 0; i < s.s->len && x + i < term_cols; i++) if (x + i >= 0) v_put(term_left + x + i, TERM_TOP + y, s.s->d[i], ink, BL_NONE);
    drop(s);
    return vnull();
}
static V f_box(ARGS)
{
    int x = I(a, 0), y = I(a, 1), w = I(a, 2), h = I(a, 3);
    if (w < 2 || h < 2 || x < 0 || y < 0 || x + w > term_cols || y + h > TERM_ROWS) die("Rámeček se nevejde na obrazovku");
    ui_frame(term_left + x, TERM_TOP + y, w, h, ink, n > 4 && T(a, 4)->len < w - 5 ? T(a, 4)->d : NULL, ink, true);
    return vnull();
}
static V f_width(ARGS) { NOUSE; return vint(term_cols); }
static V f_height(ARGS) { NOUSE; return vint(TERM_ROWS); }
static V f_cursor(ARGS) { (void)n; v_cursor(term_left + term_x, term_y); v_cursor_show(I(a, 0)); return vnull(); }

static V f_input(ARGS)
{
    char b[200];
    if (n) emit(a, 1);
    int r = readline(b, sizeof b);
    v_cursor_show(false);
    if (!r) { kbd_break = false; stop(); }
    return vstr(b);
}

static const char *const nav[] = { "UP", "DOWN", "LEFT", "RIGHT", "HOME", "END", "PGUP", "PGDN", "INS", "DEL" };
static V keyname(int k)
{
    char b[8];
    k &= ~(K_SHIFT | K_CTRL);
    if (k >= KEY_UP && k <= KEY_DEL) return vstr(nav[k - KEY_UP]);
    if (k >= KEY_F1 && k <= KEY_F12) { snprintf(b, sizeof b, "F%d", k - KEY_F1 + 1); return vstr(b); }
    if (k == KEY_ENTER) return vstr("ENTER");
    if (k == KEY_ESC) return vstr("ESC");
    if (k == KEY_TAB) return vstr("TAB");
    if (k == KEY_BS) return vstr("BACKSPACE");
    b[0] = k;
    return vstrn(b, 1);
}
static V f_key(ARGS) { NOUSE; int k = getkey(); tick(); return keyname(k); }
static V f_keydown(ARGS)                            /* drzi se klavesa? jmena jako u key(), navic SHIFT, CTRL, ALT */
{
    static const struct { const char *name; int k; } t[] = {
        { "ENTER", KEY_ENTER }, { "ESC", KEY_ESC }, { "TAB", KEY_TAB }, { "BACKSPACE", KEY_BS },
        { "SHIFT", K_SHIFT }, { "CTRL", K_CTRL }, { "ALT", K_ALT } };
    (void)n;
    const char *s = T(a, 0)->d;
    if (s[0] && !s[1]) return vint(kbd_down((u8)s[0]));
    for (int i = 0; i <= KEY_DEL - KEY_UP; i++) if (!strcmp(s, nav[i])) return vint(kbd_down(KEY_UP + i));
    for (u32 i = 0; i < sizeof t / sizeof *t; i++) if (!strcmp(s, t[i].name)) return vint(kbd_down(t[i].k));
    char b[8];
    for (int i = 0; i < 12; i++) {
        snprintf(b, sizeof b, "F%d", i + 1);
        if (!strcmp(s, b)) return vint(kbd_down(KEY_F1 + i));
    }
    die("Neznámá klávesa %s", s);
}
static V f_keyhit(ARGS) { NOUSE; return kbd_hit() ? keyname(getkey()) : vstr(""); }

static V f_mouse(ARGS)                              /* {x, y, b}: znak pod mysi a drzene leve tlacitko */
{
    NOUSE;
    int x, y, b;
    ui_idle();
    mouse_state(&x, &y, &b);
    int v[3] = { x - term_left, y - TERM_TOP, b & 1 };
    V m = vmap();
    for (int i = 0; i < 3; i++) { V k = vstrn("xyb" + i, 1); mset(m.m, k.s, vint(v[i])); drop(k); }
    return m;
}

static V f_sound(ARGS)
{
    int hz = clamp(I(a, 0), 0, 12000), ms = n > 1 ? clamp(I(a, 1), 0, 10000) : hz ? 100 : 0;
    if (hz && hz < 20) hz = 20;
    sound(hz, ms ? (ms + 9) / 10 : 0);
    return vint(sound_left());
}

static V f_sleep(ARGS)
{
    (void)n;
    u32 s = ticks, t = clamp(I(a, 0), 0, 3600000) / 10;
    while (ticks - s < t) { tick(); cpu_idle(); }
    return vnull();
}

static V f_msg(ARGS) { (void)n; ui_msg(T(a, 0)->d, T(a, 1)->d, false); return vnull(); }
static V f_ask(ARGS) { (void)n; return vint(ui_ask(T(a, 0)->d, T(a, 1)->d, "Ano|Ne", false) == 0); }

static V f_len(ARGS) { (void)n; return vint(a[0].t == V_MAP ? a[0].m->k->n : a[0].t == V_ARR ? a[0].a->n : T(a, 0)->len); }
static V f_str(ARGS) { (void)n; return tostr(a[0], 0); }
static V f_type(ARGS) { (void)n; return vstr(tname(a[0])); }
static V f_int(ARGS)
{
    (void)n;
    if (a[0].t == V_INT) return a[0];
    const char *p = T(a, 0)->d;
    while (*p == ' ') p++;
    bool neg = *p == '-';
    if (neg) p++;
    if (!isdig(*p)) return vnull();                 /* neni cislo */
    u32 v = 0;
    if (*p == '0' && toup(p[1]) == 'X' && hexval(p[2]) >= 0) for (p += 2; hexval(*p) >= 0; p++) v = v * 16 + hexval(*p);
    else for (; isdig(*p); p++) v = v * 10 + (*p - '0');
    while (*p == ' ') p++;
    return *p ? vnull() : vint(neg ? 0u - v : v);
}

static V recase(ARGS, u8 (*f)(u8))
{
    (void)n;
    V r = vstrn(T(a, 0)->d, T(a, 0)->len);
    for (int i = 0; i < r.s->len; i++) r.s->d[i] = f(r.s->d[i]);
    return r;
}
static V f_upper(ARGS) { return recase(a, n, toup); }
static V f_lower(ARGS) { return recase(a, n, tolow); }

static V f_sub(ARGS)
{
    Str *s = T(a, 0);
    int from = I(a, 1);
    if (from < 0) from += s->len;
    from = clamp(from, 0, s->len);
    return vstrn(s->d + from, n > 2 ? clamp(I(a, 2), 0, s->len - from) : s->len - from);
}

static int sfind(const Str *s, const Str *t, int from)
{
    for (int i = from < 0 ? 0 : from; i + t->len <= s->len; i++) if (!memcmp(s->d + i, t->d, t->len)) return i;
    return -1;
}
static V f_find(ARGS)
{
    if (a[0].t == V_ARR) {
        for (int i = 0; i < a[0].a->n; i++) if (equal(a[0].a->v[i], a[1])) return vint(i);
        return vint(-1);
    }
    return vint(sfind(T(a, 0), T(a, 1), n > 2 ? I(a, 2) : 0));
}

static V f_split(ARGS)
{
    (void)n;
    Str *s = T(a, 0), *t = T(a, 1);
    V r = varr(8);
    if (!t->len) die("Oddělovač nesmí být prázdný");
    for (int from = 0;;) {
        int k = sfind(s, t, from);
        apush(r.a, vstrn(s->d + from, (k < 0 ? s->len : k) - from));
        if (k < 0) return r;
        from = k + t->len;
    }
}

static V f_join(ARGS)
{
    (void)n;
    Arr *l = L(a, 0);
    Str *t = T(a, 1);
    int len = 0;
    V p = varr(l->n);
    for (int i = 0; i < l->n; i++) {
        apush(p.a, tostr(l->v[i], 0));
        len += p.a->v[i].s->len + (i ? t->len : 0);
        if (len > MAXSTR) die("Text je příliš dlouhý (max. 1 MB)");
    }
    V r = { .t = V_STR };
    r.s = snew(len);
    char *o = r.s->d;
    for (int i = 0; i < l->n; i++) {
        if (i) { memcpy(o, t->d, t->len); o += t->len; }
        memcpy(o, p.a->v[i].s->d, p.a->v[i].s->len);
        o += p.a->v[i].s->len;
    }
    drop(p);
    return r;
}

static V f_replace(ARGS)
{
    V parts = f_split(a, 2), x[2] = { parts, a[2] };
    (void)n;
    T(a, 2);
    V r = f_join(x, 2);
    drop(parts);
    return r;
}

static V f_trim(ARGS)
{
    (void)n;
    const char *s = T(a, 0)->d, *e = s + a[0].s->len;
    while (s < e && (*s == ' ' || *s == '\t' || *s == '\n')) s++;
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\n')) e--;
    return vstrn(s, e - s);
}

static V f_pad(ARGS)                                /* zaporna sirka = zarovnat doprava */
{
    (void)n;
    int w = clamp(I(a, 1), -1000, 1000), aw = w < 0 ? -w : w;
    V s = tostr(a[0], 0);
    if (s.s->len >= aw) return s;
    V r = { .t = V_STR };
    r.s = snew(aw);
    memset(r.s->d, ' ', aw);
    memcpy(r.s->d + (w < 0 ? aw - s.s->len : 0), s.s->d, s.s->len);
    drop(s);
    return r;
}

static V f_repeat(ARGS)
{
    (void)n;
    Str *s = T(a, 0);
    int k = clamp(I(a, 1), 0, MAXSTR);
    if (s->len && k > MAXSTR / s->len) die("Text je příliš dlouhý (max. 1 MB)");
    V r = { .t = V_STR };
    r.s = snew(s->len * k);
    for (int i = 0; i < k; i++) memcpy(r.s->d + i * s->len, s->d, s->len);
    return r;
}

static V f_chr(ARGS) { (void)n; char c = I(a, 0); return vstrn(&c, 1); }
static V f_asc(ARGS) { (void)n; return vint(T(a, 0)->len ? (u8)a[0].s->d[0] : 0); }

static V f_push(ARGS)
{
    L(a, 0);
    for (int i = 1; i < n; i++) apush(a[0].a, keep(a[i]));
    return vint(a[0].a->n);
}
static V f_pop(ARGS)
{
    Arr *l = L(a, 0);
    if (!l->n) die("Pole je prázdné");
    int i = n > 1 ? index_of(a[1], l->n) : l->n - 1;
    V v = l->v[i];
    memmove(l->v + i, l->v + i + 1, (l->n - i - 1) * sizeof(V));
    l->n--;
    return v;
}
static V f_array(ARGS)
{
    int k = clamp(I(a, 0), 0, 400000);
    V r = varr(k);
    for (int i = 0; i < k; i++) apush(r.a, n > 1 ? keep(a[1]) : vint(0));
    return r;
}

static const char *less_fn;                         /* sort(pole, "funkce") */
static bool less(V x, V y)
{
    if (less_fn) {
        const char *f = less_fn;
        V p[2] = { keep(x), keep(y) };
        less_fn = NULL;                             /* funkce muze sama radit */
        V r = invoke(f, p, 2);
        bool t = truth(r);
        less_fn = f;
        drop(r);
        return t;
    }
    if (x.t != y.t || (x.t != V_INT && x.t != V_STR)) die("Řadit lze jen samá čísla nebo samé texty");
    return x.t == V_INT ? x.i < y.i : scmp(x.s, y.s) < 0;
}
static V f_sort(ARGS)                               /* nove pole; slucovani zdola */
{
    Arr *l = L(a, 0);
    V r = varr(l->n), t = varr(l->n);
    less_fn = n > 1 ? T(a, 1)->d : NULL;
    for (int i = 0; i < l->n; i++) apush(r.a, keep(l->v[i]));
    for (int w = 1; w < l->n; w *= 2) {
        for (int lo = 0; lo < l->n; lo += 2 * w) {
            int mid = lo + w < l->n ? lo + w : l->n, hi = lo + 2 * w < l->n ? lo + 2 * w : l->n, i = lo, j = mid;
            for (int k = lo; k < hi; k++)
                t.a->v[k] = i < mid && (j >= hi || !less(r.a->v[j], r.a->v[i])) ? r.a->v[i++] : r.a->v[j++];
        }
        V *x = r.a->v; r.a->v = t.a->v; t.a->v = x;
    }
    if (l->n == 1) less(r.a->v[0], r.a->v[0]);
    less_fn = NULL;
    t.a->n = 0;
    drop(t);
    return r;
}

static V f_abs(ARGS) { (void)n; int i = I(a, 0); return vint(i < 0 ? (int)(0u - (u32)i) : i); }
static V f_min(ARGS) { int m = I(a, 0); for (int i = 1; i < n; i++) if (I(a, i) < m) m = a[i].i; return vint(m); }
static V f_max(ARGS) { int m = I(a, 0); for (int i = 1; i < n; i++) if (I(a, i) > m) m = a[i].i; return vint(m); }
static V f_rnd(ARGS)
{
    (void)n;
    if (I(a, 0) <= 0) die("rnd potřebuje kladné číslo");
    seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
    return vint(seed % (u32)a[0].i);
}

/* soubory */
static void check(int e, const char *path) { if (e < 0) die("%s - %s", fs_error(e), path); }
static V f_read(ARGS)
{
    (void)n;
    Ent e;
    const char *p = T(a, 0)->d;
    check(fs_stat(p, &e), p);
    if (e.size > MAXSTR) check(E_TOOBIG, p);
    Str *raw = snew(e.size);
    check(fs_read(&e, 0, raw->d, e.size), p);
    int o = 0;                                      /* CR LF -> \n */
    for (u32 i = 0; i < e.size; i++) if (!(raw->d[i] == '\r' && i + 1 < e.size && raw->d[i + 1] == '\n')) raw->d[o++] = raw->d[i];
    raw->d[o] = 0;
    raw->len = o;
    return (V){ .t = V_STR, .s = raw };
}
static V put_file(ARGS, bool app)
{
    (void)n;
    const char *p = T(a, 0)->d;
    V s = tostr(a[1], 0);
    int nl = 0, o = 0;
    for (int i = 0; i < s.s->len; i++) nl += s.s->d[i] == '\n';
    Str *raw = snew(s.s->len + nl);
    for (int i = 0; i < s.s->len; i++) {
        if (s.s->d[i] == '\n') raw->d[o++] = '\r';
        raw->d[o++] = s.s->d[i];
    }
    check(app ? fs_append(p, raw->d, o) : fs_write(p, raw->d, o), p);
    mfree(raw);
    drop(s);
    return vnull();
}
static V f_write(ARGS) { return put_file(a, n, false); }
static V f_append(ARGS) { return put_file(a, n, true); }
static V f_exists(ARGS) { (void)n; Ent e; return vint(fs_stat(T(a, 0)->d, &e) == E_OK); }
static V f_isdir(ARGS) { (void)n; Ent e; return vint(fs_stat(T(a, 0)->d, &e) == E_OK && (e.attr & A_DIR)); }
static V f_size(ARGS) { (void)n; Ent e; check(fs_stat(T(a, 0)->d, &e), a[0].s->d); return vint(e.size); }
static V f_remove(ARGS)
{
    (void)n;
    check(fs_delete(T(a, 0)->d), a[0].s->d);
    log_event("AUDIT", "%s: smazán %s", S->file, a[0].s->d);
    return vnull();
}
static V f_mkdir(ARGS) { (void)n; check(fs_mkdir(T(a, 0)->d), a[0].s->d); return vnull(); }
static V f_cwd(ARGS) { NOUSE; return vstr(fs_cwd); }
static V f_files(ARGS)                              /* files(), files("DIR"), files("DIR\\*.TXT") */
{
    static Ent list[1024];
    char dir[PATHMAX] = ".", pat[32] = "";
    if (n) {
        const char *p = T(a, 0)->d;
        int k = a[0].s->len;
        if (k >= PATHMAX) check(E_BADNAME, p);
        strlcpy(dir, p, sizeof dir);
        if (strchr(p, '*') || strchr(p, '?')) {
            while (k && p[k - 1] != '\\' && p[k - 1] != '/' && p[k - 1] != ':') k--;
            strlcpy(pat, p + k, sizeof pat);
            dir[k] = 0;
        }
    }
    int c = fs_list(dir, pat[0] ? pat : NULL, list, 1024);
    check(c, dir);
    V r = varr(c);
    for (int i = 0; i < c; i++) if (!is_dots(&list[i])) apush(r.a, vstr(list[i].name));
    return r;
}

/* system */
static void cmdline(ARGS, char *b, int size)
{
    (void)n;
    if (T(a, 0)->len >= size) die("Příkaz je příliš dlouhý");
    strlcpy(b, a[0].s->d, size);
}
static V f_run(ARGS) { char b[200]; cmdline(a, n, b, sizeof b); shell_exec(b); tick(); return vnull(); }
static V f_output(ARGS)
{
    char b[200];
    cmdline(a, n, b, sizeof b);
    Str *s = snew(256 * 1024);
    int c = shell_output(b, s->d, 256 * 1024), o = 0;
    if (c < 0) die("output nelze použít při přesměrování výstupu");
    for (int i = 0; i < c; i++) if (s->d[i] != '\r') s->d[o++] = s->d[i];
    V r = vstrn(s->d, o);
    mfree(s);
    tick();
    return r;
}
static V f_date(ARGS)
{
    NOUSE;
    DateTime t;
    char b[16];
    rtc_read(&t);
    snprintf(b, sizeof b, "%02d.%02d.%d", t.day, t.mon, t.year);
    return vstr(b);
}
static V f_time(ARGS)
{
    NOUSE;
    DateTime t;
    char b[16];
    rtc_read(&t);
    snprintf(b, sizeof b, "%02d:%02d:%02d", t.hour, t.min, t.sec);
    return vstr(b);
}
static V f_ticks(ARGS) { NOUSE; return vint(ticks * 10); }
static V f_user(ARGS) { NOUSE; return vstr(auth_user); }
static V f_args(ARGS) { NOUSE; return keep((V){ .t = V_ARR, .a = S->args }); }
static V f_exit(ARGS) { NOUSE; S->ended = true; __builtin_longjmp(S->jb, 1); }

/* mapy, pole a funkce */
static Map *M(V *a, int k) { if (a[k].t != V_MAP) die("%d. parametr má být mapa, ne %s", k + 1, tname(a[k])); return a[k].m; }
static V acopy(const Arr *l, int from, int count)
{
    V r = varr(count);
    for (int i = 0; i < count; i++) apush(r.a, keep(l->v[from + i]));
    return r;
}
static V f_keys(ARGS) { (void)n; return acopy(M(a, 0)->k, 0, a[0].m->k->n); }
static V f_values(ARGS) { (void)n; return acopy(M(a, 0)->v, 0, a[0].m->v->n); }
static V f_has(ARGS)
{
    if (a[0].t != V_MAP) { V r = f_find(a, n); return vint(r.i >= 0); }
    V k = tostr(a[1], 0);
    int i = mfind(a[0].m, k.s);
    drop(k);
    return vint(i >= 0);
}
static V f_del(ARGS)
{
    (void)n;
    Map *m = M(a, 0);
    V k = tostr(a[1], 0);
    int i = mfind(m, k.s);
    drop(k);
    if (i < 0) return vint(0);
    V x[2] = { { .t = V_ARR, .a = m->k }, vint(i) };
    drop(f_pop(x, 2));
    x[0].a = m->v;
    drop(f_pop(x, 2));
    return vint(1);
}
static V clone(V v, int level)
{
    if (level > 50) die("Příliš hluboko vnořená data");
    if (v.t == V_ARR) {
        V r = varr(v.a->n);
        for (int i = 0; i < v.a->n; i++) apush(r.a, clone(v.a->v[i], level + 1));
        return r;
    }
    if (v.t == V_MAP) {
        V r = vmap();
        for (int i = 0; i < v.m->k->n; i++) { apush(r.m->k, keep(v.m->k->v[i])); apush(r.m->v, clone(v.m->v->v[i], level + 1)); }
        return r;
    }
    return keep(v);
}
static V f_clone(ARGS) { (void)n; return clone(a[0], 0); }
static V f_range(ARGS)
{
    int from = I(a, 0), to = I(a, 1), st = n > 2 ? I(a, 2) : 1;
    if (!st) die("Krok nesmí být 0");
    V r = varr(4);
    while (st > 0 ? from <= to : from >= to) {
        if (r.a->n >= 400000) die("Pole je příliš dlouhé");
        apush(r.a, vint(from));
        int nx = (u32)from + (u32)st;
        if (st > 0 ? nx < from : nx > from) break;
        from = nx;
    }
    return r;
}
static V f_insert(ARGS)
{
    (void)n;
    Arr *l = L(a, 0);
    int i = I(a, 1) == l->n ? l->n : index_of(a[1], l->n);
    apush(l, vnull());
    memmove(l->v + i + 1, l->v + i, (l->n - i - 1) * sizeof(V));
    l->v[i] = keep(a[2]);
    return vint(l->n);
}
static V f_slice(ARGS)
{
    Arr *l = L(a, 0);
    int from = I(a, 1);
    if (from < 0) from += l->n;
    from = clamp(from, 0, l->n);
    return acopy(l, from, n > 2 ? clamp(I(a, 2), 0, l->n - from) : l->n - from);
}
static V f_sum(ARGS)
{
    (void)n;
    u32 t = 0;
    Arr *l = L(a, 0);
    for (int i = 0; i < l->n; i++) { if (l->v[i].t != V_INT) die("sum: prvek %d je %s, ne číslo", i, tname(l->v[i])); t += l->v[i].i; }
    return vint(t);
}
static V f_reverse(ARGS)
{
    (void)n;
    V r;
    if (a[0].t == V_STR) {
        r = vstrn(a[0].s->d, a[0].s->len);
        for (int i = 0; i < r.s->len; i++) r.s->d[i] = a[0].s->d[r.s->len - 1 - i];
        return r;
    }
    r = acopy(L(a, 0), 0, a[0].a->n);
    for (int i = 0, j = r.a->n - 1; i < j; i++, j--) { V x = r.a->v[i]; r.a->v[i] = r.a->v[j]; r.a->v[j] = x; }
    return r;
}
static V f_shuffle(ARGS)
{
    (void)n;
    V r = acopy(L(a, 0), 0, a[0].a->n);
    for (int i = r.a->n - 1; i > 0; i--) {
        V m = vint(i + 1);
        int j = f_rnd(&m, 1).i;
        V x = r.a->v[i]; r.a->v[i] = r.a->v[j]; r.a->v[j] = x;
    }
    return r;
}
static V f_call(ARGS)
{
    V p[MAXARGS];
    T(a, 0);
    for (int i = 1; i < n; i++) p[i - 1] = keep(a[i]);
    return invoke(a[0].s->d, p, n - 1);
}
static V f_map(ARGS)
{
    (void)n;
    Arr *l = L(a, 0);
    Str *f = T(a, 1);
    V r = varr(l->n);
    for (int i = 0; i < l->n; i++) { V p = keep(l->v[i]); apush(r.a, invoke(f->d, &p, 1)); }
    return r;
}
static V f_filter(ARGS)
{
    (void)n;
    Arr *l = L(a, 0);
    Str *f = T(a, 1);
    V r = varr(4);
    for (int i = 0; i < l->n; i++) {
        V x = keep(l->v[i]), p = keep(x), ok = invoke(f->d, &p, 1);
        if (truth(ok)) apush(r.a, x); else drop(x);
        drop(ok);
    }
    return r;
}
static V f_reduce(ARGS)
{
    (void)n;
    Arr *l = L(a, 0);
    Str *f = T(a, 1);
    V acc = keep(a[2]);
    for (int i = 0; i < l->n; i++) { V p[2] = { acc, keep(l->v[i]) }; acc = invoke(f->d, p, 2); }
    return acc;
}
static V f_error(ARGS) { (void)n; die("%s", T(a, 0)->d); }

/* cisla */
static V f_pow(ARGS)
{
    (void)n;
    u32 r = 1, b = I(a, 0);
    int e = I(a, 1);
    if (e < 0) die("Mocnitel nesmí být záporný");
    for (; e; e >>= 1, b *= b) if (e & 1) r *= b;
    return vint(r);
}
static V f_sqrt(ARGS)
{
    (void)n;
    int x = I(a, 0), r = 0;
    if (x < 0) die("Odmocnina ze záporného čísla neexistuje");
    for (int b = 1 << 15; b; b >>= 1) if ((r | b) <= 46340 && (r | b) * (r | b) <= x) r |= b;
    return vint(r);
}
static V radix(u32 v, int bits)
{
    char b[33];
    int k = 33;
    do b[--k] = "0123456789ABCDEF"[v & ((1u << bits) - 1)]; while (v >>= bits);
    return vstrn(b + k, 33 - k);
}
static V f_hex(ARGS) { (void)n; return radix(I(a, 0), 4); }
static V f_bin(ARGS) { (void)n; return radix(I(a, 0), 1); }
static V f_band(ARGS) { (void)n; return vint(I(a, 0) & I(a, 1)); }
static V f_bor(ARGS) { (void)n; return vint(I(a, 0) | I(a, 1)); }
static V f_bxor(ARGS) { (void)n; return vint(I(a, 0) ^ I(a, 1)); }
static V f_shl(ARGS) { (void)n; int k = I(a, 1); return vint(k < 0 || k > 31 ? 0 : (u32)I(a, 0) << k); }
static V f_shr(ARGS) { (void)n; int k = I(a, 1); return vint(k < 0 || k > 31 ? 0 : (u32)I(a, 0) >> k); }

/* texty */
static V f_starts(ARGS) { (void)n; Str *s = T(a, 0), *t = T(a, 1); return vint(t->len <= s->len && !memcmp(s->d, t->d, t->len)); }
static V f_ends(ARGS) { (void)n; Str *s = T(a, 0), *t = T(a, 1); return vint(t->len <= s->len && !memcmp(s->d + s->len - t->len, t->d, t->len)); }
static V f_count(ARGS)
{
    (void)n;
    int c = 0;
    if (a[0].t == V_ARR) { for (int i = 0; i < a[0].a->n; i++) c += equal(a[0].a->v[i], a[1]); return vint(c); }
    Str *s = T(a, 0), *t = T(a, 1);
    if (!t->len) die("Hledaný text nesmí být prázdný");
    for (int i = 0; (i = sfind(s, t, i)) >= 0; i += t->len) c++;
    return vint(c);
}

typedef struct { Str *s; int cap; } Buf;            /* rostouci text */
static void bput(Buf *b, const char *p, int n)
{
    if (!b->s) { b->cap = 256; b->s = snew(b->cap); b->s->len = 0; }
    if (b->s->len + n > b->cap) {
        int len = b->s->len, c = b->cap;
        while (c < len + n) c *= 2;
        if (c > MAXSTR) c = len + n > MAXSTR ? len + n : MAXSTR;
        Str *x = snew(c);
        memcpy(x->d, b->s->d, len);
        mfree(b->s);
        b->s = x;
        b->s->len = len;
        b->cap = c;
    }
    memcpy(b->s->d + b->s->len, p, n);
    b->s->len += n;
    b->s->d[b->s->len] = 0;
}
static V bdone(Buf *b) { bput(b, "", 0); return (V){ .t = V_STR, .s = b->s }; }

static V f_format(ARGS)                             /* {} hodnota, {8} a {-8} jako pad */
{
    Buf b = { 0 };
    const char *p = T(a, 0)->d;
    int k = 1;
    while (*p) {
        const char *q = p + 1;
        bool neg = *q == '-';
        if (neg) q++;
        int w = 0;
        while (isdig(*q) && w < 1000) w = w * 10 + *q++ - '0';
        if (*p != '{' || *q != '}') { bput(&b, p++, 1); continue; }
        if (k == n) die("format: hodnot je méně než značek {}");
        V x[2] = { a[k++], vint(neg ? -w : w) }, s = f_pad(x, 2);
        bput(&b, s.s->d, s.s->len);
        drop(s);
        p = q + 1;
    }
    if (k < n) die("format: hodnot je víc než značek {}");
    return bdone(&b);
}
static V f_center(ARGS)
{
    (void)n;
    V s = tostr(a[0], 0);
    int w = clamp(I(a, 1), 0, 1000), left = (w - s.s->len) / 2;
    if (w <= s.s->len) return s;
    V r = { .t = V_STR };
    r.s = snew(w);
    memset(r.s->d, ' ', w);
    memcpy(r.s->d + left, s.s->d, s.s->len);
    drop(s);
    return r;
}
static V f_lines(ARGS)                              /* radky souboru bez prazdneho za poslednim \n */
{
    V t = f_read(a, n), nl = vstr("\n"), x[2] = { t, nl }, r = f_split(x, 2);
    if (r.a->n && !r.a->v[r.a->n - 1].s->len) drop(r.a->v[--r.a->n]);
    drop(t);
    drop(nl);
    return r;
}

/* soubory a obrazovka */
static V f_copy(ARGS) { (void)n; T(a, 1); check(fs_copy(T(a, 0)->d, a[1].s->d), a[0].s->d); return vnull(); }
static V f_rename(ARGS) { (void)n; T(a, 1); check(fs_rename(T(a, 0)->d, a[1].s->d), a[0].s->d); return vnull(); }
static V f_rmdir(ARGS) { (void)n; check(fs_rmdir(T(a, 0)->d), a[0].s->d); return vnull(); }
static V f_fill(ARGS)
{
    (void)n;
    int x = clamp(I(a, 0), 0, term_cols), y = clamp(I(a, 1), 0, TERM_ROWS);
    int w = clamp(I(a, 2), 0, term_cols - x), h = clamp(I(a, 3), 0, TERM_ROWS - y);
    if (T(a, 4)->len != 1) die("fill: poslední parametr má být jeden znak");
    v_fill(term_left + x, TERM_TOP + y, w, h, a[4].s->d[0], ink);
    return vnull();
}
static V f_progress(ARGS)
{
    (void)n;
    int x = I(a, 0), y = I(a, 1), w = clamp(I(a, 2), 3, term_cols), p = clamp(I(a, 3), 0, 100);
    char b[8];
    if (y < 0 || y >= TERM_ROWS) return vnull();
    for (int i = 0; i < w; i++) if (x + i >= 0 && x + i < term_cols) v_put(term_left + x + i, TERM_TOP + y, i < w * p / 100 ? 0xDB : 0xB0, ink, BL_NONE);
    snprintf(b, sizeof b, " %3d %%", p);
    if (x + w >= 0 && x + w + 6 <= term_cols) v_text(term_left + x + w, TERM_TOP + y, b, ink, BL_NONE);
    return vnull();
}
static V f_menu(ARGS)                               /* vraci index, Esc = -1 */
{
    (void)n;
    Str *t = T(a, 0);
    Arr *l = L(a, 1);
    if (!l->n) die("menu: prázdná nabídka");
    V items = varr(l->n);
    const char **p = mem(l->n * sizeof *p);
    for (int i = 0; i < l->n; i++) { apush(items.a, tostr(l->v[i], 0)); p[i] = items.a->v[i].s->d; }
    int r = ui_menu(t->d, p, l->n, 0);
    mfree(p);
    drop(items);
    tick();
    return vint(r);
}

static void mput(V m, const char *k, V v) { V s = vstr(k); mset(m.m, s.s, v); drop(s); }
static V f_now(ARGS)
{
    NOUSE;
    static const u8 shift[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    DateTime t;
    rtc_read(&t);
    int y = t.year - (t.mon < 3), wd = (y + y / 4 - y / 100 + y / 400 + shift[t.mon - 1] + t.day) % 7;
    V r = vmap();
    mput(r, "rok", vint(t.year)); mput(r, "mesic", vint(t.mon)); mput(r, "den", vint(t.day));
    mput(r, "hodina", vint(t.hour)); mput(r, "minuta", vint(t.min)); mput(r, "sekunda", vint(t.sec));
    mput(r, "tyden", vint(wd ? wd : 7));
    return r;
}

/* ---- UTF-8 <-> CP852: svet venku mluvi UTF-8 ---- */
static void put_uni(Buf *b, u32 u)
{
    char c = uni_to_852(u);
    if (u == 0x2026) bput(b, "...", 3);
    else if (u != 0xFEFF) bput(b, &c, 1);           /* BOM vynechat */
}

static V from_utf8(const char *s, int n)            /* co neni UTF-8, zustane beze zmeny */
{
    const u8 *p = (const u8 *)s;
    u32 u;
    bool ascii = true;
    for (int i = 0, k; i < n; i += k) {
        if (!(k = utf8_char(p + i, n - i, &u))) return vstrn(s, n);
        if (k > 1) ascii = false;
    }
    if (ascii) return vstrn(s, n);
    Buf b = { 0 };
    for (int i = 0; i < n;) { i += utf8_char(p + i, n - i, &u); put_uni(&b, u); }
    return bdone(&b);
}

static V to_utf8(const Str *s)
{
    Buf b = { 0 };
    for (int i = 0; i < s->len; i++) {
        char o[3];
        int k = utf8_put(s->d[i], o);
        bput(&b, o, k);
    }
    return bdone(&b);
}

/* ---- JSON ---- */
static const char *js, *js_start;
static void jerr(const char *what) __attribute__((noreturn));
static void jerr(const char *what) { die("JSON: %s (znak %d)", what, js - js_start + 1); }
static void jws(void) { while (*js == ' ' || *js == '\n' || *js == '\t' || *js == '\r') js++; }

static int jhex(void)
{
    int v = 0;
    for (int i = 0; i < 4; i++) { int h = hexval(*++js); if (h < 0) jerr("chybná sekvence \\u"); v = v * 16 + h; }
    return v;
}

static V jstring(void)
{
    Buf b = { 0 };
    for (js++; *js != '"'; js++) {
        if (!*js) jerr("text není ukončen");
        if (*js != '\\') { bput(&b, js, 1); continue; }
        const char *esc = "\"\"\\\\//b\bf\fn\nr\rt\t";
        char c = *++js;
        if (c == 'u') {
            u32 u = jhex();
            if (u >= 0xD800 && u < 0xDC00 && js[1] == '\\' && js[2] == 'u') { js += 2; jhex(); }   /* emoji */
            put_uni(&b, u);
            continue;
        }
        while (*esc && *esc != c) esc += 2;
        if (!*esc) jerr("neznámá sekvence v textu");
        bput(&b, esc + 1, 1);
    }
    js++;
    return bdone(&b);
}

static V jvalue(int level)
{
    V r;
    if (level > 50) jerr("příliš hluboké vnoření");
    jws();
    if (*js == '"') return jstring();
    if (*js == '[') {
        r = varr(4);
        for (js++, jws(); *js != ']';) {
            apush(r.a, jvalue(level + 1));
            jws();
            if (*js == ',') { js++; jws(); if (*js == ']') jerr("čárka navíc"); }
            else if (*js != ']') jerr("očekávám , nebo ]");
        }
        js++;
        return r;
    }
    if (*js == '{') {
        r = vmap();
        for (js++, jws(); *js != '}';) {
            if (*js != '"') jerr("očekávám klíč v uvozovkách");
            V k = jstring();
            jws();
            if (*js++ != ':') { js--; jerr("chybí :"); }
            mset(r.m, k.s, jvalue(level + 1));
            drop(k);
            jws();
            if (*js == ',') { js++; jws(); if (*js == '}') jerr("čárka navíc"); }
            else if (*js != '}') jerr("očekávám , nebo }");
        }
        js++;
        return r;
    }
    if (!strncmp(js, "true", 4)) { js += 4; return vint(1); }
    if (!strncmp(js, "false", 5)) { js += 5; return vint(0); }
    if (!strncmp(js, "null", 4)) { js += 4; return vnull(); }
    const char *s = js;
    u32 v = 0;
    bool whole = true;                              /* necele nebo prilis velke cislo zustane textem */
    if (*js == '-') js++;
    if (!isdig(*js)) jerr("neznámá hodnota");
    for (; isdig(*js); js++) { if (v > 214748363) whole = false; v = v * 10 + *js - '0'; }
    while (isdig(*js) || *js == '.' || *js == 'e' || *js == 'E' || *js == '+' || *js == '-') { whole = false; js++; }
    return whole ? vint(*s == '-' ? 0u - v : v) : vstrn(s, js - s);
}
static V f_json_parse(ARGS)
{
    (void)n;
    js = js_start = T(a, 0)->d;
    V r = jvalue(0);
    jws();
    if (*js) jerr("text za koncem dat");
    return r;
}

static void jquote(Buf *b, const Str *s)
{
    bput(b, "\"", 1);
    for (int i = 0; i < s->len; i++) {
        u8 c = s->d[i];
        char x[8];
        if (c == '"' || c == '\\') { x[0] = '\\'; x[1] = c; bput(b, x, 2); }
        else if (c == '\n') bput(b, "\\n", 2);
        else if (c == '\t') bput(b, "\\t", 2);
        else if (c < 32) { snprintf(x, sizeof x, "\\u%04x", c); bput(b, x, 6); }
        else bput(b, (char *)&c, 1);
    }
    bput(b, "\"", 1);
}
static void jout(Buf *b, V v, int level)
{
    if (level > 50) die("Příliš hluboko vnořená data");
    if (v.t == V_STR) { jquote(b, v.s); return; }
    if (v.t == V_ARR) {
        bput(b, "[", 1);
        for (int i = 0; i < v.a->n; i++) { if (i) bput(b, ",", 1); jout(b, v.a->v[i], level + 1); }
        bput(b, "]", 1);
    } else if (v.t == V_MAP) {
        bput(b, "{", 1);
        for (int i = 0; i < v.m->k->n; i++) {
            if (i) bput(b, ",", 1);
            jquote(b, v.m->k->v[i].s);
            bput(b, ":", 1);
            jout(b, v.m->v->v[i], level + 1);
        }
        bput(b, "}", 1);
    } else { V s = tostr(v, 0); bput(b, s.s->d, s.s->len); drop(s); }
}
static V f_json_text(ARGS) { (void)n; Buf b = { 0 }; jout(&b, a[0], 0); return bdone(&b); }

/* ---- sit ---- */
static void net_fail(void) __attribute__((noreturn));
static void net_fail(void) { if (kbd_break) stop(); die("%s", net_error); }

static V f_urlenc(ARGS)
{
    (void)n;
    V s = tostr(a[0], 0), u = to_utf8(s.s);
    Buf b = { 0 };
    for (int i = 0; i < u.s->len; i++) {
        u8 c = u.s->d[i];
        char x[4] = { c };
        bool plain = isdig(c) || (toup(c) >= 'A' && toup(c) <= 'Z') || (c < 128 && strchr("-_.~", c));
        if (!plain) snprintf(x, sizeof x, "%%%02X", c);
        bput(&b, x, plain ? 1 : 3);
    }
    drop(s);
    drop(u);
    return bdone(&b);
}
static V f_ip(ARGS) { NOUSE; char b[16]; if (net_up(false)) net_fail(); return vstr(net_ipstr(net.ip, b)); }
static V f_resolve(ARGS) { (void)n; char b[16]; u32 ip; if (net_resolve(T(a, 0)->d, &ip)) net_fail(); return vstr(net_ipstr(ip, b)); }
static V f_ping(ARGS)                               /* ms, -1 = bez odpovedi */
{
    (void)n;
    u32 ip, us;
    int ttl;
    if (net_resolve(T(a, 0)->d, &ip)) net_fail();
    if (!net_ping(ip, &us, &ttl)) return vint(us / 1000);
    if (kbd_break) stop();
    return vint(-1);
}

typedef struct { HttpReq q; int len; } TextReq;
static char webbuf[MAXSTR];
static int text_sink(HttpReq *q, const u8 *d, int n)        /* tady se nesmi volat die() */
{
    TextReq *t = (TextReq *)q;
    if (t->len + n > MAXSTR) { snprintf(net_error, sizeof net_error, "Odpověď je větší než 1 MB, použijte download"); return E_NET; }
    memcpy(webbuf + t->len, d, n);
    t->len += n;
    return 0;
}
static V http_text(const char *url, const Str *body, const char *type)
{
    TextReq t;
    memset(&t, 0, sizeof t);
    t.q.url = url;
    t.q.sink = text_sink;
    if (body) { t.q.body = body->d; t.q.blen = body->len; t.q.type = type; }
    int r = http_request(&t.q);
    if (r < 0) net_fail();
    if (r >= 400) die("Server vrátil chybu %d", r);
    return from_utf8(webbuf, t.len);
}
static V f_http_get(ARGS) { (void)n; return http_text(T(a, 0)->d, NULL, NULL); }
static V f_http_post(ARGS)                          /* mapa a pole se poslou jako JSON */
{
    bool json = a[1].t == V_MAP || a[1].t == V_ARR;
    const char *type = n > 2 ? T(a, 2)->d : json ? "application/json" : "application/x-www-form-urlencoded";
    T(a, 0);
    V s = json ? f_json_text(a + 1, 1) : tostr(a[1], 0), u = to_utf8(s.s), r = http_text(a[0].s->d, u.s, type);
    drop(s);
    drop(u);
    return r;
}
static V f_download(ARGS)                           /* vraci pocet bajtu */
{
    (void)n;
    T(a, 1);
    int r = http_download(T(a, 0)->d, a[1].s->d, false, false);
    if (r < 0) net_fail();
    return vint(r);
}

static const BI builtins[] = {
    { "print", 0, MAXARGS, f_print }, { "out", 0, MAXARGS, f_out }, { "cls", 0, 0, f_cls }, { "at", 2, 2, f_at },
    { "color", 0, 1, f_color }, { "put", 3, 3, f_put }, { "frame", 1, 1, f_frame }, { "box", 4, 5, f_box }, { "width", 0, 0, f_width },
    { "height", 0, 0, f_height }, { "cursor", 1, 1, f_cursor }, { "input", 0, 1, f_input }, { "key", 0, 0, f_key },
    { "keyhit", 0, 0, f_keyhit }, { "keydown", 1, 1, f_keydown }, { "mouse", 0, 0, f_mouse }, { "sound", 1, 2, f_sound }, { "sleep", 1, 1, f_sleep }, { "msg", 2, 2, f_msg }, { "ask", 2, 2, f_ask },
    { "len", 1, 1, f_len }, { "str", 1, 1, f_str }, { "int", 1, 1, f_int }, { "type", 1, 1, f_type },
    { "upper", 1, 1, f_upper }, { "lower", 1, 1, f_lower }, { "sub", 2, 3, f_sub }, { "find", 2, 3, f_find },
    { "replace", 3, 3, f_replace }, { "split", 2, 2, f_split }, { "join", 2, 2, f_join }, { "trim", 1, 1, f_trim },
    { "pad", 2, 2, f_pad }, { "repeat", 2, 2, f_repeat }, { "chr", 1, 1, f_chr }, { "asc", 1, 1, f_asc },
    { "push", 2, MAXARGS, f_push }, { "pop", 1, 2, f_pop }, { "array", 1, 2, f_array }, { "sort", 1, 2, f_sort },
    { "abs", 1, 1, f_abs }, { "min", 1, MAXARGS, f_min }, { "max", 1, MAXARGS, f_max }, { "rnd", 1, 1, f_rnd },
    { "read", 1, 1, f_read }, { "write", 2, 2, f_write }, { "append", 2, 2, f_append }, { "exists", 1, 1, f_exists },
    { "isdir", 1, 1, f_isdir }, { "size", 1, 1, f_size }, { "remove", 1, 1, f_remove }, { "mkdir", 1, 1, f_mkdir },
    { "files", 0, 1, f_files }, { "cwd", 0, 0, f_cwd }, { "run", 1, 1, f_run }, { "output", 1, 1, f_output },
    { "date", 0, 0, f_date }, { "time", 0, 0, f_time }, { "ticks", 0, 0, f_ticks }, { "user", 0, 0, f_user },
    { "args", 0, 0, f_args }, { "exit", 0, 0, f_exit },
    { "keys", 1, 1, f_keys }, { "values", 1, 1, f_values }, { "has", 2, 2, f_has }, { "del", 2, 2, f_del },
    { "clone", 1, 1, f_clone }, { "range", 2, 3, f_range }, { "insert", 3, 3, f_insert }, { "slice", 2, 3, f_slice },
    { "sum", 1, 1, f_sum }, { "reverse", 1, 1, f_reverse }, { "shuffle", 1, 1, f_shuffle }, { "call", 1, MAXARGS, f_call },
    { "map", 2, 2, f_map }, { "filter", 2, 2, f_filter }, { "reduce", 3, 3, f_reduce }, { "error", 1, 1, f_error },
    { "pow", 2, 2, f_pow }, { "sqrt", 1, 1, f_sqrt }, { "hex", 1, 1, f_hex }, { "bin", 1, 1, f_bin },
    { "band", 2, 2, f_band }, { "bor", 2, 2, f_bor }, { "bxor", 2, 2, f_bxor }, { "shl", 2, 2, f_shl }, { "shr", 2, 2, f_shr },
    { "starts", 2, 2, f_starts }, { "ends", 2, 2, f_ends }, { "count", 2, 2, f_count }, { "format", 1, MAXARGS, f_format },
    { "center", 2, 2, f_center }, { "lines", 1, 1, f_lines }, { "copy", 2, 2, f_copy }, { "rename", 2, 2, f_rename },
    { "rmdir", 1, 1, f_rmdir }, { "fill", 5, 5, f_fill }, { "menu", 2, 2, f_menu }, { "progress", 4, 4, f_progress },
    { "now", 0, 0, f_now }, { "json_parse", 1, 1, f_json_parse }, { "json_text", 1, 1, f_json_text }, { "urlenc", 1, 1, f_urlenc },
    { "ip", 0, 0, f_ip }, { "resolve", 1, 1, f_resolve }, { "ping", 1, 1, f_ping }, { "http_get", 1, 1, f_http_get },
    { "http_post", 2, 3, f_http_post }, { "download", 2, 2, f_download },
};
static int nbuiltins(void) { return sizeof builtins / sizeof *builtins; }
const char *script_builtin(int i) { return i < nbuiltins() ? builtins[i].name : NULL; }

/* ---- spusteni ---- */
static __attribute__((noinline)) void protected_run(int argc, char **argv)
{
    if (__builtin_setjmp(S->jb)) return;            /* chyba nebo exit() */
    S->names = mem(1024 * sizeof *S->names);
    V args = varr(argc);
    for (int i = 1; i < argc; i++) apush(args.a, vstr(argv[i]));
    S->args = args.a;
    S->line = 1;
    next();
    Node *prog = statements(true);
    S->depth = 0;
    exec(prog);
}

/* zacatek prace: vrati puvodni blok pameti; hlavni se vyprazdni, kdyz ho nikdo nepouziva */
static Pool *begin(State *st, Pool *p)
{
    Pool *old = pool;
    bool busy = p != &main_pool;
    for (State *s = S; s; s = s->up) if (s->pool == p) busy = true;
    pool = p;
    if (!busy) { p->top = 0; memset(p->bucket, 0, sizeof p->bucket); }
    st->pool = p;
    st->up = S;
    st->env = &st->globals;
    st->line = 1;
    if (!seed) { DateTime t; rtc_read(&t); seed = (ticks * 2654435761u ^ (t.sec << 16 | t.min << 8 | t.hour)) | 1; }
    script_error_line = 0;
    script_stopped = false;
    return old;
}

int script_run(const char *path, int argc, char **argv)
{
    Ent e;
    State st;
    int r = fs_stat(path, &e);
    if (r) return r;
    if (e.attr & A_DIR) return E_ISDIR;
    if (e.size > 256 * 1024) return E_TOOBIG;
    memset(&st, 0, sizeof st);
    Pool *old = begin(&st, &main_pool);
    r = pool->top + e.size + 32 > pool->size ? E_TOOBIG : 0;
    char *src = (char *)pool->base + pool->top;     /* zdrojak primo z bloku */
    if (!r) { pool->top += (e.size + 32) & ~15u; r = fs_read(&e, 0, src, e.size); }
    if (r < 0) { pool = old; return r; }
    src[e.size] = 0;
    st.src = st.p = src;
    st.file = e.name;
    ink = term_base;
    S = &st;
    v_cursor_show(false);
    protected_run(argc, argv);
    S = st.up;
    pool = old;
    v_hold(false);
    if (script_stopped) sound(0, 0);
    if (!S) v_cursor_show(true);
    term_color(term_base);
    return st.ended ? 0 : script_error_line;
}

/* ---- terminal KalashScriptu: radek po radku, promenne a funkce zustavaji ---- */
#define REPL_MEM (2u * 1024 * 1024)
struct Repl { State st; Pool pool; bool used; };
static Repl repls[MAXTERM];
static u8   repl_mem[MAXTERM][REPL_MEM] __attribute__((aligned(16)));

Repl *repl_new(void)
{
    for (int i = 0; i < MAXTERM; i++) if (!repls[i].used) {
        memset(&repls[i], 0, sizeof repls[i]);
        repls[i].pool.base = repl_mem[i];
        repls[i].pool.size = REPL_MEM;
        repls[i].used = true;
        return &repls[i];
    }
    return NULL;
}

void repl_free(Repl *r) { if (r) r->used = false; }

static bool is_expr(const Node *n)
{
    switch (n->type) {
    case N_CONST: case N_VAR: case N_BIN: case N_AND: case N_OR: case N_NOT: case N_NEG:
    case N_CALL: case N_INDEX: case N_LIST: case N_COND: case N_MAP: return true;
    }
    return false;
}

static __attribute__((noinline)) void repl_line(void)
{
    if (__builtin_setjmp(S->jb)) return;
    if (!S->names) { S->names = mem(1024 * sizeof *S->names); S->args = varr(0).a; }
    next();
    Node *prog = statements(true);
    S->depth = 0;
    for (Node *n = prog->a; n; n = n->next) {
        if (!is_expr(n)) { if (exec(n)) break; continue; }
        V v = eval(n);                              /* vysledek vyrazu se rovnou vypise */
        if (v.t != V_NULL) { emit(&v, 1); term_putc('\n'); }
        drop(v);
    }
}

void repl_run(Repl *r, const char *src)
{
    State *st = &r->st;
    Pool *old = begin(st, &r->pool);
    st->src = st->p = src;
    st->file = "terminál";
    st->nest = st->depth = 0;
    st->tr = NULL;
    st->repl = true;
    st->kept = false;
    st->all = NULL;
    ink = term_base;
    S = st;
    v_cursor_show(false);
    kbd_break = false;
    repl_line();
    if (!st->kept)                                  /* radek bez funkce uz nebude potreba */
        for (Node *n = st->all, *x; n; n = x) { x = n->all; drop(n->val); mfree(n); }
    S = st->up;
    pool = old;
    v_hold(false);
    if (kbd_break) kbd_flush();
    kbd_break = false;
    term_color(term_base);
}

/* ---- relace: funkce jako text, promenne hodnotou ---- */
#define REPL_SES (256 * 1024)                       /* nejvic dat z jednoho terminalu */
static void ses_v(Ses *s, V *v, int level)
{
    int t = ses_int(s, level > 50 ? V_NULL : v->t, V_NULL, V_MAP), n;
    if (s->load) *v = vnull();
    if (t == V_INT) *v = vint(ses_int(s, v->i, -2147483647 - 1, 2147483647));
    else if (t == V_STR) {
        if (!s->load) { ses_blob(s, v->s->d, v->s->len, MAXSTR); return; }
        u32 at = s->n;
        n = ses_int(s, 0, 0, MAXSTR);
        if (s->bad || (u32)n > s->max - s->n) { s->bad = true; return; }
        *v = (V){ .t = V_STR, .s = snew(n) };
        s->n = at;
        ses_blob(s, v->s->d, n, n);
    } else if (t == V_ARR) {
        n = ses_int(s, v->t == V_ARR ? v->a->n : 0, 0, 1 << 24);
        if (s->load) *v = varr(4);
        for (int i = 0; i < n && !s->bad; i++) {
            if (s->load) apush(v->a, vnull());
            ses_v(s, &v->a->v[i], level + 1);
        }
    } else if (t == V_MAP) {
        n = ses_int(s, v->t == V_MAP ? v->m->k->n : 0, 0, 1 << 24);
        if (s->load) *v = vmap();
        for (int i = 0; i < n && !s->bad; i++) {
            if (s->load) { apush(v->m->k, vstrn("", 0)); apush(v->m->v, vnull()); }
            ses_v(s, &v->m->k->v[i], level + 1);
            ses_v(s, &v->m->v->v[i], level + 1);
        }
    }
}

static __attribute__((noinline)) void vars_load(Ses *s)
{
    char name[64];
    if (__builtin_setjmp(S->jb)) return;
    if (!S->names) { S->names = mem(1024 * sizeof *S->names); S->args = varr(0).a; }
    while (!s->bad && ses_int(s, 0, 0, 1)) {
        V v = vnull();
        ses_str(s, name, sizeof name);
        ses_v(s, &v, 0);
        *env_add(&S->globals, intern(name, strlen(name))) = v;
    }
}

void repl_session(Ses *s, Repl *r)
{
    static char src[32 * 1024];
    State *st = &r->st;
    int size = ses_int(s, 0, 0, REPL_SES);          /* delka bloku se doplni na konci */
    u32 from = s->n, max = s->max;
    if (s->bad) return;
    if (s->load) {
        if ((u32)size > max - from) { s->bad = true; return; }
        s->max = from + size;
        while (ses_int(s, 0, 0, 1)) { ses_str(s, src, sizeof src); repl_run(r, src); }
        Pool *old = begin(st, &r->pool);
        st->repl = st->quiet = true;
        st->tr = NULL;
        S = st;
        vars_load(s);
        st->quiet = false;
        S = st->up;
        pool = old;
        s->n = from + size;                         /* dalsi data plati, i kdyby se neco nepovedlo */
        s->max = max;
        s->bad = false;
        return;
    }
    if (max - from > REPL_SES) s->max = from + REPL_SES;
    for (Node *f = st->funcs; f; f = f->next) {
        u32 at = s->n;
        if (f->val.t != V_STR || f->val.s->len >= (int)sizeof src) continue;
        ses_int(s, 1, 0, 1);
        ses_str(s, f->val.s->d, sizeof src);
        if (s->bad || s->max - s->n < 8) { s->n = at; s->bad = false; }
    }
    ses_int(s, 0, 0, 1);
    for (int i = 0; i < st->globals.n; i++) {       /* co se nevejde, vynecha se */
        u32 at = s->n;
        if (strlen(st->globals.name[i]) > 63) continue;
        ses_int(s, 1, 0, 1);
        ses_str(s, (char *)st->globals.name[i], 64);
        ses_v(s, &st->globals.val[i], 0);
        if (s->bad || s->max - s->n < 8) { s->n = at; s->bad = false; }
    }
    ses_int(s, 0, 0, 1);
    s->max = max;
    size = s->n - from;
    memcpy(s->b + from - 4, &size, 4);
}

/* ---- kontrola bez spusteni ---- */
static __attribute__((noinline)) void check_run(void)
{
    if (__builtin_setjmp(S->jb)) return;
    S->names = mem(1024 * sizeof *S->names);
    next();
    statements(true);
    Node *bad = NULL;
    for (Node *n = S->all; n; n = n->all) {         /* volani neznamych funkci, prvni podle radku */
        if (n->type != N_CALL) continue;
        bool known = false;
        for (Node *f = S->funcs; f; f = f->next) if (f->name == n->name) known = true;
        for (int i = 0; i < nbuiltins() && !known; i++) known = !strcmp(builtins[i].name, n->name);
        if (!known && (!bad || n->line < bad->line)) bad = n;
    }
    if (bad) { S->line = bad->line; die("Neznámá funkce %s", bad->name); }
}

int script_check(const char *src, char *msg, int size)
{
    State st;
    memset(&st, 0, sizeof st);
    Pool *old = begin(&st, &main_pool);
    st.src = st.p = src;
    st.quiet = true;
    S = &st;
    check_run();
    S = st.up;
    pool = old;
    strlcpy(msg, st.err, size);
    int r = script_error_line;
    script_error_line = 0;
    return r;
}
