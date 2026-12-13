# -*- coding: utf-8 -*-
"""Add a U+0003 checkmark glyph to every fnt*.ckf, in place & idempotent.

Root cause this addresses
-------------------------
Upstream CheckListClass::Draw_Entry builds the option row as:
    buffer[0] = IsChecked ? CHECK_CHAR('\\3' == 0x03) : UNCHECK_CHAR(' ');
    buffer[1] = ' ';
    sprintf(&buffer[2], "%s", Text);
When the row contains CJK text our Hooked_BufferPrint routes the WHOLE string
to DrawCjkString -> vc_i18n::Draw -> ToU32. ToU32 maps byte 0x03 to codepoint 3.
CurFont().Find(3) misses (CKF codepoint range is 0x20..0xFFE5) and Draw()'s
`if (!g)` branch paints a hollow tofu box -- that is the stray "□" before a
checked option row. Unchecked rows use 0x20 (space), which exists, so they look
fine.

Fix: give each CKF a real U+0003 glyph carrying a checkmark bitmap. No C++,
no RVA, no translation-table change. CheckListClass emits TWO source cells
before the translated text: CHECK_CHAR and a space. The glyph is therefore
fitted into exactly that two-cell slot (2 * space advance), with xoffset=0.
Using a wider bitmap or a positive xoffset paints the tick on top of the text.

CKF layout (mirrors ckf.cpp / fontgen.cpp):
  file = 'CKF' + <comp:byte> + body  (comp!=0 => LZ4 frame of body)
  body = [0:4 reserved][4 flag][6 count:u16][8 lineH][9 maxW][10 spacing]
         [12 transparent:u32][16..20 reserved]
         [20 .. 20+count*16 : glyph table, 16B each]
         [pixels: 3 bytes per pixel (RGB) for 3BPP]
  glyph = [0 cp:u32][4 pos:u32][8 w][9 h][10 adv][11 xoff:i8][12 yoff:i8]

Usage:
  python patch_check_glyph.py <dir-with-fnt*.ckf> [--dry-run] [--force]
"""
import os
import struct
import sys
from pathlib import Path

# Checkmark bitmap extracted verbatim from the ORIGINAL game font
# CCLOCAL.MIX -> 6POINT.FNT (== GRAD6FNT.FNT), glyph index 0x03 -- the exact
# glyph Westwood's CheckListClass draws for a checked option. Nothing here is
# hand-drawn or re-rendered from a TTF.
#
# Westwood .FNT glyphs are 4-bit palette indices, 2 pixels per byte, low
# nibble first. For this glyph the ink is encoded as:
#   nibble 0 = background, 1 = core stroke, 2/3 = antialiased stroke edges.
# The 16x12 grid below is that glyph's nibble values, read straight out of
# 6POINT.FNT at data offset 0x3C3. Levels are kept so the scaled CKF glyph
# retains the original antialiased look instead of becoming a hard 1-bit mask.
CHECK_LEVELS = [
    "0000000000000033",
    "0000000000000312",
    "0000000000003120",
    "0000000000031200",
    "0000000000312000",
    "0000000003120000",
    "3300000031200000",
    "3120000312000000",
    "0212003120000000",
    "0021231200000000",
    "0002112000000000",
    "0000220000000000",
]
CHECK_SRC = "6POINT.FNT:0x03"   # provenance, printed in logs
TARGET_CP = 0x0003


# ---- CKF body codec -------------------------------------------------------

def le16(b, i):
    return b[i] | (b[i + 1] << 8)


def le32(b, i):
    return b[i] | (b[i + 1] << 8) | (b[i + 2] << 16) | (b[i + 3] << 24)


def lz4_block_decode(ip):
    out = bytearray()
    i, n = 0, len(ip)
    while i < n:
        tok = ip[i]
        i += 1
        lit = tok >> 4
        if lit == 15:
            while i < n:
                v = ip[i]
                i += 1
                lit += v
                if v != 255:
                    break
        out += ip[i:i + lit]
        i += lit
        if i >= n:
            break
        off = ip[i] | (ip[i + 1] << 8)
        i += 2
        if off == 0 or off > len(out):
            raise ValueError("bad LZ4 offset")
        m = tok & 0x0F
        if m == 15:
            while i < n:
                v = ip[i]
                i += 1
                m += v
                if v != 255:
                    break
        m += 4
        st = len(out) - off
        for _ in range(m):
            out.append(out[st])
            st += 1
    return bytes(out)


def lz4_frame_decode(src):
    if le32(src, 0) != 0x184D2204:
        raise ValueError("not LZ4 frame")
    flg = src[4]
    pos = 6
    if flg & 0x08:
        pos += 8
    if flg & 0x01:
        pos += 4
    pos += 1  # header checksum
    out = bytearray()
    while pos + 4 <= len(src):
        raw = le32(src, pos)
        pos += 4
        if raw == 0:
            return bytes(out)
        uncompressed = bool(raw & 0x80000000)
        blk = raw & 0x7FFFFFFF
        if uncompressed:
            out += src[pos:pos + blk]
        else:
            out += lz4_block_decode(src[pos:pos + blk])
        pos += blk
    raise ValueError("no end mark")


def lz4_frame_wrap_raw(body):
    """LZ4 frame using uncompressed blocks only (project decoder supports it)."""
    hdr = struct.pack("<I", 0x184D2204) + bytes([0x60, 0x00, 0x00])
    out = bytearray(hdr)
    BLOCK = 65536
    for off in range(0, len(body), BLOCK):
        chunk = body[off:off + BLOCK]
        out += struct.pack("<I", 0x80000000 | len(chunk))
        out += chunk
    out += struct.pack("<I", 0)
    return bytes(out)


# ---- glyph bitmap --------------------------------------------------------

# Map a source nibble level to a CKF 3BPP intensity. Levels 1/2/3 are the
# original glyph's core stroke and its two antialiasing shades; keep them
# distinct so the scaled glyph is not a hard 1-bit silhouette.
_LEVEL_TO_INTENSITY = {0: 0x00, 1: 0xFF, 2: 0xB0, 3: 0x60}


def render_check(px, pen_adv):
    """Scale the ORIGINAL 6POINT.FNT 0x03 glyph into the two-cell slot.

    `pen_adv` is the effective advance of one ASCII cell (space advance plus
    font spacing). CheckListClass emits CHECK_CHAR followed by a space, so the
    available horizontal slot before the translated text is 2 * pen_adv. The
    source glyph is 16x12; we keep the stroke shape with nearest-neighbour
    sampling and only compress/stretch it to fit that slot. A positive xoffset
    or a bitmap wider than 2 * pen_adv is what caused the tick to overlap CJK
    text, so both are explicitly avoided here.

    Returns (w, h, xoff, yoff, pixels3bpp).
    """
    mh = len(CHECK_LEVELS)
    mw = len(CHECK_LEVELS[0])
    # Horizontal: exactly the CHECK_CHAR + space slot.
    gw = max(3, 2 * pen_adv)
    # Vertical: leave the same one-pixel top gap the original FNT glyph and
    # the CJK glyphs in these CKFs use (yoffset=1, height=lineH-1).
    yoff = 1 if px > 1 else 0
    gh = max(4, px - yoff)
    rows = []
    for gy in range(gh):
        my = min(mh - 1, gy * mh // gh)
        row = []
        for gx in range(gw):
            mx = min(mw - 1, gx * mw // gw)
            row.append(int(CHECK_LEVELS[my][mx]))
        rows.append(row)
    buf = bytearray()
    for gy in range(gh):
        for gx in range(gw):
            ink = _LEVEL_TO_INTENSITY[rows[gy][gx]]
            buf += bytes([ink, ink, ink])  # 3BPP; pixel 0,0,0 == transparent
    # xoffset MUST be 0: the glyph starts at the pen and ends before Text.
    return gw, gh, 0, yoff, bytes(buf)


# ---- CKF patch -----------------------------------------------------------

def patch_one(path, dry_run=False, force=False):
    raw = path.read_bytes()
    if raw[:3] != b"CKF":
        return "skip (not CKF)"
    comp = raw[3]
    body = lz4_frame_decode(raw[4:]) if comp else raw[4:]
    flag = body[4]
    bpp = 4 if (flag & 1) else 3
    if bpp != 3:
        return "skip (bpp=%d, only 3BPP handled)" % bpp

    count = le16(body, 6)
    table_end = 20 + count * 16
    cps = [le32(body, 20 + i * 16) for i in range(count)]
    if TARGET_CP in cps and not force:
        return "already has U+0003 (dry=%s)" % dry_run

    line_h = body[8]
    spacing = body[10]
    # The glyph's own xadvance stays equal to the space advance; the engine
    # adds `spacing` to every codepoint, so one ASCII cell is adv+spacing.
    space_adv = None
    for i in range(count):
        if cps[i] == 0x20:
            space_adv = body[20 + i * 16 + 10]
            break
    adv = space_adv if space_adv is not None else max(2, line_h // 2)
    pen_adv = adv + spacing

    gw, gh, xoff, yoff, pixels = render_check(line_h, pen_adv)

    def make_entry(pos):
        e = bytearray(16)
        struct.pack_into("<I", e, 0, TARGET_CP)
        struct.pack_into("<I", e, 4, pos)
        e[8] = gw
        e[9] = gh
        e[10] = adv
        e[11] = xoff & 0xFF
        e[12] = yoff & 0xFF
        return e

    if TARGET_CP not in cps:
        # append a fresh glyph row; its pixels go at the end of the pixel blob
        pos = len(body) - table_end
        out = bytearray(body)
        struct.pack_into("<H", out, 6, count + 1)
        out[table_end:table_end] = make_entry(pos)  # insert after old glyph table
        out += pixels                               # append pixels at blob end
        newbody = bytes(out)
        verb = "added"
    else:
        # force: rewrite the existing U+0003 entry and its pixels. Prefer an
        # in-place pixel overwrite so repeated runs stay idempotent and do not
        # grow the file; fall back to appending if the new bitmap is larger.
        idx = cps.index(TARGET_CP)
        o = 20 + idx * 16
        old_pos = le32(body, o + 4)  # glyph.pos is relative to the pixel blob
        old_alloc = len(body) - table_end - old_pos
        out = bytearray(body)
        if old_alloc >= len(pixels):
            # In-place overwrite. The entry keeps its RELATIVE pos; the actual
            # byte offset inside `body` is table_end + pos.
            out[o:o + 16] = make_entry(old_pos)
            abs_pos = table_end + old_pos
            out[abs_pos:abs_pos + len(pixels)] = pixels
            verb = "replaced-in-place"
        else:
            # Append: the new entry's pos must stay RELATIVE to the blob.
            newpos = len(body) - table_end
            out[o:o + 16] = make_entry(newpos)
            out += pixels
            verb = "replaced-appended"
        newbody = bytes(out)

    if not dry_run:
        frame = lz4_frame_wrap_raw(newbody)
        path.write_bytes(b"CKF" + bytes([comp]) + frame)
    return "%s U+0003 from %s gw=%d gh=%d adv=%d pen=%d xoff=%d yoff=%d (dry=%s)" % (
        verb, CHECK_SRC, gw, gh, adv, pen_adv, xoff, yoff, dry_run)


def main():
    args = sys.argv[1:]
    if not args:
        print(__doc__)
        return 1
    target = Path(args[0])
    dry = "--dry-run" in args
    force = "--force" in args
    files = sorted(target.glob("fnt*.ckf"))
    if not files:
        print("no fnt*.ckf in", target)
        return 1
    for f in files:
        try:
            print(f.name, "->", patch_one(f, dry, force))
        except Exception as e:
            print(f.name, "ERROR", type(e).__name__, str(e))
    return 0


if __name__ == "__main__":
    sys.exit(main())
