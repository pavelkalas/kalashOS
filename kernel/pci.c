/* Sbernice PCI: seznam zarizeni i za mosty (na skutecnem PC tam byva SSD NVMe) */
#include "kernel.h"

PciDev pci[MAXPCI];
int npci;

static void scan(int bus, int depth)
{
    for (u32 dev = 0; dev < 32; dev++) {
        for (u32 f = 0; f < 8; f++) {
            u32 a = (u32)bus << 16 | dev << 11 | f << 8, id = pci_read(a);
            if ((id & 0xFFFF) == 0xFFFF || !id) { if (!f) break; continue; }
            u32 cls = pci_read(a + 8), hdr = pci_read(a + 12) >> 16;
            if (npci < MAXPCI) pci[npci++] = (PciDev){ a, id, id >> 16, cls >> 16, cls >> 8 };
            if ((hdr & 0x7F) == 1 && depth < 16) {
                int sub = pci_read(a + 0x18) >> 8 & 255;
                if (sub > bus) scan(sub, depth + 1);
            }
            if (!f && !(hdr & 0x80)) break;         /* jen jedna funkce */
        }
    }
}

void pci_init(void)
{
    scan(0, 0);
    if (!npci || pci_read(12) >> 16 & 0x80) {       /* vic korenovych sbernic: ostatni funkce hostitelskeho mostu */
        for (u32 f = 1; f < 8; f++) if ((pci_read(f << 8) & 0xFFFF) != 0xFFFF && pci_read(f << 8 | 8) >> 16 == 0x0600) scan(f, 1);
    }
}

/* adresa pameti zarizeni; 0 = neni, nebo je to port */
u32 pci_bar(const PciDev *d, int i)
{
    u32 v = pci_read(d->a + 0x10 + i * 4);
    if (v & 1) return 0;
    u32 hi = (v & 6) == 4 ? pci_read(d->a + 0x14 + i * 4) : 0;
    return hi ? map_device(v & ~15u, hi, 65536, false) : v & ~15u;
}

u16 pci_port(const PciDev *d, int i)
{
    u32 v = pci_read(d->a + 0x10 + i * 4);
    return v & 1 ? v & 0xFFFC : 0;
}

/* pamet, porty a DMA zapnout, preruseni vypnout (disky se jen dotazuji) */
void pci_enable(const PciDev *d) { pci_write(d->a + 4, (pci_read(d->a + 4) & 0xFFFF) | 0x407); }
