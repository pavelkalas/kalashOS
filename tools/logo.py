#!/usr/bin/env python3
"""Vygeneruje kernel/logo.inc: znak a napis KalashOS jako mapu pokryti 0-15 (RLE).
Potrebuje PIL a pismo Inter; vysledek je v repozitari, pri buildu se nespousti."""
import sys
from PIL import Image, ImageDraw, ImageFont
Q = 8                                               # prevzorkovani
H, E = 104, 104                                     # vyska, sirka znaku
font = ImageFont.truetype('/usr/share/fonts/opentype/inter/InterDisplay-SemiBold.otf', 74 * Q)
w1, w2 = (font.getlength(t) / Q for t in ('Kalash', 'KalashOS'))
X = E + 26
W = int(X + w2 + 4)
im = Image.new('L', (W * Q, H * Q), 0)
d = ImageDraw.Draw(im)
d.rounded_rectangle((0, 0, E * Q - 1, E * Q - 1), 25 * Q, fill=255)


def line(pts, w, c):                                # tah s kulatymi konci
    d.line([(x * Q, y * Q) for x, y in pts], fill=c, width=w * Q, joint='curve')
    for x, y in pts:
        d.ellipse(((x - w / 2) * Q, (y - w / 2) * Q, (x + w / 2) * Q, (y + w / 2) * Q), fill=c)


line([(35, 28), (35, 76)], 11, 0)                   # K jako prompt: svisla cara a sipka
line([(71, 28), (47, 52), (71, 76)], 11, 0)
b = d.textbbox((0, 0), 'KalashOS', font=font)
d.text((X * Q, (H * Q - b[3] - b[1]) // 2), 'KalashOS', fill=255, font=font)
im = im.resize((W, H), Image.LANCZOS)
v = [min(15, (p + 8) // 17) for p in im.getdata()]
out, i = [], 0
while i < len(v):
    n = 1
    while n < 16 and i + n < len(v) and v[i + n] == v[i]:
        n += 1
    out.append(v[i] << 4 | n - 1)
    i += n
with open(sys.argv[1], 'w') as f:
    f.write('/* vygenerovano: tools/logo.py */\n#define LOGO_W %d\n#define LOGO_H %d\n#define LOGO_TEXT %d\n#define LOGO_OS %d\n' % (W, H, X - 4, X + w1))
    f.write('static const unsigned char logo_rle[] = {\n')
    for k in range(0, len(out), 24):
        f.write(','.join(map(str, out[k:k + 24])) + ',\n')
    f.write('};\n')
im.save('/tmp/logo.png')
print(W, H, len(out))
