/* Relace: po prihlaseni jde klavesou F6 obnovit, co bylo otevrene pred vypnutim.
 *
 * Stav se uklada sam, kdyz se chvili nepise, a pri vypnuti. Kazdy uzivatel ma svuj soubor
 * \SYSTEM\RELACE\xxxxxxxx.SES; pri prvnim zapisu po startu se predchozi relace prejmenuje na .OLD.
 * Stejne funkce ses_* data zapisuji i ctou, takze poradi polozek je na obou stranach stejne. */
#include "kernel.h"

#define DIR   "\\SYSTEM\\RELACE"
#define MAGIC "KSES-02"                             /* zvysit pri kazde zmene formatu */
#define MAXAPP 8

typedef struct {
    char magic[8];
    u32 sum, len;                                   /* kontrolni soucet a delka dat za hlavickou */
    int day, mon, year, hour, min;
    int docs, terms;
    char apps[MAXAPP + 1];
} Head;

static u8   buf[8 * 1024 * 1024];
static char apps[MAXAPP + 1], want[MAXAPP + 1];     /* programy nad sebou: K, E, M, S; want = co jeste spustit */
static bool on, resuming, avail, rotated;
static Head prev;                                   /* nabizena relace */
static char prev_path[PATHMAX], owner[NAMELEN], lost[600];
static int  hold;
static u32  seen, last_sum;                         /* klavesy a obsah pri poslednim ulozeni */

/* ---- zapis a cteni ---- */
static void raw(Ses *s, void *p, u32 n)
{
    if (s->bad || n > s->max - s->n) { s->bad = true; if (s->load) memset(p, 0, n); return; }
    if (s->load) memcpy(p, s->b + s->n, n); else memcpy(s->b + s->n, p, n);
    s->n += n;
}

int ses_int(Ses *s, int v, int lo, int hi)
{
    raw(s, &v, 4);
    return !s->load ? v : v < lo ? lo : v > hi ? hi : v;
}

int ses_blob(Ses *s, void *p, int n, int max)
{
    raw(s, &n, 4);
    if (n < 0 || n > max) { s->bad = true; return 0; }
    raw(s, p, n);
    return s->bad ? 0 : n;
}

void ses_str(Ses *s, char *t, int size)
{
    int n = ses_blob(s, t, s->load ? 0 : strlen(t), size - 1);
    if (s->load) t[n] = 0;
}

static u32 sum_of(const u8 *p, u32 n) { u32 h = 2166136261u; while (n--) h = (h ^ *p++) * 16777619u; return h; }

/* ---- soubory ---- */
static void file_of(const char *user, const char *ext, char *path)
{
    snprintf(path, PATHMAX, DIR "\\%08X.%s", sum_of((const u8 *)user, strlen(user)), ext);
}

static bool peek(const char *ext)
{
    Ent e;
    file_of(auth_user, ext, prev_path);
    const Cred *o = sys_on();
    avail = fs_stat(prev_path, &e) == E_OK && !(e.attr & A_DIR) && fs_read(&e, 0, &prev, sizeof prev) == sizeof prev
            && !memcmp(prev.magic, MAGIC, sizeof prev.magic) && e.size == prev.len + sizeof prev && prev.len <= sizeof buf - sizeof prev;
    sys_off(o);
    prev.apps[MAXAPP] = 0;
    return avail;
}

static void look(void)                              /* co se da obnovit prihlasenemu uzivateli */
{
    strlcpy(owner, auth_user, sizeof owner);
    rotated = false;
    last_sum = 0;
    if (!peek("SES")) peek("OLD");
}

void session_forget(const char *user)               /* smazany ucet */
{
    char path[PATHMAX];
    file_of(user, "SES", path);
    fs_delete(path);
    file_of(user, "OLD", path);
    fs_delete(path);
}

static void content(Ses *s)
{
    char *a = s->load ? want : apps;
    ses_str(s, a, sizeof want);
    kbd_cz = ses_int(s, kbd_cz, 0, 1);
    shell_session(s);
    web_session(s, lost, sizeof lost);
    if (strchr(a, 'K')) kc_session(s);
    if (strchr(a, 'E')) edit_session(s, lost, sizeof lost);
}

static void save(void)
{
    char path[PATHMAX];
    if (!on || hold || resuming || ui_windows()) return;
    if (strcmp(owner, auth_user)) look();           /* prihlasil se nekdo jiny */
    if (avail && prev.apps[0] && !apps[0]) return;  /* rozdelanou praci neprepsat prazdnym terminalem */
    Head h = { .magic = MAGIC };
    Ses s = { buf + sizeof h, 0, sizeof buf - sizeof h, false, false };
    seen = kbd_count;
    terms_sync();
    content(&s);
    if (s.bad) return;
    h.sum = sum_of(s.b, s.n);
    h.len = s.n;
    if (h.sum == last_sum) return;
    DateTime t;
    rtc_read(&t);
    h.day = t.day; h.mon = t.mon; h.year = t.year; h.hour = t.hour; h.min = t.min;
    h.docs = strchr(apps, 'E') ? edit_count() : 0;
    h.terms = shell_terms();
    strlcpy(h.apps, apps, sizeof h.apps);
    memcpy(buf, &h, sizeof h);
    file_of(owner, "SES", path);
    const Cred *o = sys_on();
    if (!rotated) {
        if (avail && !strcmp(prev_path, path)) {    /* nabizenou relaci jeste nechat */
            file_of(owner, "OLD", prev_path);
            fs_delete(prev_path);
            if (fs_rename(path, prev_path)) avail = false;
        }
        rotated = true;
    }
    int r = fs_write(path, buf, sizeof h + s.n);
    if (r == E_NOPATH) {
        fs_mkdir("\\SYSTEM");
        if (fs_mkdir(DIR) == E_OK) r = fs_write(path, buf, sizeof h + s.n);
    }
    sys_off(o);
    if (!r) last_sum = h.sum;                       /* plny disk nevadi, zkusi se to priste */
}

/* ---- kdy ukladat ---- */
void session_start(void) { look(); seen = kbd_count; on = true; }
void session_hold(bool h) { hold += h ? 1 : -1; }
void session_now(void) { save(); }
void session_idle(u32 since) { if (on && kbd_count != seen && ticks - since >= 100) save(); }

void session_push(char app)
{
    int n = strlen(apps);
    if (n < MAXAPP) { apps[n] = app; apps[n + 1] = 0; }
}

void session_pop(void) { int n = strlen(apps); if (n) apps[n - 1] = 0; }

/* ---- obnoveni ---- */
bool session_available(void)
{
    if (strcmp(owner, auth_user)) look();
    return avail;
}

void session_offer(void)
{
    char ed[40] = "", n[24] = "";
    if (!session_available()) return;
    if (strchr(prev.apps, 'E')) snprintf(ed, sizeof ed, ", editor (souborů: %d)", prev.docs);
    if (prev.terms > 1) snprintf(n, sizeof n, ", terminálů: %d", prev.terms);
    term_color((term_base & 0xF0) | 0x0B);
    kprintf("F6 obnoví relaci z %d. %d. %d %02d:%02d%s%s%s\n", prev.day, prev.mon, prev.year, prev.hour, prev.min, ed,
            strchr(prev.apps, 'K') ? ", Commander" : "", n);
    term_color(term_base);
}

/* nacte relaci do vsech programu; ty se pak spusti pres session_next() */
bool session_load(void)
{
    Ent e;
    if (!session_available()) { ui_msg("Obnovení relace", "Není co obnovit. Relace se ukládá sama a nabídne se po příštím startu.", false); return false; }
    ui_status("OBNOVUJI", 0x4F);
    const Cred *o = sys_on();
    int r = fs_stat(prev_path, &e);
    if (!r) r = fs_read(&e, 0, buf, sizeof buf);
    sys_off(o);
    Head *h = (Head *)buf;
    avail = false;
    if (r < (int)sizeof *h || memcmp(h->magic, MAGIC, sizeof h->magic) || h->len != r - sizeof *h || sum_of(buf + sizeof *h, h->len) != h->sum) {
        ui_msg("Obnovení relace", "Soubor s relací je poškozený, obnovit ho nejde.", true);
        return false;
    }
    Ses s = { buf + sizeof *h, 0, h->len, true, false };
    lost[0] = 0;
    resuming = true;
    content(&s);
    rotated = true;                                 /* dal se pokracuje v te obnovene */
    log_event("INFO", "obnovena relace");
    return true;
}

bool session_resuming(void) { return resuming; }

/* spusti dalsi program z ulozene relace; kazdy program to zavola, jakmile je na obrazovce */
void session_next(void)
{
    char a = want[0];
    if (!resuming) return;
    if (!a) {
        resuming = false;
        if (lost[0]) ui_msg("Obnovení relace", lost, true);
        return;
    }
    memmove(want, want + 1, sizeof want - 1);
    if (a == 'K') kc_run();
    else if (a == 'E') edit_run(NULL, false);
    else if (a == 'M') sysmon_run();
    else if (a == 'S' && cred.admin) settings_run();
    resuming = false;
}
