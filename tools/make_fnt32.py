# -*- coding: utf-8 -*-
"""Generate a true 32px CKF font pack for the VCR mission-end banner.

The VCR banner ("任务"/"完成"/"失败") uses TPF_VCR whose glyphs fill the
cell, but the injected DLL's CJK path tops out at fnt20 (~20px), so the four
Chinese characters render far smaller than the original English. This tool
renders the whole translation repertoire at 32px from SimSun and writes a
single CKF file (fnt32.ckf) that the DLL loads and selects only for the VCR
banner scene.

CKF layout (mirrors ckf.cpp / fontgen.cpp):
  file = 'CKF' + 0x01 + lz4frame(body)
  body = [0:4 reserved][4 flag][6 count:u16][8 lineH][9 maxW][10 spacing]
         [12 transparent:u32][16..20 reserved]
         [20 .. 20+count*16 : glyph table, 16B each]
         [pixels: 3 bytes per pixel (RGB), 0x00 or 0xFF]

  glyph = [0 cp:u32][4 pos:u32][8 w][9 h][10 adv][11 xoff:i8][12 yoff:i8]

The LZ4 frame is written with UNCOMPRESSED blocks only (bit31 set), which the
project's minimal decoder supports. Simpler and deterministic; ~2.8MB is fine.
"""
import struct, sys
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parent.parent
TSV = ROOT / "assets" / "zh-cn" / "zh-cn.tsv"
TTF = Path(r"C:/Windows/Fonts/simsun.ttc")
OUT = ROOT / "assets" / "zh-cn" / "fnt32.ckf"

PX = 32               # cell height / font size
MAXW = 32             # max glyph width
SPACING = 0
ADVANCE = 32          # full-width advance for CJK
INK_THRESHOLD = 128
K_SCALE_BOOST = 1.10  # matches fontgen.cpp:宋体墨迹约占 em 的 90%

def collect_codepoints():
    cps = set()
    for line in TSV.read_text(encoding="utf-8").splitlines():
        for ch in line:
            cp = ord(ch)
            if cp >= 0x80 and not ch.isspace():
                cps.add(cp)
    # VCR banner words must be present even if a future TSV drops them
    for ch in "任务完成失败":
        cps.add(ord(ch))
    return sorted(cps)

def build_frame(body: bytes) -> bytes:
    # LZ4 frame: magic, FLG(version01, no content-size/checksum), BD, HC,
    # then raw blocks (bit31 set), then end mark.
    magic = struct.pack("<I", 0x184D2204)
    flg = 0x60          # version 01, block-independent, no content size/checksum
    bd = 0x00           # 64KB block max (we use one big raw block; decoder ignores)
    hc = 0x00           # header checksum not verified by our decoder
    hdr = magic + bytes([flg, bd, hc])
    out = bytearray(hdr)
    # emit in 64KB raw blocks to stay within frame spec
    BLOCK = 65536
    for off in range(0, len(body), BLOCK):
        chunk = body[off:off+BLOCK]
        out += struct.pack("<I", 0x80000000 | len(chunk))
        out += chunk
    out += struct.pack("<I", 0)   # end mark
    return bytes(out)

def main():
    cps = collect_codepoints()
    print("codepoints:", len(cps))

    # Render font once. ScaleForPixelHeight(PX*1.10) so ink fills ~32px cell,
    # matching fontgen.cpp's kScaleBoost convention.
    size = int(round(PX * K_SCALE_BOOST))
    font = ImageFont.truetype(str(TTF), size)

    glyphs = []       # (cp, w,h,adv,xoff,yoff, pixels bytes)
    pixel_blob = bytearray()
    for cp in cps:
        ch = chr(cp)
        # render onto a roomy canvas
        img = Image.new("L", (PX + 16, PX + 16), 0)
        draw = ImageDraw.Draw(img)
        draw.text((8, 0), ch, font=font, fill=255)
        w0, h0 = img.size
        px = img.load()
        minx, miny, maxx, maxy = w0, h0, -1, -1
        for yy in range(h0):
            for xx in range(w0):
                if px[xx, yy] > INK_THRESHOLD:
                    if xx < minx: minx = xx
                    if xx > maxx: maxx = xx
                    if yy < miny: miny = yy
                    if yy > maxy: maxy = yy
        if maxx < 0:
            # no ink (e.g. whitespace codepoint) -> skip
            continue
        gw = min(maxx - minx + 1, MAXW)
        gh = maxy - miny + 1
        # baseline: glyph ink top relative to cell. Anchor so the ink sits in
        # the upper part of the 32px cell like the source bitmap fonts.
        xoff = 0
        yoff = 0
        buf = bytearray()
        for yy in range(gh):
            for xx in range(gw):
                ink = 0xFF if px[minx + xx, miny + yy] > INK_THRESHOLD else 0x00
                buf += bytes([ink, ink, ink])   # 3BPP, transparent set below
        pos = len(pixel_blob)
        pixel_blob += buf
        glyphs.append((cp, gw, gh, ADVANCE, xoff, yoff, pos, len(buf)))

    n = len(glyphs)
    print("glyphs with ink:", n, "pixels bytes:", len(pixel_blob))

    # body header (20 bytes) + glyph table (16B each) + pixels
    body = bytearray(20 + n * 16)
    body[4] = 0                                   # flag: 3BPP
    struct.pack_into("<H", body, 6, n)
    body[8] = PX                                  # lineH
    body[9] = MAXW                                # maxW
    body[10] = SPACING
    struct.pack_into("<I", body, 12, 0xFF000000)  # transparent = (a=255,r=g=b=0), matches fnt16/20
    for i, (cp, gw, gh, adv, xoff, yoff, pos, nbytes) in enumerate(glyphs):
        off = 20 + i * 16
        struct.pack_into("<I", body, off + 0, cp)
        struct.pack_into("<I", body, off + 4, pos)
        body[off + 8] = gw
        body[off + 9] = gh
        body[off + 10] = adv
        body[off + 11] = xoff & 0xFF
        body[off + 12] = yoff & 0xFF
        # [13..15] left zero
    body += pixel_blob

    frame = build_frame(bytes(body))
    out = b"CKF\x01" + frame
    OUT.write_bytes(out)
    print("wrote", OUT, len(out), "bytes")

if __name__ == "__main__":
    main()
