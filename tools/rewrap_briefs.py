#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把 vc.tsv 中「带换行标记」的简报译文里超宽行按语义断到 <=22 汉字宽。
   只处理 value 含 \\r/\\n/@ 的长简报；无换行标记的整段 value 跳过。
   文字内容不变，只在语义标点处插入新的换行标记。"""
import os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VC = os.path.join(ROOT, "assets", "zh-cn", "vc.tsv")
TARGET = 38   # 目标宽度（CJK=2 => 19 汉字）
HARD = 46     # 超过此宽度才断
LIT = chr(92) + 'r'   # 字面 \r

SPLIT_RE = re.compile(r'(\\\\r|\\\\n|@)')   # 捕获分隔标记本身

def width(s):
    return sum(2 if '\u4e00' <= c <= '\u9fff' else 1 for c in s)

STRONG = set("。！？!?")
WEAK = set("，,；;：:、")

def rewrap_seg(seg):
    if width(seg) <= HARD:
        return [seg]
    lines = []
    start = 0
    n = len(seg)
    while start < n:
        # 累加宽度直到 TARGET，然后找最近语义断点
        w = 0
        i = start
        while i < n and w < TARGET:
            w += 2 if '\u4e00' <= seg[i] <= '\u9fff' else 1
            i += 1
        # 从 i 往前找语义断点（优先强标点）
        cut = -1
        for back in range(0, min(14, i - start)):
            pos = i - 1 - back
            if seg[pos] in STRONG:
                cut = pos + 1
                break
        if cut < 0:
            for back in range(0, min(10, i - start)):
                pos = i - 1 - back
                if seg[pos] in WEAK:
                    cut = pos + 1
                    break
        if cut < 0:
            cut = i  # 强制断在目标宽度处
        piece = seg[start:cut]
        if piece:
            lines.append(piece)
        start = cut
    return lines

def main():
    apply = "--apply" in sys.argv
    lines = open(VC, encoding="utf-8").read().split("\n")
    changed = []
    for idx, line in enumerate(lines):
        if "\t" not in line:
            continue
        key, val = line.split("\t", 1)
        if len(key) < 60:
            continue
        # 跳过没有换行标记的整段文本
        parts = SPLIT_RE.split(val)
        has_sep = any(p in ('\\\\r', '\\\\n', '@') for p in parts)
        if not has_sep:
            continue
        new_parts = []
        for p in parts:
            if p in ('\\\\r', '\\\\n', '@'):
                new_parts.append(p)
            else:
                segs = rewrap_seg(p)
                if len(segs) > 1:
                    for si, s in enumerate(segs):
                        if si > 0:
                            new_parts.append(LIT)
                        new_parts.append(s)
                else:
                    new_parts.append(p)
        newval = "".join(new_parts)
        if newval != val:
            lines[idx] = key + "\t" + newval
            changed.append((key[:55], val, newval))
    print(f"共 {len(changed)} 条改动\n")
    for k, old, new in changed:
        print("KEY:", k)
        print("  -", old)
        print("  +", new)
        print()
    if apply:
        open(VC, "w", encoding="utf-8", newline="").write("\n".join(lines))
        print("-- 已写回", VC)
    else:
        print("(预览，加 --apply 写回)")

if __name__ == "__main__":
    main()
