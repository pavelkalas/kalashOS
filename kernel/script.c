/* KalashScript - interpret skriptu .KS
 *
 * Text -> strom (Node) -> primo provadeni. Hodnoty: cislo (32 bit), text, pole, null.
 * Texty a pole maji pocitadlo odkazu. Pamet je ze spolecneho bloku, ktery se po
 * skonceni nejvyssiho skriptu cely zahodi, takze chyba (longjmp) nic neztrati. */
#include "kernel.h"

/* ---- pamet: bloky velikosti 2^k ---- */
#define POOL (8u * 1024 * 1024)
#define MAXSTR (1024 * 1024)
#define MAXARGS 16
static u8    pool[POOL] __attribute__((aligned(16)));
static u32   pool_top;
static void *bucket[24];

enum { V_NULL, V_INT, V_STR, V_ARR };
typedef struct Arr Arr;
typedef struct { int ref, len; char d[]; } Str;
typedef struct { u8 t; union { int i; Str *s; Arr *a; }; } V;
struct Arr { int ref, n, cap; V *v; };

enum { N_CONST, N_VAR, N_BIN, N_AND, N_OR, N_NOT, N_NEG, N_CALL, N_INDEX, N_LIST, N_ASSIGN,
       N_IF, N_WHILE, N_FOR, N_EACH, N_BLOCK, N_RETURN, N_BREAK, N_CONTINUE, N_FUNC };
typedef struct Node {
    u8 type, local;
    u16 op;
    int line;
    const char *name;
    V val;
    struct Node *a, *b, *c, *d, *next;
    struct Node *fn;                                /* N_CALL: nalezena funkce */
    int bi;                                         /* N_CALL: vestavena + 1 */
} Node;

typedef struct { const char **name; V *val; int n, cap; } Env;
enum { T_EOF, T_NL, T_NUM, T_STR, T_NAME, T_OP };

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
    struct State *up;
} State;

static State *S;
int script_error_line;
static u32 seed;

static void die(const char *fmt, ...) __attribute__((noreturn, format(printf, 1, 2)));
static void die(const char *fmt, ...)
{
    char m[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(m, sizeof m, fmt, ap);
    va_end(ap);
    script_error_line = S->line;
    if (term_x) kerr("\n");
    kerr("%s, řádek %d: %s\n", S->file, S->line, m);
    __builtin_longjmp(S->jb, 1);
}

static void *mem(u32 n)
{
    int k = 5;
    while ((1u << k) < n + 8) if (++k >= 23) die("Příliš velký blok paměti");
    u32 *p = bucket[k];
    if (p) bucket[k] = *(void **)(p + 2);
    else {
        if (pool_top + (1u << k) > POOL) die("Došla paměť pro skripty");
        p = (u32 *)(pool + pool_top);
        pool_top += 1u << k;
        p[0] = k;
    }
    memset(p + 2, 0, n);
    return p + 2;
}

static void mfree(void *q)
{
    if (!q) return;
    u32 k = ((u32 *)q)[-2];
    *(void **)q = bucket[k];
    bucket[k] = (u32 *)q - 2;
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
    return v;
}

static void drop(V v)
{
    if (v.t == V_STR) { if (!--v.s->ref) mfree(v.s); }
    else if (v.t == V_ARR && !--v.a->ref) {
        for (int i = 0; i < v.a->n; i++) drop(v.a->v[i]);
        mfree(v.a->v);
        mfree(v.a);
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

static bool truth(V v) { return v.t == V_INT ? v.i != 0 : v.t == V_STR ? v.s->len > 0 : v.t == V_ARR ? v.a->n > 0 : false; }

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
    if (level > 4) return vstr("[...]");
    V r = vstr("[");
    for (int i = 0; i < v.a->n; i++) {
        if (i) r = append(r, ", ", 2);
        V e = tostr(v.a->v[i], level + 1);
        r = append(r, e.s->d, e.s->len);
        drop(e);
    }
    return append(r, "]", 1);
}

static const char *tname(V v) { static const char *n[] = { "null", "číslo", "text", "pole" }; return n[v.t]; }

static int scmp(const Str *a, const Str *b)
{
    int n = a->len < b->len ? a->len : b->len, c = memcmp(a->d, b->d, n);
    return c ? c : a->len - b->len;
}

static bool equal(V a, V b)
{
    if (a.t != b.t) return false;
    return a.t == V_INT ? a.i == b.i : a.t == V_STR ? !scmp(a.s, b.s) : a.t == V_ARR ? a.a == b.a : true;
}

/* ---- lexer ---- */
static const char *const keywords[] = { "if", "else", "while", "for", "to", "step", "in", "func", "return", "break",
    "continue", "let", "and", "or", "not", "true", "false", "null", NULL };

bool script_keyword(const char *s, int len)
{
    for (int i = 0; keywords[i]; i++)
        if ((int)strlen(keywords[i]) == len && !strncmp(keywords[i], s, len)) return true;
    return false;
}

static bool alpha(u8 c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || toup(c) != tolow(c); }

/* zvyrazneni syntaxe pro editor a navod; b je radek, p == 0 zacina novy */
u8 code_color(const char *b, int len, int p)
{
    static int end, skip;
    static u8 col, quote;
    u8 c = b[p];
    if (!p) { end = 0; skip = -1; quote = 0; }
    if (quote) {
        if (p == skip) return 0x1E;
        if (c == '\\' && quote == '"') skip = p + 1;
        else if (c == quote) quote = 0;
        return 0x1E;
    }
    if (p < end) return col;
    if (c == '"' || c == '\'') { quote = c; return 0x1E; }
    if (c == '#' || (c == '/' && p + 1 < len && b[p + 1] == '/')) { end = len; return col = 0x1A; }
    if (!alpha(c) && !isdig(c)) return 0x17;
    for (end = p; end < len && (alpha(b[end]) || isdig(b[end])); end++) { }
    return col = isdig(c) ? 0x1D : script_keyword(b + p, end - p) ? 0x1F : end < len && b[end] == '(' ? 0x1B : 0x17;
}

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
    while (isop('[')) {
        Node *x = node(N_INDEX);
        open();
        x->a = n;
        x->b = expr();
        close(']');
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
        next();
        n->name = new_name();
        for (Node *f = S->funcs; f; f = f->next) if (f->name == n->name) die("Funkce %s už existuje", n->name);
        if (!isop('(')) die("Za jménem funkce chybí '('");
        open();
        n->a = list_until(')');
        for (Node *a = n->a; a; a = a->next) { if (a->type != N_VAR) die("Parametr musí být jméno"); n->op++; }
        n->b = block();
        n->next = S->funcs;
        S->funcs = n;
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
        if (l->type != N_VAR && l->type != N_INDEX) die("Vlevo od = musí být proměnná nebo prvek pole");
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
    if (kbd_break) die("Přerušeno klávesou Ctrl+C");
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

static V call(Node *n)
{
    V a[MAXARGS];
    int argc = 0;
    for (Node *x = n->a; x; x = x->next) {
        if (argc == MAXARGS) die("Funkce může mít nejvýš %d parametrů", MAXARGS);
        a[argc++] = eval(x);
    }
    S->line = n->line;
    if (!n->fn && !n->bi) {
        for (Node *f = S->funcs; f; f = f->next) if (f->name == n->name) n->fn = f;
        for (int i = 0; !n->fn && i < nbuiltins(); i++) if (!strcmp(builtins[i].name, n->name)) n->bi = i + 1;
        if (!n->fn && !n->bi) die("Neznámá funkce %s", n->name);
    }
    V r;
    if (n->bi) {
        const BI *b = &builtins[n->bi - 1];
        if (argc < b->min || argc > b->max) die("%s: chybný počet parametrů (%d)", b->name, argc);
        r = b->fn(a, argc);
        for (int i = 0; i < argc; i++) drop(a[i]);
        return r;
    }
    if (argc != n->fn->op) die("%s: čekám %d parametrů, dostal jsem %d", n->name, n->fn->op, argc);
    Env e = { 0 }, *old = S->env;
    int i = 0;
    for (Node *p = n->fn->a; p; p = p->next) *env_add(&e, p->name) = a[i++];
    S->env = &e;
    r = exec(n->fn->b) == F_RETURN ? S->ret : vnull();
    S->ret = vnull();
    S->env = old;
    for (i = 0; i < e.n; i++) drop(e.val[i]);
    mfree(e.name);
    mfree(e.val);
    return r;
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
    case N_INDEX:
        a = eval(n->a);
        b = eval(n->b);
        S->line = n->line;
        if (a.t == V_ARR) r = keep(a.a->v[index_of(b, a.a->n)]);
        else if (a.t == V_STR) r = vstrn(a.s->d + index_of(b, a.s->len), 1);
        else die("%s nelze indexovat", tname(a));
        drop(a);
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
    if (arr.t != V_ARR) die("Měnit po prvcích lze jen pole, ne %s", tname(arr));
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
        if (l.t != V_ARR && l.t != V_STR) die("for ... in potřebuje pole nebo text");
        for (int i = 0; i < (l.t == V_ARR ? l.a->n : l.s->len); i++) {
            set_var(n->name, l.t == V_ARR ? keep(l.a->v[i]) : vstrn(l.s->d + i, 1), false);
            f = exec(n->d);
            if (f == F_BREAK || f == F_RETURN) break;
        }
        drop(l);
        break;
    }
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
    term_x = clamp(I(a, 0), 0, SCR_W - 1);
    term_y = TERM_TOP + clamp(I(a, 1), 0, TERM_ROWS - 1);
    return vnull();
}
static u8 ink = 0x07;
static V f_color(ARGS) { ink = n ? I(a, 0) : term_base; term_color(ink); return vnull(); }
static V f_put(ARGS)                                /* bez posunu obrazovky, orizne se */
{
    (void)n;
    int x = I(a, 0), y = I(a, 1);
    V s = tostr(a[2], 0);
    if (y >= 0 && y < TERM_ROWS)
        for (int i = 0; i < s.s->len && x + i < SCR_W; i++) v_put(x + i, TERM_TOP + y, s.s->d[i], ink, BL_NONE);
    drop(s);
    return vnull();
}
static V f_box(ARGS)
{
    int x = I(a, 0), y = I(a, 1), w = I(a, 2), h = I(a, 3);
    if (w < 2 || h < 2 || x < 0 || y < 0 || x + w > SCR_W || y + h > TERM_ROWS) die("Rámeček se nevejde na obrazovku");
    ui_frame(x, TERM_TOP + y, w, h, ink, n > 4 && T(a, 4)->len < w - 5 ? T(a, 4)->d : NULL, ink, true);
    return vnull();
}
static V f_width(ARGS) { NOUSE; return vint(SCR_W); }
static V f_height(ARGS) { NOUSE; return vint(TERM_ROWS); }
static V f_cursor(ARGS) { (void)n; v_cursor(term_x, term_y); v_cursor_show(I(a, 0)); return vnull(); }

static V f_input(ARGS)
{
    char b[200];
    if (n) emit(a, 1);
    int r = readline(b, sizeof b, false);
    v_cursor_show(false);
    if (!r) { kbd_break = false; die("Přerušeno klávesou Ctrl+C"); }
    return vstr(b);
}

static V keyname(int k)
{
    static const char *const nav[] = { "UP", "DOWN", "LEFT", "RIGHT", "HOME", "END", "PGUP", "PGDN", "INS", "DEL" };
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
static V f_keyhit(ARGS) { NOUSE; return kbd_hit() ? keyname(getkey()) : vstr(""); }

static V f_sleep(ARGS)
{
    (void)n;
    u32 s = ticks, t = clamp(I(a, 0), 0, 3600000) / 10;
    while (ticks - s < t) { tick(); cpu_idle(); }
    return vnull();
}

static V f_msg(ARGS) { (void)n; ui_msg(T(a, 0)->d, T(a, 1)->d, false); return vnull(); }
static V f_ask(ARGS) { (void)n; return vint(ui_ask(T(a, 0)->d, T(a, 1)->d, "Ano|Ne", false) == 0); }

static V f_len(ARGS) { (void)n; return vint(a[0].t == V_ARR ? a[0].a->n : T(a, 0)->len); }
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
    for (; isdig(*p); p++) v = v * 10 + (*p - '0');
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

static bool less(V x, V y)
{
    if (x.t != y.t || (x.t != V_INT && x.t != V_STR)) die("Řadit lze jen samá čísla nebo samé texty");
    return x.t == V_INT ? x.i < y.i : scmp(x.s, y.s) < 0;
}
static V f_sort(ARGS)                               /* nove pole; slucovani zdola */
{
    (void)n;
    Arr *l = L(a, 0);
    V r = varr(l->n), t = varr(l->n);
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

static const BI builtins[] = {
    { "print", 0, MAXARGS, f_print }, { "out", 0, MAXARGS, f_out }, { "cls", 0, 0, f_cls }, { "at", 2, 2, f_at },
    { "color", 0, 1, f_color }, { "put", 3, 3, f_put }, { "box", 4, 5, f_box }, { "width", 0, 0, f_width },
    { "height", 0, 0, f_height }, { "cursor", 1, 1, f_cursor }, { "input", 0, 1, f_input }, { "key", 0, 0, f_key },
    { "keyhit", 0, 0, f_keyhit }, { "sleep", 1, 1, f_sleep }, { "msg", 2, 2, f_msg }, { "ask", 2, 2, f_ask },
    { "len", 1, 1, f_len }, { "str", 1, 1, f_str }, { "int", 1, 1, f_int }, { "type", 1, 1, f_type },
    { "upper", 1, 1, f_upper }, { "lower", 1, 1, f_lower }, { "sub", 2, 3, f_sub }, { "find", 2, 3, f_find },
    { "replace", 3, 3, f_replace }, { "split", 2, 2, f_split }, { "join", 2, 2, f_join }, { "trim", 1, 1, f_trim },
    { "pad", 2, 2, f_pad }, { "repeat", 2, 2, f_repeat }, { "chr", 1, 1, f_chr }, { "asc", 1, 1, f_asc },
    { "push", 2, MAXARGS, f_push }, { "pop", 1, 2, f_pop }, { "array", 1, 2, f_array }, { "sort", 1, 1, f_sort },
    { "abs", 1, 1, f_abs }, { "min", 1, MAXARGS, f_min }, { "max", 1, MAXARGS, f_max }, { "rnd", 1, 1, f_rnd },
    { "read", 1, 1, f_read }, { "write", 2, 2, f_write }, { "append", 2, 2, f_append }, { "exists", 1, 1, f_exists },
    { "isdir", 1, 1, f_isdir }, { "size", 1, 1, f_size }, { "remove", 1, 1, f_remove }, { "mkdir", 1, 1, f_mkdir },
    { "files", 0, 1, f_files }, { "cwd", 0, 0, f_cwd }, { "run", 1, 1, f_run }, { "output", 1, 1, f_output },
    { "date", 0, 0, f_date }, { "time", 0, 0, f_time }, { "ticks", 0, 0, f_ticks }, { "user", 0, 0, f_user },
    { "args", 0, 0, f_args }, { "exit", 0, 0, f_exit },
};
static int nbuiltins(void) { return sizeof builtins / sizeof *builtins; }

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

int script_run(const char *path, int argc, char **argv)
{
    Ent e;
    State st;
    int r = fs_stat(path, &e);
    if (r) return r;
    if (e.attr & A_DIR) return E_ISDIR;
    if (e.size > 256 * 1024) return E_TOOBIG;
    if (!S) { pool_top = 0; memset(bucket, 0, sizeof bucket); }
    if (pool_top + e.size + 32 > POOL) return E_TOOBIG;
    char *src = (char *)pool + pool_top;            /* zdrojak primo z bloku */
    pool_top += (e.size + 32) & ~15u;
    r = fs_read(&e, 0, src, e.size);
    if (r < 0) return r;
    src[e.size] = 0;

    memset(&st, 0, sizeof st);
    st.src = st.p = src;
    st.file = e.name;
    st.env = &st.globals;
    st.up = S;
    if (!seed) { DateTime t; rtc_read(&t); seed = (ticks * 2654435761u ^ (t.sec << 16 | t.min << 8 | t.hour)) | 1; }
    script_error_line = 0;
    ink = term_base;
    S = &st;
    v_cursor_show(false);
    protected_run(argc, argv);
    S = st.up;
    if (!S) v_cursor_show(true);
    term_color(term_base);
    return st.ended ? 0 : script_error_line;
}
