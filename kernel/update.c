/* Aktualizace (UPDATE): balicek s novym jadrem, slovniky a bootsektorem ze site nebo ze souboru.
 * Zapise se, jen kdyz ho podepsal klic, jehoz verejna cast je v updkey.inc (tools/mkupd.sh).
 * Soubory na C: zustanou, zavadec pro UEFI si po startu vymeni nove jadro samo. */
#include "kernel.h"
#include "bearssl.h"
#include "updkey.inc"

#define KMAX 896                                    /* sektoru, viz tools/mkimg.sh */
#define PMAX 1024
#define HEAD 544                                    /* "KALASHUP", verze[16], delka jadra, delka slovniku, bootsektor */
#define TAIL 80                                     /* delka podpisu a podpis ECDSA P-256 (DER) */
static u8 pkg[HEAD + (KMAX + PMAX) * 512 + TAIL + 1], old[(KMAX + PMAX) * 512];
static u32 have;

static u32 rd32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }

static int sink(HttpReq *q, const u8 *b, int n)
{
    if (have + n >= sizeof pkg) { snprintf(net_error, sizeof net_error, "To není balíček s aktualizací (je moc velký)"); return E_NET; }
    memcpy(pkg + have, b, n);
    have += n;
    if (q->length > 0) {
        char s[40];
        snprintf(s, sizeof s, " Stahuji... %d %%  ", (int)(have / 1024 * 100 / (q->length / 1024 + 1)));
        v_text(term_left, term_y, s, (term_base & 0xF0) | 0x0A, BL_NONE);
    }
    return 0;
}

static int version(const char *s)                   /* "4.12" -> 4012 */
{
    int a = parse_int(&s), b = *s == '.' ? s++, parse_int(&s) : 0;
    return a * 1000 + b;
}

static const char *check(void)
{
    static const br_ec_public_key key = { BR_EC_secp256r1, (u8 *)update_key, sizeof update_key };
    if (have < HEAD + TAIL + 512 || memcmp(pkg, "KALASHUP", 8)) return "To není balíček s aktualizací.";
    u32 body = have - TAIL, k = rd32(pkg + 24), p = rd32(pkg + 28);
    if (k > KMAX * 512 || p > PMAX * 512 || HEAD + k + p != body || pkg[23]) return "Balíček s aktualizací je poškozený.";
    u8 h[32];
    br_sha256_context c;
    br_sha256_init(&c);
    br_sha256_update(&c, pkg, body);
    br_sha256_out(&c, h);
    const u8 *sig = pkg + body;
    if (sig[0] >= TAIL || !br_ecdsa_i31_vrfy_asn1(&br_ec_p256_m31, h, 32, &key, sig + 1, sig[0]))
        return "Balíček nemá platný podpis, nenainstaluje se.";
    return NULL;
}

static bool put(u32 lba, const u8 *p, u32 n)        /* i s kontrolou, co je na disku doopravdy */
{
    static u8 back[128 * 512];
    for (; n; ) {
        u32 k = n > 128 ? 128 : n;
        if (disk_write(lba, k, p) || disk_flush() || disk_read(lba, k, back) || memcmp(back, p, k * 512)) return false;
        lba += k; p += k * 512; n -= k;
    }
    return true;
}

void update_run(const char *from)
{
    char msg[200];
    if (!sys_disk || sys_media || efi.ram) { kerr("Systém běží z instalačního média, aktualizovat jde jen nainstalovaný.\n"); return; }
    if (!from) from = cfg.upd_url;
    have = 0;
    if (!strncmp(from, "http://", 7) || !strncmp(from, "https://", 8)) {
        HttpReq q = { .url = from, .sink = sink };
        int r = http_request(&q);
        v_fill(term_left, term_y, term_cols, 1, ' ', term_base);
        if (r < 0) { kerr("Aktualizaci nejde stáhnout: %s\n", net_error); return; }
        if (r >= 400) { kerr("Aktualizaci nejde stáhnout, server vrátil chybu %d.\n%s\n", r, from); return; }
    } else {
        Ent e;
        int r = fs_stat(from, &e);
        if (!r && e.size >= sizeof pkg) r = E_TOOBIG;
        if (!r) r = fs_read(&e, 0, pkg, e.size);
        if (r < 0) { kerr("Chyba: %s - %s\n", fs_error(r), from); return; }
        have = r;
    }
    const char *bad = check();
    if (bad) { kerr("%s\n", bad); log_event("WARN", "UPDATE: %s", bad); return; }
    const char *ver = (const char *)pkg + 8;
    if (version(ver) == version(OS_VER)) { kprintf("Máte nejnovější verzi (%s).\n", OS_VER); return; }
    if (version(ver) < version(OS_VER)) { kerr("Balíček je starší (%s) než systém (%s), na starší verzi se nepřechází.\n", ver, OS_VER); return; }
    snprintf(msg, sizeof msg, "Je tu verze %s, teď běží %s.\n\nVymění se jen systém, soubory a nastavení zůstanou.\nPak se počítač restartuje.", ver, OS_VER);
    if (ui_ask("Aktualizace systému", msg, "Aktualizovat|Zrušit", false) != 0) { kprintf("Nic se nezměnilo.\n"); return; }

    static u8 body[(KMAX + PMAX) * 512], v[512], was[512];
    u32 k = rd32(pkg + 24), p = rd32(pkg + 28), n = KMAX + (p + 511) / 512;
    memset(body, 0, sizeof body);
    memcpy(body, pkg + HEAD, k);
    memcpy(body + KMAX * 512, pkg + HEAD + k, p);
    if (n < KMAX + PMAX) n++;                       /* prazdny sektor ukoncuje slovniky */
    if (disk_read(sys_kernel, n, old) || disk_read(0, 1, was)) { kerr("Disk nejde přečíst.\n"); return; }
    const u8 *b = pkg + 32;                         /* z noveho bootsektoru jen kod a delka jadra, popis svazku zustava */
    memcpy(v, was, 512);
    memcpy(v, b, 3);
    memcpy(v + 62, b + 62, 494 - 62);
    memcpy(v + 498, b + 498, 2);
    log_event("AUDIT", "aktualizace z verze %s na %s", OS_VER, ver);
    session_now();
    fs_frozen = true;
    ui_push();
    ui_window((SCR_W - 50) / 2, SCR_H / 2 - 3, 50, 6, 0x4F, "Aktualizace", true);
    v_text((SCR_W - 50) / 2 + 4, SCR_H / 2 - 1, "Zapisuji systém. NEVYPÍNEJTE POČÍTAČ!", 0x4E, BL_NONE);
    if (put(sys_kernel, body, n) && put(0, v, 1)) reboot();
    bool back = put(sys_kernel, old, n) && put(0, was, 1);
    ui_pop();
    fs_frozen = false;
    ui_msg("Aktualizace", back ? "Na disk se nepodařilo zapsat.\nVrátila se původní verze."
           : "Na disk se nepodařilo zapsat a nejde vrátit ani původní verze.\nNevypínejte počítač, zazálohujte soubory a systém opravte\nz instalačního média (Aktualizovat).", true);
}
