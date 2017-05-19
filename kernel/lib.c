#include "kernel.h"
#include "cp852.inc"

void *memcpy(void *d, const void *s, size_t n)
{
    void *r = d;
    __asm__ volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(n) :: "memory");
    return r;
}

void *memmove(void *d, const void *s, size_t n)
{
    if (d <= s || (u8 *)d >= (const u8 *)s + n) return memcpy(d, s, n);
    u8 *dd = (u8 *)d + n - 1;
    const u8 *ss = (const u8 *)s + n - 1;
    __asm__ volatile("std; rep movsb; cld" : "+D"(dd), "+S"(ss), "+c"(n) :: "memory");
    return d;
}

void *memset(void *d, int c, size_t n)
{
    void *r = d;
    __asm__ volatile("rep stosb" : "+D"(d), "+c"(n) : "a"(c) : "memory");
    return r;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const u8 *x = a, *y = b;
    for (; n; n--, x++, y++)
        if (*x != *y) return *x - *y;
    return 0;
}

size_t strlen(const char *s) { const char *p = s; while (*p) p++; return p - s; }

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) a++, b++;
    return (u8)*a - (u8)*b;
}

int strncmp(const char *a, const char *b, size_t n)
{
    for (; n; n--, a++, b++) {
        if (*a != *b) return (u8)*a - (u8)*b;
        if (!*a) return 0;
    }
    return 0;
}

int stricmp(const char *a, const char *b)
{
    while (*a && toup(*a) == toup(*b)) a++, b++;
    return toup(*a) - toup(*b);
}

char *strchr(const char *s, int c)
{
    for (;; s++) {
        if (*s == (char)c) return (char *)s;
        if (!*s) return NULL;
    }
}

void strlcpy(char *d, const char *s, size_t size)
{
    size_t i = 0;
    for (; i + 1 < size && s[i]; i++) d[i] = s[i];
    d[i] = 0;
}

static const char lower_cz[] = "áéíóúýčďěňřšťůžäöü";
static const char upper_cz[] = "ÁÉÍÓÚÝČĎĚŇŘŠŤŮŽÄÖÜ";

u8 toup(u8 c)
{
    if (c >= 'a' && c <= 'z') return c - 32;
    if (c >= 0x80)
        for (int i = 0; lower_cz[i]; i++)
            if ((u8)lower_cz[i] == c) return upper_cz[i];
    return c;
}

u8 tolow(u8 c)
{
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0x80)
        for (int i = 0; upper_cz[i]; i++)
            if ((u8)upper_cz[i] == c) return lower_cz[i];
    return c;
}

void strupr(char *s) { for (; *s; s++) *s = toup(*s); }
bool isdig(u8 c) { return c >= '0' && c <= '9'; }

bool wordch(u8 c) { return isdig(c) || c == '_' || toup(c) != tolow(c); }

int parse_int(const char **s)
{
    if (!isdig(**s)) return -1;
    int n = 0;
    for (; isdig(**s); (*s)++)
        if (n < 100000) n = n * 10 + (**s - '0');
    return n;
}

/* podporuje: %% %c %s %d %u %x, priznaky '-' a '0', sirku, '*', presnost u %s */
int vsnprintf(char *out, size_t size, const char *fmt, va_list ap)
{
    size_t n = 0;
#define EMIT(ch) do { if (n + 1 < size) out[n] = (ch); n++; } while (0)
    for (; *fmt; fmt++) {
        if (*fmt != '%') { EMIT(*fmt); continue; }
        fmt++;
        bool left = false, zero = false;
        for (;; fmt++) {
            if (*fmt == '-') left = true;
            else if (*fmt == '0') zero = true;
            else break;
        }
        int width = 0, prec = -1;
        if (*fmt == '*') { width = va_arg(ap, int); fmt++; }
        else while (isdig(*fmt)) width = width * 10 + *fmt++ - '0';
        if (*fmt == '.') {
            fmt++;
            prec = 0;
            if (*fmt == '*') { prec = va_arg(ap, int); fmt++; }
            else while (isdig(*fmt)) prec = prec * 10 + *fmt++ - '0';
        }
        while (*fmt == 'l') fmt++;

        char tmp[12], *s = tmp;
        int len;
        if (*fmt == 'p' && fmt[1] == 'P') {         /* %pP: cesta i s pismenem jednotky */
            fmt++;
            s = va_arg(ap, char *);
            if (s[0] && s[1] && s[2] == ':') s++; else { EMIT('C'); EMIT(':'); }
            len = strlen(s);
            if (len == 2 && s[1] == ':') { tmp[0] = s[0]; tmp[1] = ':'; tmp[2] = '\\'; s = tmp; len = 3; }
        } else if (*fmt == 'c') { tmp[0] = va_arg(ap, int); len = 1; }
        else if (*fmt == 's') {
            s = va_arg(ap, char *);
            for (len = 0; s[len] && (prec < 0 || len < prec); len++) { }
        } else if (*fmt == 'd' || *fmt == 'u' || *fmt == 'x' || *fmt == 'X') {      /* sestnactkove vzdy velkymi */
            u32 v = va_arg(ap, u32), base = toup(*fmt) == 'X' ? 16 : 10;
            bool neg = *fmt == 'd' && (int)v < 0;
            if (neg) v = -v;
            s = tmp + sizeof tmp;
            do *--s = "0123456789ABCDEF"[v % base]; while (v /= base);
            if (neg) *--s = '-';
            len = tmp + sizeof tmp - s;
        } else { tmp[0] = *fmt; len = 1; if (!*fmt) break; }

        int pad = width - len;
        if (!left) for (; pad > 0; pad--) EMIT(zero ? '0' : ' ');
        for (int i = 0; i < len; i++) EMIT(s[i]);
        for (; pad > 0; pad--) EMIT(' ');
    }
#undef EMIT
    if (size) out[n < size ? n : size - 1] = 0;
    return n;
}

int snprintf(char *out, size_t size, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out, size, fmt, ap);
    va_end(ap);
    return n;
}

char *fmt_num(u32 n, char *out)
{
    char tmp[16];
    int i = 0, digits = 0;
    do {
        if (digits && digits % 3 == 0) tmp[i++] = ' ';
        tmp[i++] = '0' + n % 10;
        digits++;
    } while (n /= 10);
    for (int j = 0; j < i; j++) out[j] = tmp[i - 1 - j];
    out[i] = 0;
    return out;
}

/* ---- UTF-8 a CP852 ---- */
u8 uni_to_852(u32 u)                                /* co v CP852 neni, bude '?' */
{
    if (u < 128) return u;
    if (u == 0x2013 || u == 0x2014) return '-';
    if (u >= 0x2018 && u <= 0x201A) return '\'';
    if (u >= 0x201C && u <= 0x201F) return '"';
    for (int i = 0; i < 128; i++) if (cp852[i] == u) return 128 + i;
    return '?';
}

int utf8_char(const u8 *p, int n, u32 *u)           /* delka znaku, 0 = neplatny */
{
    int k = p[0] < 0x80 ? 1 : p[0] >= 0xC2 && p[0] < 0xE0 ? 2 : p[0] >= 0xE0 && p[0] < 0xF0 ? 3 : p[0] >= 0xF0 && p[0] < 0xF5 ? 4 : 0;
    if (!k || k > n) return 0;
    *u = k == 1 ? p[0] : p[0] & (0x7F >> k);
    for (int i = 1; i < k; i++) { if ((p[i] & 0xC0) != 0x80) return 0; *u = *u << 6 | (p[i] & 0x3F); }
    return k;
}

int utf8_put(u8 c, char *o)                         /* znak CP852 jako UTF-8, vraci delku (max 3) */
{
    u32 u = c < 128 ? c : cp852[c - 128];
    if (u < 0x80) { o[0] = u; return 1; }
    if (u < 0x800) { o[0] = 0xC0 | u >> 6; o[1] = 0x80 | (u & 63); return 2; }
    o[0] = 0xE0 | u >> 12; o[1] = 0x80 | (u >> 6 & 63); o[2] = 0x80 | (u & 63);
    return 3;
}
