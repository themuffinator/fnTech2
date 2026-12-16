#!/usr/bin/env python3
"""Pack src/common/assets/icons/*.png into a zero-dependency QOI C source unit.

Uses strictly Python 3 standard library modules (struct, zlib, pathlib) so Meson
builds cleanly on Windows, Linux, and macOS without Pillow or libpng.
"""

from __future__ import annotations

import struct
import sys
import zlib
from pathlib import Path

PNG_SIG = b"\x89PNG\r\n\x1a\n"


def _paeth(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def read_png_rgba(path: Path) -> tuple[int, int, bytes]:
    raw = path.read_bytes()
    if len(raw) < 33 or raw[:8] != PNG_SIG:
        raise ValueError(f"{path}: invalid PNG signature")

    pos = 8
    w = h = bit_depth = color_type = 0
    idat_parts: list[bytes] = []
    palette: bytes | None = None
    trns: bytes | None = None

    while pos + 8 <= len(raw):
        length, ctype = struct.unpack(">I4s", raw[pos : pos + 8])
        pos += 8
        cdata = raw[pos : pos + length]
        pos += length + 4  # skip CRC
        if ctype == b"IHDR":
            w, h, bit_depth, color_type, comp, filt, interlace = struct.unpack(">IIBBBBB", cdata)
            if bit_depth != 8 or comp != 0 or filt != 0 or interlace != 0:
                raise ValueError(f"{path}: unsupported PNG format (depth={bit_depth}, interlace={interlace})")
        elif ctype == b"PLTE":
            palette = cdata
        elif ctype == b"tRNS":
            trns = cdata
        elif ctype == b"IDAT":
            idat_parts.append(cdata)
        elif ctype == b"IEND":
            break

    if w <= 0 or h <= 0:
        raise ValueError(f"{path}: missing IHDR")

    bpp_map = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}
    if color_type not in bpp_map:
        raise ValueError(f"{path}: unsupported color_type={color_type}")
    bpp = bpp_map[color_type]

    decomp = zlib.decompress(b"".join(idat_parts))
    stride = w * bpp
    expected = h * (stride + 1)
    if len(decomp) < expected:
        raise ValueError(f"{path}: truncated IDAT ({len(decomp)} < {expected})")

    prev = bytearray(stride)
    out = bytearray(w * h * 4)
    in_off = 0
    out_off = 0

    for _ in range(h):
        ftype = decomp[in_off]
        in_off += 1
        row = bytearray(decomp[in_off : in_off + stride])
        in_off += stride

        if ftype == 1:  # Sub
            for i in range(bpp, stride):
                row[i] = (row[i] + row[i - bpp]) & 0xFF
        elif ftype == 2:  # Up
            for i in range(stride):
                row[i] = (row[i] + prev[i]) & 0xFF
        elif ftype == 3:  # Average
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                b = prev[i]
                row[i] = (row[i] + ((a + b) >> 1)) & 0xFF
        elif ftype == 4:  # Paeth
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + _paeth(a, b, c)) & 0xFF
        elif ftype != 0:
            raise ValueError(f"{path}: unsupported PNG filter {ftype}")

        prev = row
        if color_type == 6:
            out[out_off : out_off + w * 4] = row
            out_off += w * 4
        elif color_type == 2:
            for x in range(w):
                s = x * 3
                out[out_off : out_off + 4] = bytes((row[s], row[s + 1], row[s + 2], 255))
                out_off += 4
        elif color_type == 3:
            if palette is None:
                raise ValueError(f"{path}: indexed PNG missing PLTE")
            for x in range(w):
                idx = row[x]
                r = palette[idx * 3]
                g = palette[idx * 3 + 1]
                b = palette[idx * 3 + 2]
                a = trns[idx] if (trns is not None and idx < len(trns)) else 255
                out[out_off : out_off + 4] = bytes((r, g, b, a))
                out_off += 4
        elif color_type == 4:
            for x in range(w):
                v = row[x * 2]
                a = row[x * 2 + 1]
                out[out_off : out_off + 4] = bytes((v, v, v, a))
                out_off += 4
        elif color_type == 0:
            for x in range(w):
                v = row[x]
                out[out_off : out_off + 4] = bytes((v, v, v, 255))
                out_off += 4

    return w, h, bytes(out)


def encode_qoi_rgba(rgba: bytes, w: int, h: int) -> bytes:
    """Lossless QOI (Quite OK Image) encoder for 4-channel RGBA8 images."""
    out = bytearray()
    out += struct.pack(">4sIIBB", b"qoif", w, h, 4, 0)

    index = [(0, 0, 0, 0)] * 64
    pr, pg, pb, pa = 0, 0, 0, 255
    run = 0
    total = w * h

    for i in range(total):
        o = i * 4
        r = rgba[o]
        g = rgba[o + 1]
        b = rgba[o + 2]
        a = rgba[o + 3]

        if r == pr and g == pg and b == pb and a == pa:
            run += 1
            if run == 62 or i == total - 1:
                out.append(0xC0 | (run - 1))
                run = 0
            continue

        if run > 0:
            out.append(0xC0 | (run - 1))
            run = 0

        idx_pos = (r * 3 + g * 5 + b * 7 + a * 11) & 63
        if index[idx_pos] == (r, g, b, a):
            out.append(idx_pos)
        else:
            index[idx_pos] = (r, g, b, a)
            if a == pa:
                vr = ((r - pr + 128) & 0xFF) - 128
                vg = ((g - pg + 128) & 0xFF) - 128
                vb = ((b - pb + 128) & 0xFF) - 128
                vg_r = vr - vg
                vg_b = vb - vg
                if -2 <= vr <= 1 and -2 <= vg <= 1 and -2 <= vb <= 1:
                    out.append(0x40 | ((vr + 2) << 4) | ((vg + 2) << 2) | (vb + 2))
                elif -32 <= vg <= 31 and -8 <= vg_r <= 7 and -8 <= vg_b <= 7:
                    out.append(0x80 | (vg + 32))
                    out.append(((vg_r + 8) << 4) | (vg_b + 8))
                else:
                    out.extend((0xFE, r, g, b))
            else:
                out.extend((0xFF, r, g, b, a))

        pr, pg, pb, pa = r, g, b, a

    out += b"\x00\x00\x00\x00\x00\x00\x00\x01"
    return bytes(out)


def main() -> int:
    if len(sys.argv) < 3:
        sys.stderr.write(f"Usage: {sys.argv[0]} <output.c> <icon1.png> [icon2.png ...]\n")
        return 2

    out_path = Path(sys.argv[1])
    inputs = [Path(p) for p in sys.argv[2:]]

    lines: list[str] = [
        "/* Generated by scripts/pack_game_icons.py -- do not edit directly. */",
        "#include <stdbool.h>",
        "#include <stddef.h>",
        "#include <stdint.h>",
        "#include <string.h>",
        "",
        "typedef struct {",
        "    const char *key;",
        "    const uint8_t *data;",
        "    size_t size;",
        "} fntech2_icon_qoi_entry_t;",
        "",
    ]

    entries: list[tuple[str, str, int]] = []
    for idx, src in enumerate(inputs):
        w, h, rgba = read_png_rgba(src)
        qoi = encode_qoi_rgba(rgba, w, h)
        key = src.stem.lower()
        sym = f"k_icon_qoi_{idx}"
        entries.append((key, sym, len(qoi)))
        lines.append(f"static const uint8_t {sym}[] = {{")
        for off in range(0, len(qoi), 16):
            chunk = qoi[off : off + 16]
            lines.append("    " + ", ".join(f"0x{b:02x}" for b in chunk) + ",")
        lines.append("};")
        lines.append("")

    lines.append("static const fntech2_icon_qoi_entry_t k_icon_qois[] = {")
    for key, sym, size in entries:
        lines.append(f'    {{ "{key}", {sym}, {size}u }},')
    lines.append("};")
    lines.append("")
    lines.append("bool Com_GameIcon_FindEmbeddedQoi(const char *key, const uint8_t **out_qoi, size_t *out_size);")
    lines.append("")
    lines.append("bool Com_GameIcon_FindEmbeddedQoi(const char *key, const uint8_t **out_qoi, size_t *out_size)")
    lines.append("{")
    lines.append("    if (!key || !*key) return false;")
    lines.append("    for (size_t i = 0; i < sizeof(k_icon_qois) / sizeof(k_icon_qois[0]); ++i) {")
    lines.append("        if (strcmp(k_icon_qois[i].key, key) == 0) {")
    lines.append("            if (out_qoi) *out_qoi = k_icon_qois[i].data;")
    lines.append("            if (out_size) *out_size = k_icon_qois[i].size;")
    lines.append("            return true;")
    lines.append("        }")
    lines.append("    }")
    lines.append("    return false;")
    lines.append("}")
    lines.append("")

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text("\n".join(lines), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
