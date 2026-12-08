#!/usr/bin/env python3
"""Wandelt DejaVu Sans in LovyanGFX-GFXfonts mit Latin-1 (Umlaute, °) um -> firmware/kopf/schriften.h"""
from PIL import Image, ImageDraw, ImageFont
import sys
SCHRIFTEN = [  # (Name, Datei, Pixelgröße)
    ("Schrift12", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", 12),
    ("Schrift16", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", 16),
    ("Fett16", "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", 16),
    ("Fett22", "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", 22),
    ("Fett34", "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", 34),
]
ERSTES, LETZTES = 0x20, 0xFF

def schrift(name, datei, groesse):
    f = ImageFont.truetype(datei, groesse)
    asc, desc = f.getmetrics()
    bits, glyphen = [], []
    for c in range(ERSTES, LETZTES + 1):
        ch = chr(c)
        adv = round(f.getlength(ch)) if not (0x7F <= c <= 0x9F) else 0
        box = f.getbbox(ch) if adv else None
        if not box or box[2] <= box[0] or box[3] <= box[1]:
            glyphen.append((len(bits) // 8 if False else None, 0, 0, adv, 0, 0)); continue
        x0, y0, x1, y1 = box
        w, h = x1 - x0, y1 - y0
        img = Image.new("L", (w, h), 0)
        ImageDraw.Draw(img).text((-x0, -y0), ch, font=f, fill=255)
        start = len(bits)
        for y in range(h):
            for x in range(w):
                bits.append(1 if img.getpixel((x, y)) >= 110 else 0)
        glyphen.append((start, w, h, adv, x0, y0 - asc))
    # Bits zu Bytes; Offsets in Bytes: jede Glyphe beginnt auf Bytegrenze
    daten, offs, pos = bytearray(), [], 0
    out = []
    for g in glyphen:
        start, w, h, adv, xo, yo = g
        offs.append(len(daten))
        if w and h:
            gb = bits[start:start + w * h]
            gb += [0] * (-len(gb) % 8)
            for i in range(0, len(gb), 8):
                daten.append(int("".join(map(str, gb[i:i + 8])), 2))
    s = [f"// {name}: DejaVu Sans {groesse}px, Zeichen 0x20-0xFF (erzeugt von werkzeug/schrift.py)"]
    s.append(f"const uint8_t {name}Bitmaps[] PROGMEM = {{" + ",".join(str(b) for b in daten) + "};")
    s.append(f"const lgfx::GFXglyph {name}Glyphs[] PROGMEM = {{")
    for (start, w, h, adv, xo, yo), o in zip(glyphen, offs):
        s.append(f"  {{{o},{w},{h},{adv},{xo},{yo}}},")
    s.append("};")
    s.append(f"const lgfx::GFXfont {name}((uint8_t*){name}Bitmaps, (lgfx::GFXglyph*){name}Glyphs, 0x{ERSTES:02X}, 0x{LETZTES:02X}, {asc + desc});")
    return "\n".join(s)

ziel = sys.argv[1]
with open(ziel, "w") as d:
    d.write("#pragma once\n// Schriften mit Umlauten – DejaVu Sans (freie Lizenz, https://dejavu-fonts.github.io/License.html)\n#include <LovyanGFX.hpp>\n\n")
    for n, dt, g in SCHRIFTEN:
        d.write(schrift(n, dt, g) + "\n\n")
print("ok", ziel)
