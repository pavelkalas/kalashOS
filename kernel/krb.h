/* Kerberos 5 a LDAP pro Active Directory (krb.c), pouziva je domain.c */
#pragma once
#include "kernel.h"

typedef struct { int type, len; u8 k[32]; } Key;        /* 18 = AES-256, 17 = AES-128 */
typedef struct {
    Key key, own;                       /* klic relace a u prihlaseni i klic z hesla */
    char realm[80], client[80];
    char salt[200];                     /* sul a pocet kol, jak je poslal radic */
    int slen, tlen;
    u32 iter;
    u8 ticket[24576];
} Ticket;

typedef struct { u8 *b; int p, size; bool bad; } W;     /* DER se sklada od konce, delky jsou pak zname */
typedef struct { const u8 *p, *end; } R;

void w_start(W *w, u8 *b, int size);
void w_raw(W *w, const void *d, int n);
void w_wrap(W *w, int tag, int mark);   /* obali vse zapsane od znacky (w->p) */
void w_tlv(W *w, int tag, const void *d, int n);
void w_text(W *w, int tag, const char *s);
void w_num(W *w, int tag, u32 v);
bool r_next(R *r, int *tag, R *in);
bool r_get(R r, int tag, R *in);        /* prvni polozka s timhle tagem */
u32  r_num(R r);
void r_str(R r, char *out, int size);

/* 0 = OK, E_NET = sit nebo protokol (popis v net_error), kladne = kod chyby od radice (popis taky) */
enum { KRB_UNKNOWN = 6, KRB_POLICY = 12, KRB_REVOKED = 18, KRB_EXPIRED = 23, KRB_BADPASS = 24, KRB_PREAUTH = 25, KRB_SKEW = 37 };
int  krb_login(u32 dc, const char *realm, const char *user, const char *pw, Ticket *t);     /* pw v UTF-8 */
int  krb_service(u32 dc, const Ticket *tgt, const char *service, const char *host, Ticket *t);
/* rozsifruje listek klicem sluzby (tgt sluzby zna sul); vrati PAC, NULL = podvrzeny nebo vadny */
const u8 *krb_open(const Ticket *t, const Ticket *own, const char *pw, char *client, int size, int *len);

/* jedno spojeni se serverem LDAP, podepsane a sifrovane */
int  ldap_open(u32 dc, const Ticket *service);
void ldap_close(void);
W   *ldap_new(int *mark);               /* zacatek zpravy; telo se pise od konce */
int  ldap_call(W *w, int op, int mark);  /* odesle a vrati vysledek (resultCode); popis v net_error */
void ldap_eq(W *w, const char *attr, const void *v, int n);     /* podminka attr=v */
/* podminku uz ma w v sobe od znacky; each dostane DN a atributy kazde polozky */
int  ldap_search(W *w, int mark, const char *base, int scope, const char *const *attrs, void (*each)(const char *dn, R attrs));
bool ldap_attr(R attrs, const char *name, R *vals);       /* hodnoty atributu, cte se pak r_next() */
const char *krb_utf8(const char *s, char *out, int size);
void krb_852(R r, char *out, int size);
