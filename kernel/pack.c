/* Slovniky a dokumentace: balicek za jadrem (tools/mkpack.sh, tools/mkimg.sh).
 * Pred kazdym souborem je sektor "KPAK jmeno velikost". */
#include "kernel.h"

#define PACK_LBA (sys_kernel + 896)
#define PACK_MAX (1024 * 512)
static char pak[PACK_MAX + 1];
static int  end;                                    /* nacteno bajtu, -1 = balicek chybi */

/* dalsi cast radku do mezery */
static const char *word(const char *s, char *out, int max)
{
    int n = 0;
    while (*s && *s != ' ') { if (n < max - 1) out[n++] = *s; s++; }
    out[n] = 0;
    return *s ? s + 1 : s;
}

static int header(const char *h, char *name)        /* velikost obsahu, -1 = konec balicku */
{
    char num[12];
    int n = 0;
    if (strncmp(h, "KPAK ", 5)) return -1;
    word(word(h + 5, name, 16), num, sizeof num);
    for (const char *p = num; isdig(*p); p++) n = n * 10 + *p - '0';
    return n;
}

static void load(void)
{
    char name[16];
    while (end + 512 <= PACK_MAX) {
        if (disk_read(PACK_LBA + end / 512, 1, pak + end)) break;
        int n = header(pak + end, name), sec = n / 512 + 1;     /* za obsahem je vzdy aspon jedna nula */
        if (n < 0 || end + 512 + sec * 512 > PACK_MAX) break;
        bool bad = false;
        for (int i = 0; i < sec && !bad; i += 64)
            bad = disk_read(PACK_LBA + end / 512 + 1 + i, sec - i < 64 ? sec - i : 64, pak + end + 512 + i * 512);
        if (bad) break;
        end += 512 + sec * 512;
    }
    if (!end) end = -1;
}

char *pack_get(const char *want, int *len)
{
    char name[16];
    if (!end) load();
    for (int p = 0; p < end;) {
        int n = header(pak + p, name);
        if (!strcmp(name, want)) { if (len) *len = n; return pak + p + 512; }
        p += 512 + (n / 512 + 1) * 512;
    }
    return NULL;
}
