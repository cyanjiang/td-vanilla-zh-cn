#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""修复语义核对发现的错译（ui.tsv / local.json / td.tsv）。
精确按英文 key 定位，逐条打印 before/after。"""
import os, sys, json

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "assets", "zh-cn")

# (文件, 英文 key(精确), 新译文, 说明). key 为 None 表示按整行 key 匹配（含大小写变体）
FIXES_TSV = [
    # ui.tsv —— 自动字典错译，与 td.tsv 权威译文对齐
    ("ui.tsv", "RESTATE", "重述任务", "restate=重述任务，非'重申'(reaffirm)"),
    ("ui.tsv", "Restate", "重述任务", "同上（大小写变体）"),
    ("ui.tsv", "VIDEO", "视频", "选项菜单 Video=视频，非'影片'"),
    ("ui.tsv", "Video", "视频", "同上（大小写变体）"),
    ("ui.tsv", "SCROLL SOUTH", "向南滚动", "SOUTH 被误译为'向北滚动'"),
    ("ui.tsv", "Scroll South", "向南滚动", "同上（大小写变体）"),
    ("ui.tsv", "NULL MODEM", "零调制解调器", "漏译 Null，与 td.tsv 一致"),
]

FIXES_JSON = [
    ("Video", "视频", "选项菜单 Video=视频"),
    ("Scroll South", "向南滚动", "SOUTH 误译"),
]


def fix_tsv(fn, fixes, apply):
    path = os.path.join(SRC, fn)
    lines = open(path, encoding="utf-8").read().split("\n")
    key2new = {k: (new, why) for _, k, new, why in fixes if _ == fn}
    n = 0
    for i, line in enumerate(lines):
        if "\t" not in line:
            continue
        k, v = line.split("\t", 1)
        if k in key2new:
            new, why = key2new[k]
            if v != new:
                print(f"  [{fn}:{i+1}] {k!r}: {v!r} -> {new!r}  ({why})")
                if apply:
                    lines[i] = f"{k}\t{new}"
                n += 1
    if apply and n:
        open(path, "w", encoding="utf-8", newline="\n").write("\n".join(lines))
    return n


def fix_json(fixes, apply):
    path = os.path.join(SRC, "local.json")
    data = json.load(open(path, encoding="utf-8"))
    n = 0
    # 递归遍历所有 dict，按 key 精确替换
    def walk(obj):
        nonlocal n
        if isinstance(obj, dict):
            for k, v in list(obj.items()):
                for key, new, why in fixes:
                    if k == key and isinstance(v, str) and v != new:
                        print(f"  [local.json] {k!r}: {v!r} -> {new!r}  ({why})")
                        obj[k] = new
                        n += 1
                walk(v)
        elif isinstance(obj, list):
            for it in obj:
                walk(it)
    walk(data)
    if apply and n:
        json.dump(data, open(path, "w", encoding="utf-8"), ensure_ascii=False, indent=4)
    return n


def main():
    apply = "--apply" in sys.argv
    print("=== 预览 ===" if not apply else "=== 应用 ===")
    total = 0
    for fn in ("ui.tsv", "td.tsv", "vc.tsv"):
        fs = [f for f in FIXES_TSV if f[0] == fn]
        if fs:
            total += fix_tsv(fn, [(fn, k, nw, why) for _, k, nw, why in fs], apply)
    total += fix_json(FIXES_JSON, apply)
    print(f"合计 {total} 处" + ("（已写回）" if apply else "（预览，未写回）"))


if __name__ == "__main__":
    main()
