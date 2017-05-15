#!/usr/bin/env python3
"""mkiso.py obraz_flashky cdboot.bin vystup.iso - instalacni CD.

Vezme obraz flashky (tools/mkusb.sh) a do volneho mista mezi MBR a oddilem, tedy od 32 KB, vlozi popis ISO 9660
a El Torito. Svazek zustane na svem miste (1 MB), takze stejny soubor funguje na CD i zapsany na flashku.
"""
import struct, sys, time

S = 2048
VOL = 512                                               # zacatek svazku v sektorech CD (1 MB)
both16 = lambda v: struct.pack('<H', v) + struct.pack('>H', v)
both32 = lambda v: struct.pack('<I', v) + struct.pack('>I', v)

img = bytearray(open(sys.argv[1], 'rb').read())
boot = open(sys.argv[2], 'rb').read()
assert len(boot) == S and img[VOL * S + 3:VOL * S + 11] == b'KALASHOS'
assert not any(img[16 * S:VOL * S]), 'misto pro popis CD neni volne'
vsec = struct.unpack_from('<I', img, 446 + 12)[0]       # velikost oddilu, po 512 B
assert vsec <= 65535, 'El Torito umi pro UEFI nejvys 32 MB'
img += bytes(-len(img) % S)
total = len(img) // S
now = time.gmtime()

PVD, BREC, TERM, PTL, PTM, ROOT, CAT, CODE, TXT = 16, 17, 18, 19, 20, 21, 22, 23, 24
text = ('KalashOS - instalacni CD\r\n\r\nSpustte z nej pocitac (BIOS i UEFI, Secure Boot musi byt vypnuty).\r\n'
        'Na flashku ho zapise balenaEtcher nebo Rufus v rezimu DD.\r\nKALASHOS.IMG je svazek FAT16 se systemem.\r\n').encode('ascii')


def put(sec, data):
    img[sec * S:sec * S + len(data)] = data


def entry(name, lba, size, folder=False):
    pad = b'' if len(name) % 2 else b'\0'
    d = both32(lba) + both32(size) + bytes((now.tm_year - 1900, now.tm_mon, now.tm_mday, now.tm_hour, now.tm_min, now.tm_sec, 0))
    d += bytes((2 if folder else 0, 0, 0)) + both16(1) + bytes((len(name),)) + name + pad
    return bytes((len(d) + 2, 0)) + d


root = entry(b'\0', ROOT, S, True)
put(ROOT, root + entry(b'\1', ROOT, S, True) + entry(b'KALASHOS.IMG;1', VOL, vsec * 512) + entry(b'README.TXT;1', TXT, len(text)))
put(TXT, text)
path = lambda e: struct.pack(e + 'BBIH', 1, 0, ROOT, 1) + b'\0\0'
put(PTL, path('<'))
put(PTM, path('>'))

stamp = time.strftime('%Y%m%d%H%M%S00', now).encode() + b'\0'
none = b'0' * 16 + b'\0'
pvd = b'\1CD001\1\0' + b' ' * 32 + b'KALASHOS'.ljust(32) + bytes(8) + both32(total) + bytes(32) + both16(1) + both16(1) + both16(S)
pvd += both32(10) + struct.pack('<II', PTL, 0) + struct.pack('>II', PTM, 0) + root
pvd += b' ' * 128 * 4 + b' ' * 37 * 3 + stamp + stamp + none + none + b'\1'
put(PVD, pvd)
put(BREC, b'\0CD001\1' + b'EL TORITO SPECIFICATION'.ljust(32, b'\0') + bytes(32) + struct.pack('<I', CAT))
put(TERM, b'\xffCD001\1')

check = bytearray(b'\1\0\0\0' + b'KalashOS'.ljust(24, b'\0') + b'\0\0\x55\xaa')
struct.pack_into('<H', check, 28, -sum(struct.unpack('<16H', check)) & 0xFFFF)
put(CAT, check + struct.pack('<BBHBBHI20x', 0x88, 0, 0, 0, 0, 4, CODE)            # BIOS: cdboot.asm
    + struct.pack('<BBH28x', 0x91, 0xEF, 1) + struct.pack('<BBHBBHI20x', 0x88, 0, 0, 0, 0, vsec, VOL))     # UEFI: cely svazek
put(CODE, boot)
open(sys.argv[3], 'wb').write(img)
print(sys.argv[3], 'hotovo')
