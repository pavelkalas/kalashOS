/* Start systemu: inicializace a uvodni obrazovka */
#include "kernel.h"

#define OX ((SCR_W - 80) / 2)                      /* obsah 80x25 na stred */
#define OY ((SCR_H - 25) / 2)

static void logo(void)
{
    static const u8 font[][5] = {                   /* 4x5 bodu na pismeno */
        { 0x9, 0xA, 0xC, 0xA, 0x9 }, { 0x6, 0x9, 0xF, 0x9, 0x9 }, { 0x8, 0x8, 0x8, 0x8, 0xF },
        { 0x7, 0x8, 0x6, 0x1, 0xE }, { 0x9, 0x9, 0xF, 0x9, 0x9 }, { 0x6, 0x9, 0x9, 0x9, 0x6 },
    };
    static const u8 word[] = { 0, 1, 2, 1, 3, 4, 5, 3 };    /* K A L A S H O S */
    static const u8 grad[] = { 0x1F, 0x1B, 0x1B, 0x19, 0x19 };
    for (int l = 0; l < 8; l++)
        for (int r = 0; r < 5; r++)
            for (int c = 0; c < 4; c++) {
                if (!(font[word[l]][r] & (8 >> c))) continue;
                int x = OX + 4 + l * 9 + c * 2, y = OY + 4 + r;
                u8 a = l >= 6 ? 0x1E : grad[r];
                v_put(x, y, '█', a, BL_NONE);
                v_put(x + 1, y, '█', a, BL_NONE);
            }
}

static bool step(int row, const char *name, bool ok, const char *info)
{
    int y = OY + 13 + row, x = v_text(OX + 20, y, name, 0x17, BL_NONE);
    while (x < OX + 40) v_put(x++, y, '.', 0x18, BL_NONE);
    v_text(OX + 41, y, ok ? "[ OK ]" : "[CHYBA]", ok ? 0x1A : 0x4F, ok ? BL_NONE : BL_SWAP);
    v_text(OX + 49, y, info, 0x17, BL_NONE);
    for (int i = 0; i < 8; i++) v_put(OX + 20 + row * 8 + i, OY + 19, '█', 0x1B, BL_NONE);
    ui_sleep(20);
    return ok;
}

void kmain(void)
{
    char b[48], n[16];
    cpu_init();
    v_init();
    kbd_init();
    __asm__ volatile("sti");

    v_fill(0, 0, SCR_W, SCR_H, ' ', 0x17);
    ui_frame(1, 1, SCR_W - 2, SCR_H - 2, 0x19, NULL, 0, true);
    logo();
    v_text(OX + 22, OY + 10, "E N T E R P R I S E   E D I T I O N", 0x1F, BL_NONE);
    v_text(OX + 59, OY + 10, OS_VER, 0x1E, BL_NONE);
    for (int i = 0; i < 40; i++) v_put(OX + 20 + i, OY + 19, '░', 0x19, BL_NONE);

    snprintf(b, sizeof b, "%s KB", fmt_num(mem_total_kb(), n));
    step(0, "Paměť", true, b);
    snprintf(b, sizeof b, "CZ + US, obraz %dx%d", SCR_W, SCR_H);
    step(1, "Klávesnice a obraz", true, b);
    bool disk = ata_init();
    snprintf(b, sizeof b, "%.20s", ata_model);
    step(2, "Disk", disk, disk ? b : "ATA disk nenalezen");
    int r = disk ? fs_init() : E_IO;
    snprintf(b, sizeof b, "FAT16, %s KB", fmt_num(fs_total() / 1024, n));
    step(3, "Souborový systém", !r, r ? "nelze připojit" : b);

    bool nic = net_init();
    snprintf(b, sizeof b, "e1000 %02X:%02X:%02X:%02X:%02X:%02X", net.mac[0], net.mac[1], net.mac[2], net.mac[3], net.mac[4], net.mac[5]);
    step(4, "Síť", nic, nic ? b : "karta nenalezena");

    v_text(OX + 25, OY + 21, "\x10 Stiskněte libovolnou klávesu \x11", 0x1E, BL_HIDE);
    if (ui_sleep(r ? 3000 : 400)) getkey();
    v_fill(0, 0, SCR_W, SCR_H, ' ', 0x07);
    log_event("INFO", "start systému %s %s", OS_NAME, OS_VER);
    auth_login(false);
    shell_run();
}
