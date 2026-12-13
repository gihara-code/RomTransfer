# Gera src/font8x16.h (Latin-1 32..255, 8x16, 1bpp) a partir do DejaVu Sans Mono (licenca livre).
import sys
from PIL import Image, ImageDraw, ImageFont
ttf = sys.argv[1]; out = sys.argv[2]
font = ImageFont.truetype(ttf, 13)
rows = []
for cp in range(32, 256):
    im = Image.new("L", (8, 16), 0)
    d = ImageDraw.Draw(im)
    d.text((0, 0), chr(cp), font=font, fill=255)
    px = im.load()
    for y in range(16):
        b = 0
        for x in range(8):
            if px[x, y] > 100: b |= 0x80 >> x
        rows.append(b)
with open(out, "w") as f:
    f.write("// Gerado por tools/genfont.py a partir de DejaVu Sans Mono. Nao editar.\n#pragma once\n#include <cstdint>\nnamespace rt {\nstatic const uint8_t kFont8x16[224 * 16] = {\n")
    for i in range(0, len(rows), 16):
        f.write("  " + ",".join("0x%02x" % v for v in rows[i:i+16]) + ",\n")
    f.write("};\n}\n")
