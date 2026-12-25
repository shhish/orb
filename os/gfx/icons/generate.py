"""Orb's icons: Framework7 Icons (MIT), drawn to SF Symbols' names and shapes,
with Phosphor (MIT) for the terminal. SF Symbols themselves may only be used on
Apple platforms.

The glyphs are already rasterised, weighted to match text at each size, inside
the previous build's font pack; this reads the ones Orb 2 uses out of it and
writes them in gfx's format.

    python3 os/gfx/icons/generate.py

Writes ../src/icons.c and ../include/icons.h. Licences: ./licenses/.
"""

import struct
import zlib
from pathlib import Path

HERE = Path(__file__).parent
PACK = HERE.parents[2] / "firmware/components/orb_fonts/pack/orb_fonts.pack"

# letter, C name, codepoint in the pack (tools/fonts/spec.py; +0x100 is the filled form)
FILL = 0x100
ICONS = [
    ("a", "AGENT", 0xE0A2 + FILL),  # sparkles
    ("b", "BULB", 0xE0BB + FILL),  # lightbulb.fill
    ("c", "CHECK", 0xE000),
    ("e", "BATTERY", 0xE04C),
    ("h", "HOUSE", 0xE011 + FILL),
    ("l", "CHEVRON_LEFT", 0xE020),
    ("m", "TIMER", 0xE091),
    ("p", "PAUSE", 0xE078 + FILL),
    ("r", "PLAY", 0xE077 + FILL),
    ("s", "SUN", 0xE060 + FILL),
    ("M", "MOON", 0xE062 + FILL),
    ("C", "CLOUD", 0xE0B3 + FILL),
    ("P", "CLOUD_SUN", 0xE0B4 + FILL),
    ("N", "CLOUD_MOON", 0xE0B5 + FILL),
    ("F", "CLOUD_FOG", 0xE0B6 + FILL),
    ("D", "CLOUD_DRIZZLE", 0xE0B7 + FILL),
    ("R", "CLOUD_RAIN", 0xE0B8 + FILL),
    ("S", "CLOUD_SNOW", 0xE0B9 + FILL),
    ("T", "CLOUD_BOLT", 0xE0BA + FILL),
    ("t", "TERMINAL", 0xE0A0 + FILL),
    ("x", "XMARK", 0xE001),
    ("i", "MIC", 0xE070 + FILL),
    ("f", "FORWARD", 0xE0B1 + FILL),  # forward.fill
    ("k", "BACKWARD", 0xE0B0 + FILL),
    ("n", "MUSIC_NOTE", 0xE0B2 + FILL),
    ("v", "SPEAKER", 0xE075 + FILL),
    ("q", "GAME", 0xE0AB + FILL),
]
# Target ink height of the circle-sized reference glyph (sun) per gfx font.
SIZES = {30: 30, 52: 52}
REFERENCE = 0xE060 + FILL

OPA4 = [0, 17, 34, 51, 68, 85, 102, 119, 136, 153, 170, 187, 204, 221, 238, 255]


class Bits:
    def __init__(self, data: bytes):
        self.data, self.at = data, 0

    def take(self, n: int) -> int:
        value = 0
        for _ in range(n):
            byte = self.data[self.at >> 3] if self.at >> 3 < len(self.data) else 0
            value = value << 1 | (byte >> (7 - (self.at & 7)) & 1)
            self.at += 1
        return value


def unrle(data: bytes, count: int, bpp: int) -> list[int]:
    """LVGL's run-length scheme (lv_font_fmt_txt.c, rle_next)."""
    bits, out = Bits(data), []
    state, prev, run, first = "single", 0, 0, True
    while len(out) < count:
        if state == "single":
            value = bits.take(bpp)
            if not first and prev == value:
                run, state = 0, "repeated"
            prev, first = value, False
        elif state == "repeated":
            flag = bits.take(1)
            run += 1
            if flag:
                value = prev
                if run == 11:
                    run = bits.take(6)
                    if run:
                        state = "counter"
                    else:
                        value = prev = bits.take(bpp)
                        state = "single"
            else:
                value = prev = bits.take(bpp)
                state = "single"
        else:
            value = prev
            run -= 1
            if not run:
                value = prev = bits.take(bpp)
                state = "single"
        out.append(value)
    return out


class Record:
    def __init__(self, data: bytes):
        head = struct.unpack_from("<4sHHHhbBBBBBHhHIIIIII", data, 0)
        self.data = data
        self.cmaps, self.bpp, self.format = head[2], head[7], head[8]
        self.glyph_at, self.cmap_at, self.bitmap_at = head[14], head[15], head[17]

    def glyph_id(self, cp: int) -> int:
        for k in range(self.cmaps):
            start, length, first, ul, ol, n, kind, size = struct.unpack_from(
                "<IHHIIHBB", self.data, self.cmap_at + 20 * k
            )
            if not start <= cp < start + length:
                continue
            rel = cp - start
            if kind == 2:  # FORMAT0_TINY
                return first + rel
            if kind == 0:  # FORMAT0_FULL
                return first + self.data[ol + rel]
            codes = struct.unpack_from(f"<{n}H", self.data, ul)
            if rel not in codes:
                continue
            i = codes.index(rel)
            if kind == 3:  # SPARSE_TINY
                return first + i
            return first + int.from_bytes(self.data[ol + i * size : ol + (i + 1) * size], "little")
        return 0

    def glyph(self, cp: int) -> tuple[int, int, bytes] | None:
        gid = self.glyph_id(cp)
        if not gid:
            return None
        at, _, w, h, _, _, _ = struct.unpack_from("<IHBBbbH", self.data, self.glyph_at + 12 * gid)
        packed = self.data[self.bitmap_at + at :]
        if self.format == 0:
            bits = Bits(packed)
            values = [bits.take(self.bpp) for _ in range(w * h)]
        else:
            values = unrle(packed, w * h, self.bpp)
            if self.format == 1:  # each row is XORed with the one above
                for i in range(w, w * h):
                    values[i] ^= values[i - w]
        return w, h, bytes(OPA4[v] for v in values)


def records():
    pack = PACK.read_bytes()
    _, _, count, _, _, directory, *_ = struct.unpack_from("<8sII16sIIII", pack, 0)
    for i in range(count):
        at, stored, size, _ = struct.unpack_from("<IIII", pack, directory + 16 * i)
        raw = pack[at : at + stored]
        yield Record(raw if stored == size else zlib.decompress(raw))


def main() -> None:
    icon_records = [r for r in records() if r.glyph_id(REFERENCE)]
    src = [
        "/* Generated by os/gfx/icons/generate.py (Framework7 and Phosphor, MIT). */",
        '#include "icons.h"',
        "",
    ]
    header = ["#pragma once", "", '#include "gfx.h"', "", "/* One letter per icon: */"]
    header += [f'#define ICON_{name} "{ch}"' for ch, name, _ in ICONS]
    header.append("")
    for size, target in SIZES.items():
        sized = [(abs(r.glyph(REFERENCE)[1] - target), r) for r in icon_records]
        nearest = min(d for d, _ in sized)
        # Among the faces of that size, the heaviest: it sits beside Bold text.
        best = max((r for d, r in sized if d == nearest), key=lambda r: sum(r.glyph(0xE000)[2]))
        coverage, glyphs = bytearray(), []
        for ch, name, cp in sorted(ICONS):
            found = best.glyph(cp) or best.glyph(cp - FILL)
            if not found:
                raise SystemExit(f"{name}: U+{cp:04X} is not in the pack")
            w, h, a8 = found
            # Centred on the pen; the baseline is the icon's middle.
            glyphs.append((len(coverage), w, h, 0, h // 2, w * 16))
            coverage += a8
        src.append(f"static const uint8_t icons{size}_coverage[] = {{")
        src += [
            "    " + ",".join(str(b) for b in coverage[i : i + 24]) + ","
            for i in range(0, len(coverage), 24)
        ]
        src.append("};")
        src.append(f"static const gfx_glyph_t icons{size}_glyphs[] = {{")
        src += [
            f"    {{ {o}, {w}, {h}, {left}, {top}, {adv} }}," for o, w, h, left, top, adv in glyphs
        ]
        src.append("};")
        chars = "".join(sorted(ch for ch, _, _ in ICONS))
        src.append(
            f'const gfx_font_t font_icons{size} = {{ icons{size}_coverage, icons{size}_glyphs, "{chars}", '
            f"{size}, {size // 2}, {size - size // 2} }};"
        )
        src.append("")
        header.append(f"extern const gfx_font_t font_icons{size};")
        print(f"icons{size}: reference ink {best.glyph(REFERENCE)[1]} px, {len(coverage)} bytes")
    (HERE.parent / "src" / "icons.c").write_text("\n".join(src))
    (HERE.parent / "include" / "icons.h").write_text("\n".join(header) + "\n")


if __name__ == "__main__":
    main()
