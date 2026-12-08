#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
analyze_fmv_trace.py -- offline analyser for the FMV diagnostic trace build.

Reads <game_dir>/vc_fmv_trace.jsonl (one JSON object per line) plus the
vc_fmv_dump_<pid>/ directory, and produces:

  * a human-readable timeline of every Play_Movie call, with the caller RVA,
    the raw name, subtitle-table availability and per-frame caption text;
  * PNG reconstructions of the dumped 320x200 indexed VQA frames (palette
    applied, 6-bit -> 8-bit, nearest CGA-style scaling), using ONLY the Python
    standard library.

Usage:
    python analyze_fmv_trace.py "D:\\Games\\RTS\\WestWood\\C&C95"

The trace file is produced by the debug build when td_launcher.ini has
Trace=1. It is written next to vanillatd.exe.
"""
import json
import os
import re
import sys
import struct
import zlib
from collections import OrderedDict

W, H = 320, 200

# The C-side tracer writes a permissive "pseudo-JSON": hex pointers such as
# "buf":2b14b912490 are emitted unquoted, so strict json.loads() rejects every
# line; and Windows paths end in an unescaped backslash that eats the closing
# quote. Anchor on the KEY (which is always clean) and take its value up to the
# next `,"key":` boundary or the closing brace. This keeps every captured field.
_KEY = re.compile(r'"([A-Za-z_][A-Za-z0-9_]*)"\s*:\s*')
_FIELD = re.compile(r'\s*"([A-Za-z_][A-Za-z0-9_]*)"\s*:\s*')


def _parse_line(line):
    obj = {}
    marks = [(m.group(1), m.start(), m.end()) for m in _KEY.finditer(line)]
    for i, (key, _s, vend) in enumerate(marks):
        stop = marks[i + 1][1] if i + 1 < len(marks) else len(line)
        val = line[vend:stop].rstrip()
        if val.endswith(','):
            val = val[:-1].rstrip()
        if val.endswith('}'):
            val = val[:-1].rstrip()
        if val.startswith('"'):
            val = val[1:]
            if val.endswith('"'):
                val = val[:-1]
        else:
            # Bare token: convert known numeric fields (decimal or hex string).
            if key in ("t", "seq", "frame", "ink", "outline", "sum", "buf",
                       "retAbs", "retRVA", "theme", "loaded", "entries",
                       "subFirst", "subLast", "active", "fmvMovies", "pid", "pal"):
                try:
                    if key in ("retAbs", "retRVA", "buf"):
                        val = int(val, 16)
                    else:
                        val = int(val, 10)
                except ValueError:
                    pass
        obj[key] = val
    return obj


def read_trace(game_dir):
    path = os.path.join(game_dir, "vc_fmv_trace.jsonl")
    rows = []
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            obj = _parse_line(line)
            if obj:
                rows.append(obj)
            else:
                rows.append({"e": "MALFORMED", "raw": line[:200]})
    return rows


def write_indexed_png(path, pixels, palette_bytes):
    """pixels: H*W bytes of palette indices; palette_bytes: 768 bytes 6-bit RGB."""
    raw = bytearray()
    for y in range(H):
        raw.append(0)  # filter type 0
        raw.extend(pixels[y * W:(y + 1) * W])

    def chunk(tag, data):
        c = struct.pack(">I", len(data)) + tag + data
        return c + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    # 256-entry PLTE, scaled from 6-bit to 8-bit.
    plte = bytearray()
    for i in range(256):
        r = palette_bytes[i * 3] & 0x3F
        g = palette_bytes[i * 3 + 1] & 0x3F
        b = palette_bytes[i * 3 + 2] & 0x3F
        plte.extend((r * 4, g * 4, b * 4))

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 3, 0, 0, 0))
    png += chunk(b"PLTE", bytes(plte))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 6))
    png += chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        sys.exit(1)
    game_dir = sys.argv[1]
    rows = read_trace(game_dir)

    print("=" * 78)
    print("FMV TRACE ANALYSIS")
    print("=" * 78)

    init = next((r for r in rows if r.get("e") == "INIT"), None)
    if init:
        print("INIT: active={active} fmvMovies={fmvMovies} dump={dump}".format(**init))
    malformed = [r for r in rows if r.get("e") == "MALFORMED"]
    if malformed:
        print("WARN: {0} malformed line(s) (abrupt exit)".format(len(malformed)))

    # Group by PLAY sequence.
    plays = OrderedDict()
    palettes = {}
    for r in rows:
        e = r.get("e")
        if e == "PLAY":
            plays[r["seq"]] = {"play": r, "frames": []}
        elif e == "FRAME":
            seq = r.get("seq")
            if seq in plays:
                plays[seq]["frames"].append(r)
        elif e == "PAL":
            palettes[r.get("seq")] = r.get("file")

    if not plays:
        print("No PLAY events captured. Did the game run with Trace=1?")
        return

    for seq, obj in plays.items():
        p = obj["play"]
        frames = obj["frames"]
        print("\n" + "-" * 78)
        print("PLAY #{seq}: name={name!r} norm={norm!r}".format(**p))
        print("  retRVA=0x{retRVA:x}  theme={theme} clrscrn={clrscrn}".format(**p))
        print("  subtitle-entry={loaded} entries={entries} range=[{subFirst},{subLast}] active={active}".format(**p))
        if frames:
            f0, f1 = frames[0]["frame"], frames[-1]["frame"]
            with_text = [fr for fr in frames if fr.get("text")]
            sums = set(fr.get("sum") for fr in frames)
            print("  frames={0} frameRange=[{1}..{2}] framesWithText={3} distinctBuffers={4}".format(
                len(frames), f0, f1, len(with_text), len(sums)))
            # Collapse consecutive identical caption text.
            last = None
            for fr in frames:
                t = fr.get("text", "")
                if t and t != last:
                    print("    @frame {0:5d} ink={1} outline={2} TEXT={3!r}".format(
                        fr["frame"], fr.get("ink"), fr.get("outline"), t))
                last = t
        else:
            print("  (no FRAME events -- movie may have been skipped)")

    # Dump directory from INIT, rebuild PNGs.
    dump = init.get("dump") if init else None
    if not dump:
        candidate = [d for d in os.listdir(game_dir) if d.startswith("vc_fmv_dump_")]
        dump = os.path.join(game_dir, candidate[0]) if candidate else None
    if dump and os.path.isdir(dump):
        pngdir = os.path.join(dump, "png")
        os.makedirs(pngdir, exist_ok=True)
        pal_files = {}
        for fn in os.listdir(dump):
            if fn.startswith("pal_") and fn.endswith(".bin"):
                seq = int(fn[4:6], 10)
                with open(os.path.join(dump, fn), "rb") as f:
                    pal_files[seq] = f.read(768)
        n = 0
        for fn in sorted(os.listdir(dump)):
            if fn.startswith("f_") and fn.endswith(".bin"):
                # f_<seq>_<frame>.bin
                parts = fn[2:-4].split("_")
                seq = int(parts[0], 10)
                frame = int(parts[1], 10)
                pal = pal_files.get(seq)
                if not pal:
                    continue
                with open(os.path.join(dump, fn), "rb") as f:
                    pix = f.read(W * H)
                if len(pix) != W * H:
                    continue
                out = os.path.join(pngdir, "seq{0:02d}_f{1:05d}.png".format(seq, frame))
                write_indexed_png(out, pix, pal)
                n += 1
        print("\nRebuilt {0} frame PNG(s) in {1}".format(n, pngdir))

    print("\nDONE")


if __name__ == "__main__":
    main()
