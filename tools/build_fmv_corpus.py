#!/usr/bin/env python3
"""Extract FMV audio from C&C95 MOVIES.MIX for subtitle authoring.

The MIX directory stores member offsets relative to the byte after the
directory, not as absolute file positions.  This script uses that base
explicitly; tools/mix_extract.py was corrected to do the same.
"""
import os
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from mix_extract import load_db, Mix  # noqa: E402

GAME = Path(r"D:\SteamLibrary\steamapps\common\Command & Conquer")
ROOT = Path(__file__).resolve().parents[1]
WORK = ROOT / "work" / "fmv"
VQA_DIR = WORK / "vqa"
WAV_DIR = WORK / "wav"


def main():
    VQA_DIR.mkdir(parents=True, exist_ok=True)
    WAV_DIR.mkdir(parents=True, exist_ok=True)
    db, h2n = load_db()
    mix = Mix(GAME / "MOVIES.MIX", h2n)
    names = sorted({n for n, _, _ in mix.members() if n and n.lower().endswith(".vqa")})
    print(f"VQA_COUNT {len(names)}")

    for name in names:
        path = VQA_DIR / name
        if not path.exists():
            data = mix.read(name)
            path.write_bytes(data)
        wav = WAV_DIR / (Path(name).stem + ".wav")
        if not wav.exists():
            subprocess.run(
                ["ffmpeg", "-y", "-v", "error", "-i", str(path), "-vn",
                 "-acodec", "pcm_s16le", str(wav)],
                check=False,
            )
        print(f"OK {name} {path.stat().st_size} -> {wav.name} "
              f"({wav.stat().st_size if wav.exists() else 0})")
    mix.close()
    print("CORPUS_OK")


if __name__ == "__main__":
    main()
