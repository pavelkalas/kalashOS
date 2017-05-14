/* Protokol udalosti: \SYSTEM\EVENTS.LOG */
#include "kernel.h"

#define LOG_PATH "\\SYSTEM\\EVENTS.LOG"
#define LOG_MAX  32768
static char lb[LOG_MAX + 512];

/* zapise systemovy soubor; adresar \SYSTEM pripadne zalozi */
int sys_write(const char *path, const void *buf, u32 len)
{
    int r = fs_write(path, buf, len);
    if (r == E_NOPATH && fs_mkdir("\\SYSTEM") == E_OK) r = fs_write(path, buf, len);
    return r;
}

static int log_load(void)
{
    Ent e;
    int n = 0;
    if (fs_stat(LOG_PATH, &e) == E_OK && !(e.attr & A_DIR))     /* z vetsiho souboru jen konec */
        n = fs_read(&e, e.size > LOG_MAX ? e.size - LOG_MAX : 0, lb, LOG_MAX);
    if (n < 0) n = 0;
    lb[n] = 0;
    return n;
}

void log_event(const char *level, const char *fmt, ...)
{
    DateTime t;
    char msg[160], line[240];
    Ent e;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    rtc_read(&t);
    snprintf(line, sizeof line, "%02d.%02d.%d %02d:%02d:%02d  %-5s  %-12s %s\r\n",
             t.day, t.mon, t.year, t.hour, t.min, t.sec, level, auth_user, msg);
    if (fs_stat(LOG_PATH, &e) == E_OK && e.size >= LOG_MAX) {   /* plno: nechat novejsi polovinu */
        int n = log_load(), cut = n / 2;
        while (cut < n && lb[cut - 1] != '\n') cut++;
        fs_write(LOG_PATH, lb + cut, n - cut);
    }
    /* chyba (treba plny disk) nesmi zastavit praci */
    if (fs_append(LOG_PATH, line, strlen(line)) == E_NOPATH && fs_mkdir("\\SYSTEM") == E_OK)
        fs_append(LOG_PATH, line, strlen(line));
}

const char *log_tail(int lines)
{
    int n = log_load(), i = n;
    while (i > 0) {
        if (lb[i - 1] == '\n' && i != n && --lines <= 0) break;
        i--;
    }
    return lb + i;
}

int log_clear(void) { return fs_delete(LOG_PATH); }

u8 log_color(const char *line)
{
    if (strlen(line) < 26) return 0x07;
    return !strncmp(line + 21, "WARN", 4) ? 0x0C : !strncmp(line + 21, "AUDIT", 5) ? 0x0E : 0x0A;
}
