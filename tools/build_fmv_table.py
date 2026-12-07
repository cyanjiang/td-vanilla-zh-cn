#!/usr/bin/env python3
"""Convert timestamped whisper SRTs into a frame-based subtitle draft table.

Output columns: movie, start_frame, end_frame, speaker, english, chinese.
Frames use the VQA's own 15 fps clock, so the runtime only needs the frame
number already passed to VQ_Call_Back.
"""
import re
import struct
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRT_DIR = ROOT / "work" / "fmv" / "srt"
VQA_DIR = ROOT / "work" / "fmv" / "vqa"
INVENTORY = ROOT / "work" / "fmv" / "inventory.tsv"
OUT = ROOT / "assets" / "fmv" / "fmv_zh-cn.tsv"
FPS = 15


def parse_ts(s):
    h, m, rest = s.split(":")
    sec, ms = rest.split(",")
    return int(h) * 3600 + int(m) * 60 + int(sec) + int(ms) / 1000.0


def frame_count(name):
    data = (VQA_DIR / (name + ".vqa")).read_bytes()[:64]
    # VQHD data begins at 20: version, flags, frames, width, height...
    return struct.unpack_from("<H", data, 24)[0]


def main():
    OUT.parent.mkdir(parents=True, exist_ok=True)
    speech = set()
    for line in INVENTORY.read_text(encoding="utf-8").splitlines()[1:]:
        cols = line.split("\t")
        if len(cols) == 4 and cols[3] == "speech":
            speech.add(cols[0])

    rows = []
    for name in sorted(speech):
        total = frame_count(name)
        text = (SRT_DIR / (name + ".srt")).read_text(errors="replace")
        lines = [l.strip() for l in text.splitlines()]
        cues = []
        i = 0
        while i < len(lines):
            if lines[i].isdigit() and i + 1 < len(lines) and "-->" in lines[i + 1]:
                a, b = lines[i + 1].split("-->")
                start = max(0, round(parse_ts(a.strip()) * FPS))
                end = min(total, round(parse_ts(b.strip()) * FPS))
                j = i + 2
                body = []
                while j < len(lines) and lines[j]:
                    body.append(lines[j])
                    j += 1
                raw = " ".join(body).strip()
                cleaned = re.sub(r"\([^)]*\)|\[[^\]]*\]", "", raw)
                words = re.findall(r"[A-Za-z']+", cleaned)
                if len(words) >= 2 and end > start:
                    cues.append((start, end, raw.replace("\t", " ")))
                i = j
            else:
                i += 1
        # whisper.cpp can emit overlapping segments. Cutting each cue at the
        # next cue's start keeps at most one subtitle visible at a time.
        resolved = []
        for idx, (start, end, en) in enumerate(cues):
            if idx + 1 < len(cues):
                end = min(end, cues[idx + 1][0])
            if end - start >= 6:
                resolved.append((start, end, en))
        for start, end, en in resolved:
            rows.append((name, start, end, "", en, ""))

    with OUT.open("w", encoding="utf-8") as f:
        f.write("movie\tstart_frame\tend_frame\tspeaker\tenglish\tchinese\n")
        for r in rows:
            f.write("\t".join(str(x) for x in r) + "\n")
    print(f"TABLE_OK {OUT} rows={len(rows)} movies={len(speech)}")


if __name__ == "__main__":
    main()
