#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""生成四张译文表的『英文原文 -> 中文译文』审计视图，供逐条语义核对。

- td.tsv: 数字 id，原文从 Vanilla-Conquer conquer.h 的 #define TXT_* 注释取得。
- ui.tsv / vc.tsv: key 本身就是英文原文。
"""
import os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VC = r"D:\Users\ChenJiang\WorkBuddy\2026-11-15-23-12-32\Vanilla-Conquer\tiberiandawn\conquer.h"
AUDIT = os.path.join(ROOT, "extracted_text", "audit")
os.makedirs(AUDIT, exist_ok=True)


def load_txt_ids(path):
    """id -> 英文原文（从 #define TXT_NAME  id // English 提取）"""
    out = {}
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = re.match(r"\s*#define\s+TXT_\w+\s+(\d+)\s*//\s*(.*?)\s*$", line)
            if m:
                out[int(m.group(1))] = m.group(2)
    return out


def load_tsv(path):
    rows = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\n")
            if not line or line.startswith("#") or "\t" not in line:
                continue
            k, v = line.split("\t", 1)
            rows.append((k, v))
    return rows


def dump(name, pairs):
    path = os.path.join(AUDIT, name + ".txt")
    with open(path, "w", encoding="utf-8") as f:
        for en, zh in pairs:
            f.write(f"{en}\t{zh}\n")
    print(f"{name}: {len(pairs)} rows -> {path}")
    return path


def main():
    ids = load_txt_ids(VC)
    print(f"conquer.h TXT_ ids: {len(ids)}")

    # td: numeric id -> english
    for name in ("td",):
        pairs = []
        for k, v in load_tsv(os.path.join(ROOT, "assets", "zh-cn", name + ".tsv")):
            if k.isdigit():
                i = int(k)
                pairs.append((ids.get(i, f"<id {i} 无原文>"), v))
            else:
                pairs.append((k, v))
        dump("audit_" + name, pairs)

    # ui / vc: key is english
    for name in ("ui", "vc"):
        pairs = load_tsv(os.path.join(ROOT, "assets", "zh-cn", name + ".tsv"))
        dump("audit_" + name, pairs)


if __name__ == "__main__":
    main()
