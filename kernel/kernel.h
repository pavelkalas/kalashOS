/* KalashOS - spolecne deklarace.
 * Zdrojaky jsou v UTF-8, ale gcc (-fexec-charset=CP852) prevadi retezce do
 * kodove stranky 852, takze kazdy cesky znak je za behu presne jeden bajt. */
#pragma once
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;

#define OS_NAME "KalashOS"
#define OS_VER  "5.0"
#define PATHMAX 128             /* velikost bufferu; absolutni cesta ma max 110 znaku */

static inline void outb(u16 p, u8 v)  { __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static inline void outl(u16 p, u32 v) { __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
static inline u32  inl(u16 p)  { u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline void outw(u16 p, u16 v) { __asm__ volatile("outw %0,%1" :: "a"(v), "Nd"(p)); }
static inline u8   inb(u16 p)  { u8 v;  __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline u16  inw(u16 p)  { u16 v; __asm__ volatile("inw %1,%0" : "=a"(v) : "Nd"(p)); return v; }

/* ---- lib.c ---- */
void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int   memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
int   strcmp(const char *a, const char *b);
int   strncmp(const char *a, const char *b, size_t n);
int   stricmp(const char *a, const char *b);
char *strchr(const char *s, int c);
void  strlcpy(char *d, const char *s, size_t size);
void  strupr(char *s);
u8    toup(u8 c);                       /* umi i ceska pismena v CP852 */
u8    tolow(u8 c);
bool  isdig(u8 c);
bool  wordch(u8 c);                     /* pismeno, cislice, _ */
int   parse_int(const char **s);        /* -1 = neni cislo */
int   vsnprintf(char *out, size_t size, const char *fmt, va_list ap);
int   snprintf(char *out, size_t size, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
char *fmt_num(u32 n, char *out);        /* 1234567 -> "1 234 567" */
u8    uni_to_852(u32 u);
int   utf8_char(const u8 *p, int n, u32 *u);
int   utf8_put(u8 c, char *o);

/* ---- cpu.c ---- */
typedef struct { u32 edi, esi, ebp, esp, ebx, edx, ecx, eax, num, err, eip, cs, eflags; } Regs;
typedef struct { int year, mon, day, hour, min, sec; } DateTime;
extern volatile u32 ticks;              /* 100 Hz */
void cpu_init(void);
u32  usec(void);                        /* mikrosekundy od startu (pretece po 71 min) */
void irq_enable(int line);
u32  pci_read(u32 addr);                /* sbernice << 16 | zarizeni << 11 | funkce << 8 | registr */
void pci_write(u32 addr, u32 v);
void sound(int hz, int len);            /* ton do fronty, len v setinach sekundy; 0, 0 = ticho */
int  sound_left(void);
void rtc_read(DateTime *t);
void rtc_write(const DateTime *t);
u32  mem_total_kb(void);
u32  mem_used_kb(void);
void cpu_sleep(u32 t);                  /* setiny sekundy */
void cpu_idle(void);                    /* hlt, pocita se jako necinnost */
int  cpu_load(int ago);                 /* zatizeni v % pred 'ago' sekundami (max 119) */
/* co prozradil spousteci skript (fw_cfg v QEMU): port na PC -> port a adresa tady; 0 = nic */
extern int host_port, host_guest_port;
extern u32 host_guest_ip;
void host_init(void);
void host_relaunch(void);
void power_poll(void);                   /* tlacitko na pocitaci */
void power_check(void);                  /* bylo stisknuto: ulozit a vypnout */
void acpi_init(void);
void reboot(void) __attribute__((noreturn));
void poweroff(void) __attribute__((noreturn));

/* ---- video.c ---- */
#define MAX_W 240                       /* 1920x1200 */
#define MAX_H 75
extern int scr_w, scr_h;                /* podle rozliseni; 80x25 v textovem rezimu VGA */
#define SCR_W scr_w
#define SCR_H scr_h
#define FOOT  (scr_h - 1)               /* radek paticky */
extern int term_top, term_bot;          /* okno terminalu: radky a sloupce obrazovky */
extern int term_left, term_cols;        /* term_x se pocita od term_left */
#define TERM_TOP term_top                     /* radek 0 = hlavicka, posledni = paticka */
#define TERM_BOT term_bot
#define TERM_ROWS (TERM_BOT - TERM_TOP + 1)
enum { BL_NONE, BL_HIDE, BL_SWAP, BL_DIM };     /* styly blikani znaku; DIM = svetla/tmava barva */

typedef struct { u16 cell[MAX_W * MAX_H]; u8 blink[MAX_W * MAX_H]; int cx, cy; bool cur; } Screen;

void v_init(int w, int h);
void v_redraw(void);
void v_hold(bool on);                   /* kreslit potaji; vypnuti ukaze cely snimek najednou */
volatile u32 *v_pixels(int *w, int *h, int *stride, u32 *black);
u32  v_rgb(u32 c);                      /* barva 0xRRGGBB, jak ji chce karta */
extern const char *v_kind;               /* cim se kresli */
void v_put(int x, int y, u8 ch, u8 attr, u8 blink);
int  v_text(int x, int y, const char *s, u8 attr, u8 blink);   /* vraci x za textem */
void v_fill(int x, int y, int w, int h, u8 ch, u8 attr);
void v_attr(int x, int y, int w, u8 attr);
void v_cursor(int x, int y);
void v_cursor_show(bool on);
void v_cursor_block(bool block);
void v_save(Screen *s);
void v_restore(const Screen *s);
void v_blink_tick(void);

void v_read(int x, int y, int w, int h, u16 *to);          /* kopie vyrezu obrazovky */
void v_write(int x, int y, int w, int h, const u16 *from);

#define SB_LINES 500
typedef struct { u16 line[SB_LINES][MAX_W]; int n, head; } ScrollBack;      /* odrolovane radky */
typedef struct { int x, y, top, bot, left, cols; u8 base; ScrollBack *back; } TermCtx;
void term_window(int left, int top, int cols, int bot);
void term_get(TermCtx *c);
void term_set(const TermCtx *c);
extern int  term_x, term_y;
extern u8   term_base;                  /* zakladni barva terminalu */
void term_clear(void);
void term_color(u8 attr);
void term_putc(u8 c);
void term_puts(const char *s);
void kprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void kerr(const char *fmt, ...) __attribute__((format(printf, 1, 2)));  /* vzdy na obrazovku */
void term_paging(bool on);
int  term_history(void);                /* prohlizeni historie, vraci ukoncovaci klavesu */
void term_capture(char *buf, u32 len, u32 max);
int  term_capture_end(void);            /* delka, -1 = preteklo */

/* ---- kbd.c ---- */
enum {
    KEY_UP = 0x100, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_HOME, KEY_END, KEY_PGUP, KEY_PGDN,
    KEY_INS, KEY_DEL,
    KEY_F1 = 0x120, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6, KEY_F7, KEY_F8, KEY_F9, KEY_F10,
    KEY_F11, KEY_F12,
    KEY_CLICK = 0x160, KEY_DBLCLICK, KEY_DRAG, KEY_WHEELUP, KEY_WHEELDN,     /* jen z getkey_mouse() */
    KEY_NEXTWIN = 0x140, KEY_NEXTTAB, KEY_TAB1 = 0x150,     /* Alt+T nebo Ctrl+Tab, Ctrl+mezera, Ctrl+1.. */
    K_SHIFT = 0x1000, K_CTRL = 0x2000, K_ALT = 0x4000,  /* modifikatory u specialnich klaves */
    KEY_ESC = 27, KEY_ENTER = 13, KEY_TAB = 9, KEY_BS = 8
};
#define CTRL(c) ((c) & 0x1F)
extern volatile bool kbd_break;         /* stisknuto Ctrl+C */
extern bool kbd_cz, kbd_caps;
extern volatile u32 kbd_count;
extern bool kbd_full;                   /* editor chce i Shift+Tab a Alt+sipky */
void kbd_init(void);
void kbd_irq(void);
void kbd_scan(u8 sc);                   /* jeden bajt z klavesnice, sada 1 */
int  getkey(void);                      /* kliknuti na klavesu v napovede dole plati jako jeji stisk */
int  getkey_mouse(void);                /* i udalosti mysi, misto je v mouse_x a mouse_y */
extern void (*key_wait_hook)(bool waiting);     /* program ceka na klavesnici */
bool kbd_hit(void);
bool kbd_down(int k);                    /* je klavesa prave ted drzena? KEY_*, znak, nebo K_SHIFT, K_CTRL, K_ALT */
u8   kbd_other(u8 c);
void kbd_flush(void);

/* ---- mouse.c ---- */
extern int mouse_x, mouse_y;
extern volatile u32 mouse_seen;
void mouse_init(void);
void mouse_byte(u8 v);
void mouse_move(int dx, int dy, u8 buttons, int wheel);
int  mouse_get(void);
void mouse_state(int *x, int *y, int *buttons);
void mouse_hide(void);
void mouse_draw(void);
void v_mouse(int cell);                  /* video.c: kde je ukazatel, -1 = nikde */

/* ---- pci.c ---- */
#define MAXPCI 64
typedef struct { u32 a; u16 ven, dev, cls; u8 pi; } PciDev;     /* a = adresa pro pci_read() */
extern PciDev pci[MAXPCI];
extern int npci;
void pci_init(void);
u32  pci_bar(const PciDev *d, int i);
u16  pci_port(const PciDev *d, int i);
void pci_enable(const PciDev *d);

/* ---- disk.c: vsechny disky a systemovy svazek ---- */
#define MAXDISK 16
typedef struct Disk Disk;
struct Disk {
    const char *bus;                     /* IDE, SATA, NVMe, VirtIO, SCSI, BIOS */
    char model[41];
    u32 sectors;                         /* po 512 B; 0xFFFFFFFF = 2 TB a vic */
    u32 max;                             /* sektoru v jednom prenosu */
    int (*rw)(Disk *d, u32 lba, u32 n, void *buf, bool wr);
    int (*flush)(Disk *d);
    int (*send)(Disk *d, const u8 *cdb, int clen, void *buf, u32 len, bool wr);     /* jen SCSI */
    void *p, *q;                         /* zbytek patri ovladaci */
    u32 a, b, c;
    bool ext, dirty;
};
extern Disk disks[MAXDISK], *sys_disk;
extern int  ndisks;
extern u32  sys_base, sys_kernel;        /* zacatek svazku na disku, jadro od zacatku svazku */
extern bool sys_media;                   /* bezi se z instalacniho media */
extern u32  disk_rd, disk_wr;            /* prectene a zapsane sektory */
void disk_init(void);
int  disk_io(Disk *d, u32 lba, u32 n, void *buf, bool wr);      /* 0 = OK */
int  disk_sync(Disk *d);
char *disk_size(const Disk *d, char *b, int size);
int  disk_read(u32 lba, u32 n, void *buf);           /* sektory systemoveho svazku */
int  disk_write(u32 lba, u32 n, const void *buf);
int  disk_flush(void);
/* pro ovladace */
void *dma_alloc(u32 size);
Disk *disk_new(const char *bus, int (*rw)(Disk *, u32, u32, void *, bool), int (*flush)(Disk *));
void disk_add(Disk *d, u32 sectors, u32 hi);
bool disk_wait(volatile u32 *reg, u32 mask, u32 want, u32 limit);
void ata_ident(Disk *d, const u16 *id);
void scsi_probe(const char *bus, int (*send)(Disk *, const u8 *, int, void *, u32, bool), void *ctx, int target);
void ata_init(void);
void ahci_init(void);
void nvme_init(void);
void virtio_init(void);
void lsi_init(void);
void pvscsi_init(void);

/* ---- bios.c ---- */
extern u32 bios_mem_kb;
void bios_init(void);
int  bios_disks(Disk *out, int max);
void bios_cd(int drive, u32 secs);      /* svazek z CD do pameti */
u32  bios_video(int *w, int *h, int *stride);
void bios_apm_off(void);
bool bios_shift(void);

/* ---- efi.c: start z UEFI ---- */
typedef struct { u32 magic, fb, fb_hi, w, h, stride, ram, ram_secs, rsdp, mem_kb, tsc_khz; } Efi;   /* plni boot/efi.c */
extern Efi efi;                          /* magic 0 = startovalo se z BIOSu */
void efi_init(void);
extern bool efi_ps2;                     /* je tu radic klavesnice i8042 */
void efi_tick(void);
void efi_eoi(void);
u32  efi_usec(void);
Disk *efi_ramdisk(void);                 /* svazek v pameti (efi.ram), i z CD pod BIOSem */
u32  map_device(u32 lo, u32 hi, u32 size, bool screen);     /* pamet zarizeni, i nad 4 GB; 0 = nejde */

/* ---- xhci.c ---- */
void xhci_init(void);
void xhci_tick(void);
void xhci_poll(void);

/* ---- install.c ---- */
int  install_loader(void);              /* zavadec pro UEFI na C: */
void install_mode(int w, int h);        /* rozliseni pro zavadec UEFI */
void install_run(void);
extern bool fs_frozen;                   /* kopiruje se disk, nikdo jiny nesmi zapisovat */

/* ---- update.c ---- */
void update_run(const char *from);       /* NULL = adresa ze SETTINGS */
void install_list(void);

/* ---- fat.c ---- */
enum { A_RO = 1, A_HID = 2, A_SYS = 4, A_VOL = 8, A_DIR = 16, A_ARC = 32 };
enum { E_OK, E_NOTFOUND = -20, E_NOPATH, E_EXISTS, E_BADNAME, E_FULL, E_IO, E_ISDIR, E_NOTDIR,
       E_NOTEMPTY, E_RDONLY, E_DIRFULL, E_TOOBIG, E_INUSE, E_SAME, E_INSIDE, E_ACCESS, E_NODRIVE, E_NET /* popis v net_error */ };
typedef struct { char name[13]; u8 attr, vol; u16 time, date, off; u32 clus, size, lba; } Ent;
typedef struct { int vol; u32 clus, cur, sec, lba; int off; bool end; u8 buf[512]; } Dir;
typedef struct { char letter, label[12]; bool f32; u32 total, base; Disk *d; } VolInfo;      /* letter 0 = neni; total v KB */

extern char fs_cwd[PATHMAX];
int  fs_init(void);                              /* pripoji C: */
void fs_mount_all(void);                         /* D: a dalsi z ostatnich disku */
void fs_unmount(const Disk *d);
bool fs_volume(int i, VolInfo *o);               /* i-ta jednotka od C:, false = konec */
char fs_letter(const Disk *d, u32 base);         /* 0 = neni pripojen */
bool fs_is_root(const char *abs);
int  fs_drive(const char *abs);                  /* 0 = C: */
int  fs_chdrive(char letter);
const char *fs_error(int e);
int  fs_abspath(const char *in, char *out);      /* normalizuje a overi cestu */
void path_join(char *out, const char *dir, const char *name);
void fs_relpath(const char *abs, char *out, int size);     /* vzhledem k aktualnimu adresari */
int  fs_stat(const char *path, Ent *e);
int  fs_opendir(const char *path, Dir *d);
bool fs_next(Dir *d, Ent *e);
bool is_dots(const Ent *e);
bool wild_match(const char *pat, const char *name);
int  fs_list(const char *dir, const char *pat, Ent *out, int max);  /* serazeno; pocet/chyba */
int  fs_read(const Ent *e, u32 off, void *buf, u32 len);
int  fs_write(const char *path, const void *buf, u32 len);
int  fs_append(const char *path, const void *buf, u32 len);
int  fs_delete(const char *path);
int  fs_mkdir(const char *path);
int  fs_rmdir(const char *path);
int  fs_deltree(const char *path);
int  fs_rename(const char *src, const char *dst);
int  fs_copy(const char *src, const char *dst);
int  fs_copytree(const char *src, const char *dst);
int  fs_setattr(const char *path, u8 set, u8 clr);
u32  fs_free_kb(const char *abs);                /* volne misto na jednotce */
const char *fs_size(u32 kb, char *b);            /* cislo do b, vraci jednotku */

/* ---- ui.c ---- */
typedef struct { char *b; int max, len, pos, scr; bool mask; } LineEd;
void le_init(LineEd *l, char *buf, int max);
void le_set(LineEd *l, const char *s);
bool le_key(LineEd *l, int k);
void le_draw(LineEd *l, int x, int y, int w, u8 attr);

void ui_title(const char *title, const char *flag);   /* hlavicka; flag blika */
extern int ui_bar;                                    /* radek s napovedou klaves, 0 = dole; editor ji ma nahore */
void ui_footer(const char *keys, const char *status, u8 status_attr);  /* "F1 Pomoc|F2 ..." */
void ui_status(const char *status, u8 attr);
int  ui_footer_key(int x, int y);                     /* klavesa napsana v napovede na tomhle miste, 0 = zadna */
void ui_idle(void);
bool ui_sleep(u32 t);                                 /* true = preruseno klavesou */
void ui_full(Screen *s);                              /* program pres celou obrazovku: ulozi obraz a okoli */
void ui_full_end(const Screen *s);
void ui_push(void);
void ui_pop(void);
int  ui_windows(void);                                /* otevrenych dialogu */
void ui_frame(int x, int y, int w, int h, u8 attr, const char *title, u8 title_attr, bool dbl);
void ui_border(int x, int y, int w, int h, u8 attr, bool blink);
/* zalozky "1 JMENO"; dlouhe jmeno roluje, slot = prvni z n slotu */
void ui_tabs(int slot, int x, int y, int w, const char *const *names, int n, int cur, u8 attr, u8 on);
int  ui_tab_at(int slot, int x, int y);              /* ktera zalozka je na tomhle miste, -1 = zadna */
void ui_window(int x, int y, int w, int h, u8 attr, const char *title, bool warn);
int  ui_ask(const char *title, const char *msg, const char *buttons, bool warn);  /* -1 = Esc */
void ui_msg(const char *title, const char *msg, bool warn);
int  ui_menu(const char *title, const char **items, int n, int sel);     /* -1 = Esc */
void ui_header_get(char *title, char *flag);          /* buffery 160 a 24 */
extern void (*ui_idle_hook)(void);                    /* uvodni obrazovka misto hlavicky */
bool ui_input(const char *title, const char *label, char *buf, int max);
bool ui_input_any(const char *title, const char *label, char *buf, int max);     /* smi byt prazdne */
bool ui_password(const char *title, const char *label, char *buf, int max);
/* text, ktery se do sirky w nevejde, sam roluje; kazde misto ma svuj slot */
enum { SC_TITLE, SC_LEFT, SC_RIGHT, SC_PANEL, SC_HINT, SC_ETABS, SC_TTABS = SC_ETABS + 9, SC_LINES = SC_TTABS + 5, SC_MAX = SC_LINES + MAX_H };
void ui_scroll(int slot, int x, int y, int w, const char *text, u8 attr);
void ui_slide(int slot, int x, int y, int w, const char *text, u8 attr);     /* klouze i kratky text */
void ui_scroll_clear(void);              /* zrusi vse krome titulku */

/* ---- log.c ---- */
int  sys_write(const char *path, const void *buf, u32 len);
void log_event(const char *level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
const char *log_tail(int lines);         /* poslednich N radku */
u8   log_color(const char *line);
int  log_clear(void);

/* ---- auth.c ---- */
#define NAMELEN 40                       /* v domene JMENO@FIRMA, tedy nejvys 20 + 1 + 15 znaku */
#define PASSLEN 65
typedef struct { char name[NAMELEN]; bool admin, domain; char groups[4096]; } Cred;     /* skupiny po radcich */
extern Cred cred;                        /* kdo je prihlaseny */
#define auth_user cred.name
bool auth_admin(const char *what);       /* je to spravce? jinak se na nej zepta */
void auth_drop(void);                    /* konec prav, ktera povolil spravce */
const char *auth_role(const char *name, bool admin);
bool auth_is_admin(const char *name);
#define SECRETLEN 82                     /* sul$hash */
void auth_secret(const char *pw, char *out);
bool auth_secret_ok(const char *pw, const char *secret);
bool auth_enabled(void);
void auth_login(bool lock);
void auth_list(void);
const char *auth_name(int i);            /* i-ty ucet, NULL = konec */
/* NULL = hotovo, "" = uzivatel to zrusil, jinak popis chyby */
const char *auth_add(const char *name);
const char *auth_del(const char *name);
const char *auth_passwd(const char *name);
bool auth_admin_ask(void);              /* ucet spravce pro instalaci */
int  auth_admin_store(void);
extern char auth_notice[100];            /* zprava po prihlaseni */

typedef struct { u8 *b; u32 n, max; bool load, bad; } Ses;       /* relace: zapis, nebo cteni (load) */

/* ---- perm.c: prava ke slozkam ---- */
extern const Cred *acting;               /* cimi pravy se pracuje; NULL = system */
const Cred *sys_on(void);                /* docasne prava systemu, vrati puvodni */
void sys_off(const Cred *old);
bool cred_group(const Cred *c, const char *group);
int  perm_check(const char *abs, bool write);
int  perm_tree(const char *abs);
void perm_load(void);
void perm_list(const char *abs);
const char *perm_set(const char *abs, const char *who, const char *acc);

/* ---- domain.c: Active Directory ---- */
const char *domain_name(void);           /* domena, ve ktere pocitac je, nebo NULL */
int  domain_login(const char *typed, const char *pw, Cred *out);     /* 0, -1 = spatne jmeno nebo heslo, -2 = popis v net_error */
void domain_cmd(int argc, char **argv);

/* ---- programy ---- */
void shell_run(bool safe) __attribute__((noreturn));
void shell_exec(char *line);             /* provede radek jako z terminalu */
int  shell_output(char *line, char *buf, int max);      /* totez, vystup do buf; -1 = nelze */
void shell_run_file(const char *path);   /* spusti .KS/.BAT na cele obrazovce a pocka na klavesu */
#define LINE 200
enum { RL_INPUT, RL_SHELL, RL_PANE };    /* cteni vstupu, prikazu, prikazu v editoru */
typedef struct { char b[LINE]; LineEd l; int hp, x; bool open, tab; } Line;     /* rozepsany radek */
/* 0 Ctrl+C, 1 Enter, 2 Ctrl+Z, vetsi = klavesa pro okno okolo; radek pak zustane rozepsany */
void line_init(Line *l);                 /* text zustane */
void line_open(Line *l);
int  line_edit(Line *l, int mode);
void shell_prompt(void);
int  readline(char *buf, int max);       /* vstup pro skripty */
bool shell_is_command(const char *line); /* prikaz nebo soubor, ne vyraz KalashScriptu */
bool is_runnable(const char *name);
int  script_run(const char *path, int argc, char **argv);  /* 0 = OK, >0 = radek chyby, <0 = chyba souboru */
void script_list(void);                  /* vypise vsechny funkce podle navodu */
void shell_exec_line(char *line);        /* jako shell_exec, ale uklidi Ctrl+C a strankovani */
bool script_keyword(const char *s, int len);
const char *script_builtin(int i);       /* jmena vestavenych funkci, NULL = konec */
typedef struct Repl Repl;                /* KalashScript po radcich, promenne zustavaji */
Repl *repl_new(void);                    /* NULL = dosla pamet */
void repl_free(Repl *r);
void repl_run(Repl *r, const char *src);
void repl_session(Ses *s, Repl *r);       /* promenne a funkce */
int  script_check(const char *src, char *msg, int size);    /* jen rozbor: 0, nebo radek s chybou */
bool shell_cmd_info(int i, const char **name, const char **usage, const char **desc);

/* ---- settings.c ---- */
typedef struct {
    int res_w, res_h, color;
    int net_static;
    u32 ip, mask, gw, dns;
    int web_auto, web_port, web_live, web_list;
    char web_path[PATHMAX], web_pass[PATHMAX], upd_url[PATHMAX];
    int tries, lock_secs, autolock, min_pass;
    int intel, autorun;                  /* editor: naseptavac, spustit po ulozeni */
    int boot_mode, keyb, autoexec;       /* 0 logo, 1 vypis, 2 rychle; 0 podle AUTOEXEC, 1 CZ, 2 US */
} Settings;
extern Settings cfg;
void settings_defaults(Settings *s);
int  settings_load(Settings *s);
bool settings_need_relaunch(void);
void settings_run(void);
void settings_editor(void);              /* hned ulozi volby editoru z cfg */

/* ---- boot.c ---- */
void klog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void klog_print(void);

/* ---- web.c ---- */
/* pass: otisk hesla pro nahravani (auth_secret), prazdny = jen cteni */
const char *web_start(const char *path, int port, bool live, bool dirs, const char *pass);
void web_stop(void);
bool web_running(void);
bool web_serves(const char *path);       /* zverejnuje server tenhle soubor? */
void web_status(void);
bool web_pc_url(char *b, int size);
void web_poll(void);
void web_accept(int i);

/* ---- net.c ---- */
#define NSRV 12                          /* soucasnych spojeni HTTP serveru */
extern bool net_quick;
bool net_parse_ip(const char *s, u32 *ip);
void tcp_listen(u16 port);
bool srv_open(int i);
u32  srv_peer(int i);
bool srv_eof(int i);
bool srv_done(int i);
int  srv_space(int i);
int  srv_read(int i, void *b, int max);
void srv_write(int i, const void *b, int n);
void srv_close(int i);
void srv_abort(int i);
typedef struct { u8 mac[6]; u32 ip, mask, gw, dns, expires, rx, tx; } NetInfo;
extern NetInfo net;
extern char net_error[160];
extern int  net_irq_line;
const char *net_card(void);              /* nazev karty */
bool net_init(void);
bool net_present(void);
bool net_link(void);
bool net_irq(void);
void net_poll(void);
int  net_up(bool renew);                 /* ziska adresu z DHCP, kdyz ji jeste nemame */
int  net_resolve(const char *host, u32 *ip);
int  net_srv(const char *name, char (*hosts)[80], int max);     /* servery sluzby podle priority; pocet, nebo chyba */
int  net_ping(u32 ip, u32 *us, int *ttl);
char *net_ipstr(u32 ip, char *b);
int  tcp_connect(u32 ip, u16 port);
int  tcp_send(const void *data, int len);
int  tcp_recv(void *buf, int max);
void tcp_close(void);

/* ---- nic.c a virtio.c: ovladace sitovych karet ---- */
typedef struct {
    const char *name;
    u8 *(*buf)(void);                    /* misto pro ramec, NULL = karta nestiha */
    void (*send)(u32 len);
    int  (*recv)(u8 **f);                /* delka bez CRC, 0 = nic, -1 = vadny; pak vzdy done() */
    void (*done)(void);
    bool (*link)(void);
    bool (*irq)(void);
    void (*irq_on)(void);
} Nic;
bool nic_find(Nic *n);
bool virtio_net(const PciDev *p, Nic *n);

/* ---- http.c ---- */
typedef struct HttpReq {
    const char *url, *body, *type;       /* body != NULL => POST */
    int blen;
    bool insecure;                       /* neoverovat certifikat */
    int (*sink)(struct HttpReq *q, const u8 *data, int n);  /* 0 = pokracovat */
    int received, length;                /* length -1 = neznama */
} HttpReq;
u32  rand32(void);
int  http_request(HttpReq *q);
int  http_download(const char *url, const char *path, bool insecure, bool show);

/* ---- pack.c: data ulozena za jadrem ---- */
char *pack_get(const char *name, int *len);          /* text ukonceny nulou; NULL = neni */

/* ---- session.c: obnoveni relace po startu ---- */
int  ses_int(Ses *s, int v, int lo, int hi);     /* vrati v, pri cteni ulozene cislo v mezich */
void ses_str(Ses *s, char *t, int size);
int  ses_blob(Ses *s, void *p, int n, int max);  /* delka; vic nez max = chyba */
void session_start(void);                /* po prihlaseni */
void session_idle(u32 since);            /* ulozi stav, kdyz se od 'since' nepise */
void session_now(void);
void session_hold(bool on);              /* docasne neukladat (na obrazovce je neco jineho) */
void session_push(char app);             /* spusten program K, E, M nebo S */
void session_pop(void);
bool session_available(void);
void session_offer(void);
bool session_load(void);
bool session_resuming(void);
void session_next(void);
void session_forget(const char *user);

/* ---- terms.c: zalozky terminalu ---- */
#define MAXTERM 5
typedef struct {
    bool used, ks;
    char name[33], cwd[PATHMAX], more[2048];         /* more = zacatek viceradkoveho prikazu */
    char home[PATHMAX];                              /* slozka, kterou nenastavil uzivatel */
    u8 base;
    int x, y;                                        /* kurzor vuci oknu */
    Line line;
    Repl *repl;
    u16 cell[MAX_W * MAX_H];
    ScrollBack back;
} Term;
typedef struct {
    Term t[MAXTERM];
    int n, cur, x, y, w, h, mode, slot;
    u8 ord[MAXTERM];                                 /* poradi zalozek */
    char cwd[PATHMAX];                               /* adresar okoli */
    void (*state)(int s);                            /* 0 ceka na prikaz, 1 pracuje, 2 program ceka na vstup */
    TermCtx outer;
} TermSet;
void terms_place(TermSet *s, int x, int y, int w, int h);
int  terms_new(TermSet *s, const char *name, bool ks);       /* poradi, -1 = plno, -2 = dosla pamet */
bool terms_new_ask(TermSet *s);                      /* zepta se na druh a jmeno */
bool terms_rename(TermSet *s);
void terms_close(TermSet *s);                        /* aktivni zalozka */
Term *terms_cur(TermSet *s);
bool terms_key(TermSet *s, int k);                   /* Ctrl+mezera, Ctrl+cislo */
void terms_tabs(TermSet *s, int x, int y, int w, u8 attr, u8 on);
void terms_draw(TermSet *s);
void terms_adopt(TermSet *s);                        /* prevezme, co uz na obrazovce je */
int  terms_step(TermSet *s);                         /* jeden prikaz; 0, nebo klavesa pro okno okolo */
void terms_run(TermSet *s, const char *path);        /* spusti soubor v aktivnim terminalu */
void terms_session(Ses *s, TermSet *t, int w);       /* w = sirka okna ted */
void terms_inside(TermSet *s, void (*f)(void));      /* f bezi jako prikaz z aktivniho terminalu */
void terms_sync(void);                               /* prevezme obraz terminalu, ktery je prave v praci */
void terms_cover(bool on);                           /* pres terminal se otevira program na celou obrazovku */
void terms_go(TermSet *s, const char *dir, bool force);      /* slozka aktivniho; bez force jen kdyz si ji uzivatel nezmenil */

/* ---- ksdoc.c: dokumentace vedle editoru ---- */
enum { BOOK_KS, BOOK_HTML, BOOK_CSS, BOOK_JS, BOOK_SNIP, NBOOK };
void doc_open(int book);
int  doc_book(void);
const char *doc_title(void);
void doc_draw(int x, int y, int w, int rows, bool focus);
bool doc_key(int k);
void doc_click(int r);                               /* kliknuti na radek seznamu */
bool doc_find(const char *word, int len);            /* vybere heslo podle slova */
const char *doc_example(bool script);
int  doc_lang(void);
const char *doc_name(int book, int i);               /* i-te heslo, NULL = konec */
void doc_session(Ses *s);
void shell_session(Ses *s);
int  shell_terms(void);
void web_session(Ses *s, char *lost, int size);
void kc_session(Ses *s);
void edit_session(Ses *s, char *lost, int size);
int  edit_count(void);                   /* otevrenych souboru */
extern int script_error_line;            /* posledni chyba, 0 = zadna */
extern bool script_stopped;              /* skript prerusil uzivatel (Ctrl+C) */
bool edit_run(const char *path, bool readonly);      /* true = otevreno jako zalozka uz beziciho editoru */
void kc_run(void);
bool kc_pick(const char *dir, char *path);           /* vyber souboru pro editor */
void sysmon_run(void);
void about_run(void);
