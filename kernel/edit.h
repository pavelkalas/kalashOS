/* Editor: spolecne casti (edit.c, lang.c, intel.c, menu.c) */
#pragma once
#include "kernel.h"

#define TMAX (512 * 1024)               /* nejvetsi soubor */

/* ---- lang.c: jazyky ---- */
enum { L_TEXT, L_HTML, L_CSS, L_JS, L_KS };
enum { K_TEXT, K_PUNCT, K_COMMENT, K_STR, K_NUM, K_KEY, K_FUNC, K_TAG, K_ATTR, K_PROP, K_VAL, K_IDENT };    /* druhy useku */
enum { H_TEXT, H_COMMENT, H_NAME, H_TAG, H_VAL, H_QUOT };               /* stav v HTML */
enum { C_START, C_COMMENT, C_SEL, C_PROP, C_VAL };                      /* v CSS */
enum { J_CODE, J_COMMENT, J_TMPL };                                     /* v JS */
typedef struct {
    u8 lang, in;                        /* jazyk (i uvnitr <style> a <script>) a stav */
    u8 embed, pend, close, quote, back, depth, paren;
    int name, nlen, attr, alen;         /* posledni znacka nebo vlastnost, posledni atribut */
} Lx;
int  lang_of(const char *path);
const char *lang_name(int lang);
int  lx_next(Lx *s, const char *t, int len, int p, int *kind);      /* konec useku; neprekroci konec radku */
u8   lx_color(int kind);                /* na modrem pozadi */
int  lang_check(const char *t, int len, int lang, char *msg, int size);     /* misto chyby, -1 = v poradku */
int  lang_format(const char *t, int len, int lang, char *out, int max);     /* nova delka, -1 = nevejde se */
int  lang_expand(const char *abbr, int n, int lang, char *out, int max, int *cur);  /* Emmet; 0 = neni zkratka */
bool lang_void(const char *tag, int n); /* <br> a dalsi bez koncove znacky */
bool lang_flag(const char *attr);       /* atribut bez hodnoty, napr. required */
bool same_ci(const char *a, int n, const char *b);

/* ---- edit.c: otevrene dokumenty ---- */
#define MAXDOC 9
#define ULOG (384 * 1024)
typedef struct {
    bool used, dirty, ovr, ro, crlf;
    int lang, len, cur, anchor, top, left, want;
    char path[PATHMAX], name[33];
    int lpos;                           /* zacatek radku, pro ktery plati lx */
    Lx lx;
    int uend, upos, usaved, ugroup;     /* zaznam zmen: konec, kde jsme, stav na disku */
    bool typing;
    char t[TMAX + 1];
    u8 ulog[ULOG];
} Doc;
extern Doc *D;                          /* aktivni */
Doc *doc_at(int i);                     /* i-ta zalozka, NULL = konec */
int  bol(int p);
int  eol(int p);
bool doc_put(int a, int b, const char *s, int n);       /* nahradi text a..b, kurzor za nej */
Lx   doc_lx(int p, int *start);         /* stav tesne pred usekem, ve kterem lezi p */

/* ---- intel.c: naseptavac ---- */
int  words_lists(void);                 /* nacte slovniky, vrati jejich pocet */
const char *words_title(int list);
int  words_count(int list);
const char *words_get(int list, int i);
u8   fold(u8 c);                        /* male pismeno bez diakritiky */
void intel_update(void);                /* po uprave textu pripravi navrhy */
void intel_hide(void);
bool intel_active(void);
void intel_move(int d);
void intel_accept(void);
void intel_draw(int x, int y, int left, int top, int right, int bottom);    /* kurzor a okno textu */
bool intel_typed(int c);                /* uvozovky, zavorky, znacky, odsazeni; true = zapsano */

/* ---- menu.c: panel vpravo ---- */
enum { A_NONE, A_EDITOR, A_CLOSE, A_WORD, A_EXAMPLE, A_NEWED, A_NEWTERM, A_OPEN, A_RENAME, A_CLOSETAB,
       A_INTEL, A_AUTORUN, A_CHECK, A_FORMAT, A_COMMENT, A_EXPAND, A_REPLACE, A_GOTO, A_PREVIEW };
void panel_menu(void);                  /* ukazat nabidku */
void panel_doc(int book);
bool panel_is_menu(void);
const char *panel_title(void);
const char *panel_hint(void);
void panel_draw(int x, int y, int w, int h, bool focus);
int  panel_key(int k);                  /* co ma editor udelat */
int  panel_mouse(int k, int r);         /* totez pro mys, r = radek v panelu */
const char *panel_word(void);
void panel_session(Ses *s);
