#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""交叉验证：td.tsv(数字id) 的英文原文取自 conquer.h，再到 ui.tsv(英文key)
里查同一英文的译文。两表独立生成，译文不一致的列出来人工复核。
能抓出『Video->显示』这类 ui.tsv 正确、td.tsv 错误的错译。"""
import os, re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VC = r"D:\Users\ChenJiang\WorkBuddy\2026-11-15-23-12-32\Vanilla-Conquer\tiberiandawn\conquer.h"
SRC = os.path.join(ROOT, "assets", "zh-cn")
OUT = os.path.join(ROOT, "extracted_text", "audit", "crosscheck.txt")


def load_ids(path):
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


def norm(s):
    return re.sub(r"\s+", " ", s.strip().strip('"')).lower()


def main():
    ids = load_ids(VC)
    td = load_tsv(os.path.join(SRC, "td.tsv"))
    # ui.tsv: 小写英文 -> 译文集合（含大小写变体，取全部）
    ui = {}
    for k, v in load_tsv(os.path.join(SRC, "ui.tsv")):
        ui.setdefault(norm(k), []).append(v)

    out = []
    for k, zh_td in td:
        if not k.isdigit():
            continue
        i = int(k)
        en = ids.get(i)
        if not en:
            continue
        # conquer.h 注释里的英文可能被截断(带空格结尾)，ui.tsv 用完整原文
        key = norm(en)
        if key not in ui:
            continue
        zh_ui_set = ui[key]
        # 完全一致或包含关系视为一致
        vals = set(zh_ui_set)
        if zh_td in vals:
            continue
        # 去掉标点后比较
        def clean(s):
            return re.sub(r"[\s:：.。,，!！?？]", "", s)
        if any(clean(zh_td) == clean(z) for z in vals):
            continue
        out.append((i, en, zh_td, " | ".join(sorted(vals))))

    with open(OUT, "w", encoding="utf-8") as f:
        f.write("# id\t英文原文\ttd.tsv译文\tui.tsv译文\n")
        for i, en, ztd, zui in out:
            f.write(f"{i}\t{en}\t{ztd}\t{zui}\n")
    print(f"译文不一致 {len(out)} 条 -> {OUT}")
    for i, en, ztd, zui in out:
        print(f"{i:3d} {en!r:32s} td={ztd!r:24s} ui={zui!r}")


if __name__ == "__main__":
    main()
