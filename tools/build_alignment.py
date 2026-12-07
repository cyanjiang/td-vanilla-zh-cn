#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""建立 conquer.eng 权威原文 <-> td.tsv 中文译文 的 id 对照表。"""
import os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ENG = os.path.join(ROOT, "extracted_text", "conquer_cclocal.eng")
TD = os.path.join(ROOT, "assets", "zh-cn", "td.tsv")

def load_eng():
    d = open(ENG, "rb").read()
    start = d.find(b"%3d.%02d")
    assert start >= 0, "string table start not found"
    raw = d[start:]
    parts = raw.split(b"\x00")
    strs = []
    for p in parts:
        try:
            s = p.decode("latin1")
        except Exception:
            s = ""
        strs.append(s)
    return strs

def load_td():
    m = {}
    for line in open(TD, encoding="utf-8"):
        line = line.rstrip("\n").rstrip("\r")
        if not line or line.startswith("#"):
            continue
        if "\t" not in line:
            continue
        k, v = line.split("\t", 1)
        k = k.strip()
        if k.isdigit():
            m[int(k)] = v
    return m

def main():
    eng = load_eng()
    td = load_td()
    mode = sys.argv[1] if len(sys.argv) > 1 else "all"
    print(f"# conquer.eng strings from id1: {len(eng)}; td.tsv numeric ids: {len(td)}")
    print(f"# td.tsv id range: {min(td)}..{max(td)}")
    for i, zh in sorted(td.items()):
        en = eng[i-1] if i-1 < len(eng) else "<OUT OF RANGE>"
        en1 = en.replace("\\", "\\\\").replace("\r", "\\r").replace("\n", "\\n")
        zh1 = zh.replace("\\", "\\\\").replace("\r", "\\r").replace("\n", "\\n")
        if mode == "empty-zh" and zh.strip():
            continue
        if mode == "empty-en" and en.strip():
            continue
        print(f"{i}\t{en1}\t{zh1}")

if __name__ == "__main__":
    main()
