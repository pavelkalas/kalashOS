/* Sit: ovladac Intel e1000 a zasobnik ARP / IPv4 / ICMP / UDP / DHCP / DNS / TCP.
 * Adresy jsou uvnitr jako u32 v poradi hostitele. Prijem obstara net_poll(), kterou
 * vola ui_idle() i cekaci smycky; preruseni karty slouzi jen k probuzeni z hlt. */
#include "kernel.h"

char net_error[160];
NetInfo net;
static bool present;

static int fail(int e, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(net_error, sizeof net_error, fmt, ap);
    va_end(ap);
    return e;
}

static u16 g16(const u8 *p) { return p[0] << 8 | p[1]; }
static u32 g32(const u8 *p) { return (u32)g16(p) << 16 | g16(p + 2); }
static void p16(u8 *p, u16 v) { p[0] = v >> 8; p[1] = v; }
static void p32(u8 *p, u32 v) { p16(p, v >> 16); p16(p + 2, v); }

char *net_ipstr(u32 ip, char *b)
{
    snprintf(b, 16, "%u.%u.%u.%u", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255);
    return b;
}

/* ceka na dalsi udalost; false = Ctrl+C */
static bool idle(void)
{
    ui_idle();                                      /* uvnitr je net_poll() */
    if (kbd_break) { fail(E_NET, "Přerušeno klávesou Ctrl+C"); return false; }
    cpu_idle();
    return true;
}

/* ---- karta e1000 ---- */
#define NRX 64
#define NTX 16
#define BUFSZ 2048
typedef struct { u32 addr, hi; u16 len, csum; u8 status, err; u16 special; } __attribute__((packed)) RxD;
typedef struct { u32 addr, hi; u16 len; u8 cso, cmd, status, css; u16 special; } __attribute__((packed)) TxD;
static volatile RxD rxd[NRX] __attribute__((aligned(16)));
static volatile TxD txd[NTX] __attribute__((aligned(16)));
static u8 rxb[NRX][BUFSZ] __attribute__((aligned(16))), txb[NTX][BUFSZ] __attribute__((aligned(16)));
static volatile u32 *regs;
static int rxi, txi;
int net_irq_line = -1;
enum { R_CTRL = 0, R_STATUS = 8, R_ICR = 0xC0, R_IMS = 0xD0, R_IMC = 0xD8, R_RCTL = 0x100, R_TCTL = 0x400, R_TIPG = 0x410,
       R_RDBAL = 0x2800, R_RDBAH = 0x2804, R_RDLEN = 0x2808, R_RDH = 0x2810, R_RDT = 0x2818,
       R_TDBAL = 0x3800, R_TDBAH = 0x3804, R_TDLEN = 0x3808, R_TDH = 0x3810, R_TDT = 0x3818,
       R_MTA = 0x5200, R_RAL = 0x5400, R_RAH = 0x5404 };
#define REG(r) regs[(r) / 4]

void net_irq(void) { (void)REG(R_ICR); }            /* precteni potvrdi preruseni */

bool net_init(void)
{
    static const u16 ids[] = { 0x100E, 0x100F, 0x1004, 0x1008, 0x100C, 0x1015, 0x1017 };
    u32 a = 0;
    for (u32 df = 0; df < 256 && !a; df++) {        /* zarizeni a funkce na sbernici 0 */
        u32 id = pci_read(df << 8);
        if ((id & 0xFFFF) != 0x8086) continue;
        for (unsigned i = 0; i < sizeof ids / 2; i++) if (id >> 16 == ids[i]) a = df << 8;
    }
    if (!a) return false;
    u32 bar = pci_read(a + 0x10);
    if ((bar & 1) || !(bar & ~15u)) return false;
    pci_write(a + 4, (pci_read(a + 4) & 0xFFFF) | 6);       /* pamet + bus master */
    regs = (u32 *)(bar & ~15u);

    REG(R_IMC) = 0xFFFFFFFF;
    REG(R_CTRL) |= 1u << 26;                        /* reset */
    u32 t = ticks;
    while (ticks - t < 3) cpu_idle();
    REG(R_IMC) = 0xFFFFFFFF;
    (void)REG(R_ICR);
    REG(R_CTRL) = (REG(R_CTRL) | 0x60) & ~(1u << 3 | 1u << 31 | 1u << 7);   /* linka nahoru */
    u32 lo = REG(R_RAL), hi = REG(R_RAH);
    for (int i = 0; i < 6; i++) net.mac[i] = i < 4 ? lo >> i * 8 : hi >> (i - 4) * 8;
    if (!(lo | (hi & 0xFFFF))) return false;
    REG(R_RAH) = hi | 1u << 31;
    for (int i = 0; i < 128; i++) REG(R_MTA + i * 4) = 0;

    for (int i = 0; i < NRX; i++) { rxd[i].addr = (u32)rxb[i]; rxd[i].hi = 0; rxd[i].status = 0; }
    REG(R_RDBAL) = (u32)rxd; REG(R_RDBAH) = 0; REG(R_RDLEN) = sizeof rxd;
    REG(R_RDH) = 0; REG(R_RDT) = NRX - 1;
    REG(R_RCTL) = 1u << 1 | 1u << 15 | 1u << 26;    /* prijem, broadcast, bez CRC */
    for (int i = 0; i < NTX; i++) { txd[i].addr = (u32)txb[i]; txd[i].hi = 0; txd[i].status = 1; }
    REG(R_TDBAL) = (u32)txd; REG(R_TDBAH) = 0; REG(R_TDLEN) = sizeof txd;
    REG(R_TDH) = 0; REG(R_TDT) = 0;
    REG(R_TIPG) = 0x0060200A;
    REG(R_TCTL) = 1u << 1 | 1u << 3 | 0x0F << 4 | 0x40 << 12;

    int line = pci_read(a + 0x3C) & 0xFF;
    if (line > 2 && line < 16 && line != 14 && line != 15) { net_irq_line = line; irq_enable(line); REG(R_IMS) = 0xD4; }
    return present = true;
}

bool net_present(void) { return present; }
bool net_link(void) { return present && (REG(R_STATUS) & 2); }

static u8 *tx_buf(void)                             /* misto pro ramec (za hlavickou Ethernet) */
{
    u32 t = ticks;
    while (!(txd[txi].status & 1)) if (ticks - t > 20) return NULL;
    return txb[txi] + 14;
}

static void tx_send(const u8 *dst, u16 type, u32 len)
{
    u8 *f = txb[txi];
    memcpy(f, dst, 6);
    memcpy(f + 6, net.mac, 6);
    p16(f + 12, type);
    len += 14;
    if (len < 60) { memset(f + len, 0, 60 - len); len = 60; }
    txd[txi].len = len;
    txd[txi].status = 0;
    txd[txi].cmd = 0x0B;                            /* EOP | IFCS | RS */
    txi = (txi + 1) % NTX;
    __asm__ volatile("" ::: "memory");
    REG(R_TDT) = txi;
    net.tx += len;
}

/* ---- ARP ---- */
static const u8 bcast[6] = { 255, 255, 255, 255, 255, 255 };
static struct { u32 ip; u8 mac[6]; u32 when; } arp[8];

static void arp_send(int op, u32 ip, const u8 *mac)
{
    u8 *p = tx_buf();
    if (!p) return;
    p16(p, 1); p16(p + 2, 0x0800); p[4] = 6; p[5] = 4; p16(p + 6, op);
    memcpy(p + 8, net.mac, 6); p32(p + 14, net.ip);
    if (op == 1) memset(p + 18, 0, 6); else memcpy(p + 18, mac, 6);
    p32(p + 24, ip);
    tx_send(op == 1 ? bcast : mac, 0x0806, 28);
}

static void arp_learn(u32 ip, const u8 *mac)
{
    int k = 0;
    for (int i = 0; i < 8; i++) {
        if (arp[i].ip == ip) { k = i; break; }
        if (arp[i].when < arp[k].when) k = i;
    }
    arp[k].ip = ip;
    memcpy(arp[k].mac, mac, 6);
    arp[k].when = ticks;
}

static void arp_input(const u8 *p, u32 len)
{
    if (len < 28 || g16(p + 2) != 0x0800 || !net.ip || g32(p + 24) != net.ip) return;
    arp_learn(g32(p + 14), p + 8);
    if (g16(p + 6) == 1) arp_send(2, g32(p + 14), p + 8);
}

/* ---- IP ---- */
static u16 checksum(const u8 *p, u32 len, u32 sum)
{
    for (; len > 1; p += 2, len -= 2) sum += g16(p);
    if (len) sum += p[0] << 8;
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return ~sum;
}

static u32 pseudo(u32 a, u32 b, int proto, u32 len)
{
    return (a >> 16) + (a & 0xFFFF) + (b >> 16) + (b & 0xFFFF) + proto + len;
}

/* Data uz lezi v bufferu za IP hlavickou. Nezname-li MAC, jen se na ni zepta (false). */
static bool ip_send(u8 *ipb, u32 dst, int proto, u32 len)
{
    static u16 id;
    const u8 *mac = NULL;
    u32 hop = (dst & net.mask) == (net.ip & net.mask) ? dst : net.gw;
    if (dst == 0xFFFFFFFF) mac = bcast;
    for (int i = 0; i < 8 && !mac; i++) if (arp[i].ip == hop && ticks - arp[i].when < 30000) mac = arp[i].mac;
    if (!mac) { arp_send(1, hop, NULL); return false; }
    ipb[0] = 0x45; ipb[1] = 0;
    p16(ipb + 2, len + 20); p16(ipb + 4, ++id); p16(ipb + 6, 0x4000);
    ipb[8] = 64; ipb[9] = proto; p16(ipb + 10, 0);
    p32(ipb + 12, net.ip); p32(ipb + 16, dst);
    p16(ipb + 10, checksum(ipb, 20, 0));
    tx_send(mac, 0x0800, len + 20);
    return true;
}

/* ---- ICMP ---- */
static struct { u16 id, seq; volatile int state; u32 at, from; int ttl; } echo;   /* 1 = odpoved, 2 = nedostupny */

static void icmp_input(u32 src, const u8 *ipb, const u8 *p, u32 len)
{
    if (len < 8 || checksum(p, len, 0)) return;
    if (p[0] == 8 && len <= 1480) {                 /* nekdo pinga nas */
        u8 *o = tx_buf();
        if (!o) return;
        memcpy(o + 20, p, len);
        o[20] = 0;
        p16(o + 22, 0);
        p16(o + 22, checksum(o + 20, len, 0));
        ip_send(o, src, 1, len);
    } else if (p[0] == 0 && g16(p + 4) == echo.id && g16(p + 6) == echo.seq && !echo.state) {
        echo.at = usec(); echo.from = src; echo.ttl = ipb[8]; echo.state = 1;
    } else if ((p[0] == 3 || p[0] == 11) && len >= 36 && p[17] == 1 && g16(p + 32) == echo.id && g16(p + 34) == echo.seq && !echo.state) {
        echo.from = src; echo.state = 2;            /* v chybe je kus naseho paketu */
    }
}

/* ---- UDP: jeden prijimac ---- */
static struct { u16 port; u32 from; u16 from_port; volatile int len; u8 b[1500]; } udp;

static bool udp_send(u32 dst, u16 sport, u16 dport, const u8 *data, u32 len)
{
    u8 *o = tx_buf(), *u = o + 20;
    if (!o || len > 1400) return false;
    p16(u, sport); p16(u + 2, dport); p16(u + 4, len + 8); p16(u + 6, 0);
    memcpy(u + 8, data, len);
    u16 c = checksum(u, len + 8, pseudo(net.ip, dst, 17, len + 8));
    p16(u + 6, c ? c : 0xFFFF);
    return ip_send(o, dst, 17, len + 8);
}

static void udp_input(u32 src, u32 dst, const u8 *p, u32 len)
{
    if (len < 8 || g16(p + 4) < 8 || g16(p + 4) > len) return;
    len = g16(p + 4);
    if (g16(p + 6) && checksum(p, len, pseudo(src, dst, 17, len))) return;
    if (!udp.port || g16(p + 2) != udp.port || udp.len || len - 8 > sizeof udp.b) return;
    udp.from = src;
    udp.from_port = g16(p);
    memcpy(udp.b, p + 8, len - 8);
    udp.len = len - 8;
}

static void udp_listen(u16 port) { udp.port = port; udp.len = 0; }

/* ---- TCP: jedno odchozi spojeni (cl) a NSRV prichozich pro HTTP server (sv) ---- */
enum { CLOSED, SYN_SENT, SYN_RCVD, ESTAB, RESET };
#define RXBUF 65536
#define TXBUF 16384
#define SRXBUF 4096
typedef struct {
    int state;
    u32 rip, una, nxt, wnd, rcv;
    u16 lport, rport;
    int mss, rhead, rcount, tlen;
    bool peer_fin, fin, fin_sent, starved;
    u32 timer, rto;
    int tries, rcap;
    u32 born;
    bool got;                                       /* uz prisla nejaka data */
    u8 *rx, *tx;
} Conn;
static u8 cl_rx[RXBUF], cl_tx[TXBUF], sv_rx[NSRV][SRXBUF], sv_tx[NSRV][TXBUF];
static Conn cl, sv[NSRV];
static u16 listen_port;

static void conn_init(Conn *c, u32 rip, u16 lport, u16 rport)
{
    int i = c - sv;
    memset(c, 0, sizeof *c);
    c->rx = c == &cl ? cl_rx : sv_rx[i];
    c->tx = c == &cl ? cl_tx : sv_tx[i];
    c->rcap = c == &cl ? RXBUF : SRXBUF;
    c->rip = rip; c->lport = lport; c->rport = rport;
    c->una = rand32();
    c->nxt = c->una + 1;
    c->mss = 536;
    c->rto = 30;                                    /* prvni pokus casto jen zjisti MAC */
    c->timer = c->born = ticks;
}

static void tcp_seg(u32 rip, u16 lport, u16 rport, u32 seq, u32 ack, int flags, int wnd, const u8 *data, u32 len)
{
    u8 *o = tx_buf(), *t = o + 20;
    if (!o) return;
    int hl = flags & 2 ? 24 : 20;
    p16(t, lport); p16(t + 2, rport); p32(t + 4, seq); p32(t + 8, ack);
    t[12] = hl / 4 << 4; t[13] = flags; p16(t + 14, wnd); p32(t + 16, 0);
    if (flags & 2) { t[20] = 2; t[21] = 4; p16(t + 22, 1460); }
    memcpy(t + hl, data, len);
    p16(t + 16, checksum(t, hl + len, pseudo(net.ip, rip, 6, hl + len)));
    ip_send(o, rip, 6, hl + len);
}

static void tcp_out(Conn *c, int flags, u32 seq, const u8 *d, u32 len)
{
    int w = c->rcap - c->rcount;
    if (w > 65535) w = 65535;
    c->starved = w < 2 * 1460;
    tcp_seg(c->rip, c->lport, c->rport, seq, flags & 16 ? c->rcv : 0, flags, w, d, len);
}

static void tcp_push(Conn *c)                          /* poslat, co se vejde do okna */
{
    if (c->state != ESTAB) return;
    for (;;) {
        int sent = c->nxt - c->una, left = c->tlen - sent, room = (int)c->wnd - sent, n = left;
        if (sent > c->tlen) return;                 /* FIN uz odesel */
        if (n > room) n = room;
        if (n > c->mss) n = c->mss;
        if (n > 0) {
            if (!sent) c->timer = ticks;
            tcp_out(c, 16 | 8, c->nxt, c->tx + sent, n);
            c->nxt += n;
            continue;
        }
        if (!left && c->fin && !c->fin_sent) {
            tcp_out(c, 16 | 1, c->nxt++, NULL, 0);
            c->fin_sent = true;
            c->timer = ticks;
        }
        return;
    }
}

static void tcp_timer(Conn *c)
{
    if (c->state == CLOSED || c->state == RESET) return;
    bool pending = c->state != ESTAB || c->nxt != c->una || c->tlen > 0;
    if (!pending || ticks - c->timer < c->rto) return;
    if (++c->tries > 7) { c->state = RESET; return; }
    c->timer = ticks;
    if (c->rto < 1000) c->rto *= 2;
    if (c->state != ESTAB) { tcp_out(c, c->state == SYN_SENT ? 2 : 18, c->una, NULL, 0); return; }
    if (!c->wnd && c->tlen) { tcp_out(c, 16, c->una, c->tx, 1); if (c->nxt == c->una) c->nxt++; return; }   /* sonda */
    c->nxt = c->una;                                /* znovu od nepotvrzeneho */
    c->fin_sent = false;
    tcp_push(c);
}

static void read_mss(Conn *c, const u8 *p, u32 hl)
{
    for (u32 i = 20; i + 1 < hl && p[i];) {
        if (p[i] == 1) { i++; continue; }
        if (p[i + 1] < 2) break;
        if (p[i] == 2 && p[i + 1] == 4 && i + 4 <= hl) c->mss = g16(p + i + 2);
        i += p[i + 1];
    }
    if (c->mss > 1460) c->mss = 1460;
    if (c->mss < 64) c->mss = 64;
}

static Conn *find_conn(u32 rip, u16 lport, u16 rport)
{
    for (int i = -1; i < NSRV; i++) {
        Conn *c = i < 0 ? &cl : &sv[i];
        if (c->state != CLOSED && c->state != RESET && c->rip == rip && c->rport == rport && c->lport == lport) return c;
    }
    return NULL;
}

/* nove prichozi spojeni; prohlizece si otviraji i spojeni do zasoby, ta pripadne ustoupi */
static void tcp_accept(u32 src, const u8 *p, u32 hl)
{
    int k = -1;
    for (int i = 0; i < NSRV && k < 0; i++) if (sv[i].state == CLOSED || sv[i].state == RESET) k = i;
    for (int i = 0; i < NSRV && k < 0; i++) if (!sv[i].got && ticks - sv[i].born > 100) { srv_abort(i); k = i; }
    if (k < 0) return;                              /* klient to za chvili zkusi znovu */
    Conn *c = &sv[k];
    conn_init(c, src, g16(p + 2), g16(p));
    read_mss(c, p, hl);
    c->rcv = g32(p + 4) + 1;
    c->state = SYN_RCVD;
    web_accept(k);
    tcp_out(c, 18, c->una, NULL, 0);
}

static void tcp_input(u32 src, u32 dst, const u8 *p, u32 len)
{
    if (len < 20 || checksum(p, len, pseudo(src, dst, 6, len))) return;
    u32 seq = g32(p + 4), ack = g32(p + 8), hl = (p[12] >> 4) * 4;
    int fl = p[13];
    if (hl < 20 || hl > len) return;
    const u8 *d = p + hl;
    int n = len - hl;
    Conn *c = find_conn(src, g16(p + 2), g16(p));
    if (!c && listen_port && g16(p + 2) == listen_port && (fl & 0x17) == 2) { tcp_accept(src, p, hl); return; }
    if (!c) {
        if (!(fl & 4)) tcp_seg(src, g16(p + 2), g16(p), fl & 16 ? ack : 0, seq + n + (fl & 1) + (fl >> 1 & 1), fl & 16 ? 4 : 20, 0, NULL, 0);
        return;
    }
    if (c->state == SYN_SENT) {
        if ((fl & 16) && ack != c->una + 1) return;
        if (fl & 4) { if (fl & 16) c->state = RESET; return; }
        if ((fl & 18) != 18) return;
        read_mss(c, p, hl);
        c->una = c->nxt = ack;
        c->rcv = seq + 1;
        c->wnd = g16(p + 14);
        c->state = ESTAB;
        c->tries = 0;
        c->rto = 50;
        tcp_out(c, 16, c->nxt, NULL, 0);
        return;
    }
    if (c->state == SYN_RCVD) {
        if (fl & 4) { c->state = CLOSED; return; }
        if ((fl & 18) == 2) { tcp_out(c, 18, c->una, NULL, 0); return; }     /* nase odpoved se ztratila */
        if (!(fl & 16) || ack != c->una + 1) return;
        c->una = c->nxt = ack;
        c->state = ESTAB;
        c->tries = 0;
        c->rto = 50;
        c->timer = ticks;
    }
    if (fl & 4) { if (seq - c->rcv < (u32)c->rcap) c->state = RESET; return; }
    if (fl & 16) {
        u32 acked = ack - c->una;
        if (acked && acked <= c->nxt - c->una) {
            int k = acked < (u32)c->tlen ? (int)acked : c->tlen;    /* zbytek je FIN */
            memmove(c->tx, c->tx + k, c->tlen - k);
            c->tlen -= k;
            c->una = ack;
            c->timer = ticks;
            c->tries = 0;
            c->rto = 50;
        }
        c->wnd = g16(p + 14);
    }
    if (n || (fl & 1)) {
        c->got = true;
        int skip = c->rcv - seq;                    /* kolik z toho uz mame */
        if (skip >= 0 && skip <= n && !c->peer_fin) {
            int k = n - skip, room = c->rcap - c->rcount;
            bool all = k <= room;
            if (!all) k = room;
            for (int i = 0; i < k; i++) c->rx[(c->rhead + c->rcount + i) % c->rcap] = d[skip + i];
            c->rcount += k;
            c->rcv += k;
            if ((fl & 1) && all) { c->rcv++; c->peer_fin = true; }
        }
        tcp_out(c, 16, c->nxt, NULL, 0);               /* mimo poradi: zopakovat ACK, posle se znovu */
    }
    tcp_push(c);
}

static int conn_read(Conn *c, void *buf, int max)
{
    int n = c->rcount < max ? c->rcount : max, first = c->rcap - c->rhead;
    if (first > n) first = n;
    memcpy(buf, c->rx + c->rhead, first);
    memcpy((u8 *)buf + first, c->rx, n - first);
    c->rhead = (c->rhead + n) % c->rcap;
    c->rcount -= n;
    if (c->starved && c->rcap - c->rcount >= c->rcap / 2 && c->state == ESTAB) tcp_out(c, 16, c->nxt, NULL, 0);  /* okno zase otevreno */
    return n;
}

int tcp_connect(u32 ip, u16 port)
{
    char b[16];
    Conn *c = &cl;
    conn_init(c, ip, 49152 + rand32() % 16000, port);
    c->state = SYN_SENT;
    tcp_out(c, 2, c->una, NULL, 0);
    while (c->state == SYN_SENT) if (!idle()) { c->state = CLOSED; return E_NET; }
    if (c->state == ESTAB) return E_OK;
    return fail(E_NET, c->tries > 7 ? "Server %s neodpovídá (port %u)" : "Server %s odmítl spojení (port %u)", net_ipstr(ip, b), port);
}

int tcp_send(const void *data, int len)
{
    Conn *c = &cl;
    const u8 *p = data;
    for (int done = 0; done < len;) {
        if (c->state != ESTAB) return fail(E_NET, "Spojení bylo přerušeno");
        int n = TXBUF - c->tlen;
        if (n > len - done) n = len - done;
        if (n) { memcpy(c->tx + c->tlen, p + done, n); c->tlen += n; done += n; tcp_push(c); }
        else if (!idle()) return E_NET;
    }
    return len;
}

int tcp_recv(void *buf, int max)                    /* 0 = protistrana skoncila */
{
    Conn *c = &cl;
    u32 t = ticks;
    while (!c->rcount) {
        if (c->peer_fin) return 0;
        if (c->state != ESTAB) return fail(E_NET, "Spojení bylo přerušeno");
        if (ticks - t > 3000) return fail(E_NET, "Server přestal odpovídat (30 s)");
        if (!idle()) return E_NET;
    }
    return conn_read(c, buf, max);
}

void tcp_close(void)
{
    Conn *c = &cl;
    if (c->state == ESTAB) {
        u32 t = ticks;
        c->fin = true;
        tcp_push(c);
        while (c->state == ESTAB && !(c->fin_sent && c->una == c->nxt) && ticks - t < 100) { ui_idle(); cpu_idle(); }
        if (c->state == ESTAB && !c->peer_fin) tcp_out(c, 16 | 4, c->nxt, NULL, 0);    /* zbytek uz nechceme */
    }
    c->state = CLOSED;
}

/* ---- strana serveru: nic z toho neceka ---- */
void tcp_listen(u16 port)
{
    listen_port = port;
    for (int i = 0; i < NSRV; i++) srv_abort(i);
}

bool srv_open(int i)  { return sv[i].state == ESTAB || sv[i].state == SYN_RCVD; }
int  srv_space(int i) { return sv[i].state == ESTAB && !sv[i].fin ? TXBUF - sv[i].tlen : 0; }
int  srv_read(int i, void *b, int max) { return sv[i].rcount ? conn_read(&sv[i], b, max) : 0; }
bool srv_eof(int i)   { return sv[i].peer_fin && !sv[i].rcount; }

void srv_write(int i, const void *b, int n)         /* n <= srv_space() */
{
    memcpy(sv[i].tx + sv[i].tlen, b, n);
    sv[i].tlen += n;
    tcp_push(&sv[i]);
}

void srv_close(int i) { sv[i].fin = true; tcp_push(&sv[i]); }

bool srv_done(int i)                                /* po srv_close: vse odeslano a potvrzeno */
{
    Conn *c = &sv[i];
    if (c->state != ESTAB) return true;
    return c->fin_sent && c->una == c->nxt && c->peer_fin;
}

void srv_abort(int i)
{
    if (sv[i].state == ESTAB && !(sv[i].fin_sent && sv[i].una == sv[i].nxt && sv[i].peer_fin)) tcp_out(&sv[i], 16 | 4, sv[i].nxt, NULL, 0);
    sv[i].state = CLOSED;
}

/* ---- prijem ---- */
static void ip_input(const u8 *f, const u8 *p, u32 len)
{
    if (len < 20 || p[0] >> 4 != 4) return;
    u32 hl = (p[0] & 15) * 4, tot = g16(p + 2), src = g32(p + 12), dst = g32(p + 16);
    if (hl < 20 || tot < hl || tot > len || checksum(p, hl, 0) || (g16(p + 6) & 0x3FFF)) return;    /* fragmenty ne */
    if (net.ip && dst != net.ip && dst != 0xFFFFFFFF) return;
    if (net.ip && (src & net.mask) == (net.ip & net.mask)) arp_learn(src, f + 6);
    p += hl;
    tot -= hl;
    if (p[-(int)hl + 9] == 1) icmp_input(src, p - hl, p, tot);
    else if (p[-(int)hl + 9] == 17) udp_input(src, dst, p, tot);
    else if (p[-(int)hl + 9] == 6) tcp_input(src, dst, p, tot);
}

void net_poll(void)
{
    static bool busy;
    if (!present || busy) return;
    busy = true;
    for (int i = 0; i < NRX && (rxd[rxi].status & 1); i++) {
        u32 len = rxd[rxi].len;
        const u8 *f = rxb[rxi];
        if ((rxd[rxi].status & 2) && !rxd[rxi].err && len >= 14 && len <= BUFSZ) {
            net.rx += len;
            if (g16(f + 12) == 0x0806) arp_input(f + 14, len - 14);
            else if (g16(f + 12) == 0x0800) ip_input(f, f + 14, len - 14);
        }
        rxd[rxi].status = 0;
        REG(R_RDT) = rxi;
        rxi = (rxi + 1) % NRX;
    }
    tcp_timer(&cl);
    for (int i = 0; i < NSRV; i++) tcp_timer(&sv[i]);
    web_poll();
    busy = false;
}

/* ---- DHCP ---- */
static int dhcp_wait(u32 xid, int type, u8 *opt_out, u32 *yip)
{
    u32 t = ticks;
    while (ticks - t < 200) {
        if (!idle()) return E_NET;
        if (!udp.len) continue;
        const u8 *b = udp.b;
        int len = udp.len, got = 0;
        if (len > 240 && b[0] == 2 && g32(b + 4) == xid && !memcmp(b + 28, net.mac, 6) && g32(b + 236) == 0x63825363) {
            memset(opt_out, 0, 24);                 /* maska, brana, DNS, najem, server */
            for (int i = 240; i + 1 < len && b[i] != 255;) {
                if (!b[i]) { i++; continue; }
                int o = b[i], l = b[i + 1];
                if (i + 2 + l > len) break;
                if (o == 53 && l) got = b[i + 2];
                int slot = o == 1 ? 0 : o == 3 ? 1 : o == 6 ? 2 : o == 51 ? 3 : o == 54 ? 4 : -1;
                if (slot >= 0 && l >= 4) memcpy(opt_out + slot * 4, b + i + 2, 4);
                i += 2 + l;
            }
            *yip = g32(b + 16);
        }
        udp.len = 0;
        if (got == type) return E_OK;
        if (got == 6) return 1;                     /* NAK */
    }
    return 1;
}

bool net_quick;                                     /* pri startu neztracet cas opakovanim */

static int dhcp(void)
{
    u8 m[300], opt[24];
    u32 yip = 0;
    net.ip = net.mask = net.gw = net.dns = 0;
    for (int tries = 0; tries < (net_quick ? 1 : 4); tries++) {
        u32 xid = rand32();
        int r = 0;
        for (int phase = 0; phase < 2; phase++) {
            memset(m, 0, sizeof m);
            m[0] = 1; m[1] = 1; m[2] = 6;
            p32(m + 4, xid);
            m[10] = 0x80;                           /* odpoved broadcastem */
            memcpy(m + 28, net.mac, 6);
            p32(m + 236, 0x63825363);
            u8 *o = m + 240;
            *o++ = 53; *o++ = 1; *o++ = phase ? 3 : 1;
            if (phase) {
                *o++ = 50; *o++ = 4; p32(o, yip); o += 4;
                *o++ = 54; *o++ = 4; memcpy(o, opt + 16, 4); o += 4;
            }
            *o++ = 55; *o++ = 3; *o++ = 1; *o++ = 3; *o++ = 6;
            *o = 255;
            udp_listen(68);
            udp_send(0xFFFFFFFF, 68, 67, m, sizeof m);
            r = dhcp_wait(xid, phase ? 5 : 2, opt, &yip);
            if (r) break;
        }
        udp_listen(0);
        if (r < 0) return r;
        if (r) continue;
        net.ip = yip;
        net.mask = g32(opt);
        net.gw = g32(opt + 4);
        net.dns = g32(opt + 8);
        u32 lease = g32(opt + 12);
        net.expires = ticks + (lease > 4000000 ? 4000000 : lease) * 50;     /* obnovit v polovine */
        char b[16];
        log_event("INFO", "síť: přidělena adresa %s", net_ipstr(net.ip, b));
        return E_OK;
    }
    return fail(E_NET, "Server DHCP neodpovídá");
}

int net_up(bool renew)
{
    if (!present) return fail(E_NET, "Síťová karta nenalezena (podporována je Intel e1000)");
    if (!net_link()) return fail(E_NET, "Síťový kabel není připojen");
    if (cfg.net_static) {
        bool first = !net.ip;
        net.ip = cfg.ip; net.mask = cfg.mask; net.gw = cfg.gw; net.dns = cfg.dns;
        if (first) arp_send(1, net.ip, NULL);       /* ohlasit se siti */
        return E_OK;
    }
    if (net.ip && !renew && (int)(ticks - net.expires) < 0) return E_OK;
    return dhcp();
}

/* ---- DNS ---- */
bool net_parse_ip(const char *s, u32 *ip)
{
    u32 r = 0;
    for (int i = 0; i < 4; i++) {
        int v = parse_int(&s);
        if (v < 0 || v > 255 || *s != (i < 3 ? '.' : 0)) return false;
        s++;
        r = r << 8 | v;
    }
    *ip = r;
    return true;
}

static int skip_name(const u8 *b, int i, int len)
{
    while (i < len) {
        if (!b[i]) return i + 1;
        if (b[i] >= 0xC0) return i + 2;
        i += b[i] + 1;
    }
    return len;
}

int net_resolve(const char *host, u32 *ip)
{
    static struct { char name[80]; u32 ip, when; } cache[8];
    static int slot;
    u8 q[300];
    if (net_parse_ip(host, ip)) return net_up(false);
    int r = net_up(false), n = 12;
    if (r) return r;
    if (!strlen(host) || strlen(host) > 250) return fail(E_NET, "Neplatné jméno serveru");
    for (int i = 0; i < 8; i++)
        if (cache[i].when && !stricmp(cache[i].name, host) && ticks - cache[i].when < 30000) { *ip = cache[i].ip; return E_OK; }
    if (!net.dns) return fail(E_NET, "Síť nemá server DNS");

    memset(q, 0, sizeof q);
    q[2] = 1; q[5] = 1;                             /* rekurze, jedna otazka */
    for (const char *p = host; *p;) {
        int l = 0;
        while (p[l] && p[l] != '.') l++;
        if (!l || l > 63) return fail(E_NET, "Neplatné jméno serveru: %s", host);
        q[n++] = l;
        memcpy(q + n, p, l);
        n += l;
        p += l;
        if (*p == '.') p++;
    }
    n++;
    q[n + 1] = 1; q[n + 3] = 1;                     /* typ A, trida IN */
    n += 4;
    for (int tries = 0; tries < 8; tries++) {
        u16 id = rand32(), port = 49152 + rand32() % 16000;
        p16(q, id);
        udp_listen(port);
        bool sent = udp_send(net.dns, port, 53, q, n);
        u32 t = ticks;
        while (ticks - t < (sent ? 200u : 20u)) {   /* neodeslano = teprve se zjistuje MAC */
            if (!idle()) { udp_listen(0); return E_NET; }
            if (!udp.len) continue;
            const u8 *b = udp.b;
            int len = udp.len;
            if (len < n || udp.from != net.dns || udp.from_port != 53 || g16(b) != id || !(b[2] & 0x80) || memcmp(b + 12, q + 12, n - 12)) {
                udp.len = 0;
                continue;
            }
            udp_listen(0);
            int i = n, rc = b[3] & 15;
            for (int a = g16(b + 6); a > 0; a--) {
                i = skip_name(b, i, len);
                if (i + 10 > len) break;
                int type = g16(b + i), l = g16(b + i + 8);
                if (type == 1 && l == 4 && i + 14 <= len) {
                    *ip = g32(b + i + 10);
                    strlcpy(cache[slot].name, host, sizeof cache[0].name);
                    cache[slot].ip = *ip;
                    cache[slot].when = strlen(host) < sizeof cache[0].name ? ticks : 0;
                    slot = (slot + 1) % 8;
                    return E_OK;
                }
                i += 10 + l;
            }
            return fail(E_NET, rc == 3 || !rc ? "Server %s neexistuje" : "DNS nezná %s", host);
        }
    }
    udp_listen(0);
    return fail(E_NET, "Server DNS neodpovídá");
}

/* ---- ping ---- */
int net_ping(u32 ip, u32 *us, int *ttl)
{
    static u16 seq;
    char b[16];
    if (ip == net.ip || ip >> 24 == 127) { *us = 0; *ttl = 64; return E_OK; }
    echo.id = 0x4B4F;
    echo.seq = ++seq;
    echo.state = 0;
    u32 t = ticks, start = 0;
    bool sent = false;
    while (ticks - t < 200) {
        if (!sent) {
            u8 *o = tx_buf(), *p = o + 20;
            if (o) {
                memset(p, 0, 8);
                p[0] = 8;
                p16(p + 4, echo.id);
                p16(p + 6, echo.seq);
                for (int i = 0; i < 32; i++) p[8 + i] = 'a' + i % 23;
                p16(p + 2, checksum(p, 40, 0));
                start = usec();
                sent = ip_send(o, ip, 1, 40);
            }
        }
        if (!idle()) return E_NET;
        if (echo.state == 1) { *us = echo.at - start; *ttl = echo.ttl; return E_OK; }
        if (echo.state == 2) return fail(E_NET, "Cíl je nedostupný (hlásí %s)", net_ipstr(echo.from, b));
    }
    return fail(E_NET, "Vypršel časový limit žádosti");
}
