#!/usr/bin/env python3
"""ONE-TIME MIGRATION: build single SRT from the historical TSV + whisper SRTs.

The old fmv_zh-cn.tsv (now kept only in work/fmv/history/) stored frame numbers
computed as round(seconds * 15). This tool matches each translated TSV row back
to the original whisper SRT cue by frame number, then emits the cue's REAL
timestamp (HH:MM:SS,mmm) with the Chinese text. Movies are separated by
NOTE movie=xxx lines so the whole corpus lives in one standard-SRT file.

The generated SRT is now the single source of truth; this script is retained
for provenance / regeneration only and is not part of the runtime or build.

Output: assets/fmv/fmv_zh-cn.srt
"""
import csv
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRT_DIR = ROOT / "work" / "fmv" / "srt"
TSV = ROOT / "work" / "fmv" / "history" / "fmv_zh-cn.tsv"
OUT = ROOT / "assets" / "fmv" / "fmv_zh-cn.srt"
FPS = 15


def parse_ts(s):
    h, m, rest = s.split(":")
    sec, ms = rest.split(",")
    return int(h) * 3600 + int(m) * 60 + int(sec) + int(ms) / 1000.0


def fmt_ts(t):
    if t < 0:
        t = 0.0
    ms = int(round(t * 1000.0))
    h, ms = divmod(ms, 3600000)
    m, ms = divmod(ms, 60000)
    s, ms = divmod(ms, 1000)
    return f"{h:02d}:{m:02d}:{s:02d},{ms:03d}"


def read_cues(name):
    """Return list of (start_sec, end_sec, raw_text) from a whisper SRT."""
    path = SRT_DIR / (name + ".srt")
    if not path.exists():
        return []
    lines = [l.strip() for l in path.read_text(errors="replace").splitlines()]
    cues = []
    i = 0
    while i < len(lines):
        if lines[i].isdigit() and i + 1 < len(lines) and "-->" in lines[i + 1]:
            a, b = lines[i + 1].split("-->")
            start = parse_ts(a.strip())
            end = parse_ts(b.strip())
            j = i + 2
            body = []
            while j < len(lines) and lines[j]:
                body.append(lines[j])
                j += 1
            cues.append((start, end, " ".join(body).strip()))
            i = j
        else:
            i += 1
    return cues


def main():
    rows = list(csv.DictReader(TSV.open(encoding="utf-8"), delimiter="\t"))
    movies = []
    for r in rows:
        m = r["movie"].strip().lower()
        if m and m not in movies:
            movies.append(m)

    out_lines = []
    seq = 0
    cue_count = 0
    unresolved = []
    for movie in movies:
        cues = read_cues(movie)
        # frame -> real start timestamp (build_fmv_table used round(ts*15))
        start_by_frame = {}
        for start, end, text in cues:
            start_by_frame.setdefault(round(start * FPS), (start, end))
        # end_frame was min(round(end*15), next_cue_start). build_fmv_table
        # clamps each cue's end to the NEXT cue's start, so that mapping wins.
        # Build the next-start table first, then fall back to the real end.
        end_by_frame = {}
        for idx, (start, end, text) in enumerate(cues):
            if idx + 1 < len(cues):
                end_by_frame[round(cues[idx + 1][0] * FPS)] = cues[idx + 1][0]
        for start, end, text in cues:
            end_by_frame.setdefault(round(end * FPS), end)

        out_lines.append(f"NOTE movie={movie}")
        out_lines.append("")
        mrows = [r for r in rows if r["movie"].strip().lower() == movie]
        for r in mrows:
            sf = int(r["start_frame"])
            ef = int(r["end_frame"])
            zh = r["chinese"].replace("\\n", "\n").strip()
            if not zh:
                continue
            real_start = start_by_frame.get(sf, (sf / FPS, None))[0]
            real_end = end_by_frame.get(ef, ef / FPS)
            if real_end <= real_start:
                real_end = real_start + 0.5 / FPS
            if sf not in start_by_frame:
                unresolved.append((movie, sf))
            seq += 1
            out_lines.append(str(seq))
            out_lines.append(f"{fmt_ts(real_start)} --> {fmt_ts(real_end)}")
            out_lines.append(zh)
            out_lines.append("")
            cue_count += 1
        out_lines.append("")

    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_text("\n".join(out_lines).rstrip() + "\n", encoding="utf-8")
    print(f"SRT_OK {OUT} movies={len(movies)} cues={cue_count} unresolved={len(unresolved)}")
    if unresolved[:10]:
        print("unresolved sample:", unresolved[:10])


if __name__ == "__main__":
    main()
