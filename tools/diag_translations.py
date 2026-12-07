#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""扫描 td.tsv 对照表，找出可疑译文：截断/格式符不匹配/换行不一致/残留英文。"""
import os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ALIGN = os.path.join(ROOT, "extracted_text", "alignment_td.txt")

def unescape(s):
    return s.replace("\\r", "\r").replace("\\n", "\n").replace("\\\\", "\\")

def load():
    rows = []
    for line in open(ALIGN, encoding="utf-8"):
        if line.startswith("#"): continue
        parts = line.rstrip("\n").split("\t")
        if len(parts) < 3: continue
        rows.append((int(parts[0]), unescape(parts[1]), unescape(parts[2])))
    return rows

def cjk_len(s):
    return sum(1 for c in s if '\u4e00' <= c <= '\u9fff')

def main():
    rows = load()
    cats = {"truncated": [], "format": [], "newline": [], "residual_en": [], "out_of_range": []}
    for i, en, zh in rows:
        if en == "<OUT OF RANGE>":
            cats["out_of_range"].append((i, en, zh))
            continue
        # 格式符检查
        enf = re.findall(r"%[-+ #0-9.]*[a-zA-Z]", en)
        zhf = re.findall(r"%[-+ #0-9.]*[a-zA-Z]", zh)
        if sorted(enf) != sorted(zhf):
            cats["format"].append((i, en, zh))
        # 换行检查
        if en.count("\r") != zh.count("\r") or en.count("\n") != zh.count("\n"):
            cats["newline"].append((i, en, zh))
        # 截断：英文长（>35 且 >=2 个分句/空格多）但中文很短
        en_clean = en.replace("\r"," ").replace("\n"," ")
        words = len(en_clean.split())
        cl = cjk_len(zh)
        if words >= 8 and cl <= 6 and len(en) > 35:
            cats["truncated"].append((i, en, zh))
        # 残留英文单词（连续 >=3 字母，排除常见缩写/格式）
        en_words = re.findall(r"[A-Za-z]{3,}", zh)
        stoplist = {"COM","IRQ","CD","TV","GDI","NOD","MCV","SAM","TXT","OK","Wchat","SETUP","Internet","Planet","Westwood","Windows","modem","dial","error","Error","Mission"}
        leftovers = [w for w in en_words if w not in stoplist]
        if leftovers and cjk_len(zh) > 0:
            cats["residual_en"].append((i, en, zh, leftovers))

    names = {
        "truncated": "疑似截断（英文长句->中文过短）",
        "format": "格式符不匹配",
        "newline": "换行符数量不一致",
        "residual_en": "译文残留英文",
        "out_of_range": "原文越界（conquer.eng 无对应）",
    }
    for k in ["truncated","format","newline","residual_en","out_of_range"]:
        print(f"\n===== {names[k]} ({len(cats[k])}) =====")
        for r in cats[k]:
            i, en, zh = r[0], r[1], r[2]
            en1 = en.replace("\r","\\r").replace("\n","\\n")
            zh1 = zh.replace("\r","\\r").replace("\n","\\n")
            extra = ""
            if len(r) > 3: extra = "  [" + ",".join(r[3]) + "]"
            print(f"{i}\tEN: {en1}\n \tZH: {zh1}{extra}")

if __name__ == "__main__":
    main()
