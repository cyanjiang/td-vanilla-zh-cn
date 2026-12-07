#!/usr/bin/env python3
"""Batch-transcribe extracted FMV audio to SRT with local whisper.cpp."""
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WAV_DIR = ROOT / "work" / "fmv" / "wav"
SRT_DIR = ROOT / "work" / "fmv" / "srt"
MODEL = "tools/whisper/ggml-small.en.bin"


def main():
    SRT_DIR.mkdir(parents=True, exist_ok=True)
    wavs = sorted(p for p in WAV_DIR.glob("*.wav") if p.stat().st_size > 0)
    print(f"TRANSCRIBE_COUNT {len(wavs)}", flush=True)
    done = failed = 0
    for wav in wavs:
        dst = SRT_DIR / (wav.stem + ".srt")
        if dst.exists() and dst.stat().st_size > 0:
            done += 1
            continue
        af = (f"whisper=model={MODEL}:language=en:format=srt:"
              f"destination={dst.relative_to(ROOT).as_posix()}")
        proc = subprocess.run(
            ["ffmpeg", "-y", "-v", "error", "-i", str(wav), "-af", af,
             "-f", "null", "-"],
            cwd=ROOT,
            check=False,
        )
        if proc.returncode == 0 and dst.exists() and dst.stat().st_size > 0:
            done += 1
            print(f"OK {wav.stem}", flush=True)
        else:
            failed += 1
            print(f"FAIL {wav.stem}", flush=True)
    print(f"TRANSCRIBE_DONE ok={done} fail={failed}", flush=True)


if __name__ == "__main__":
    main()
