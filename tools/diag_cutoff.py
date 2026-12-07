#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""找出中文译文被截断的条目：以悬空动词/介词结尾，或明显半句。"""
import os, re
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ALIGN = os.path.join(ROOT, "extracted_text", "alignment_td.txt")

def unescape(s): return s.replace("\\r","\r").replace("\\n","\n").replace("\\\\","\\")

# 悬空结尾：这些字/词结尾说明句子被截断
DANGLING = ["以","请","在","和","与","为","的","了","是","要","将","把","被","从","对","向","给","或","及","并","而","则","请检查","无法","错误 - ","不能","没有","无法","不行","正在","请用","请按","或","、","（","(","/","-","："]

def main():
    rows=[]
    for line in open(ALIGN,encoding="utf-8"):
        if line.startswith("#"): continue
        p=line.rstrip("\n").split("\t")
        if len(p)<3: continue
        rows.append((int(p[0]),unescape(p[1]),unescape(p[2])))
    print("===== 译文疑似截断（结尾悬空）=====")
    n=0
    for i,en,zh in rows:
        if en=="<OUT OF RANGE>": continue
        z=zh.rstrip("\r\n 。.!！?？")
        hit=None
        for d in DANGLING:
            if z.endswith(d):
                hit=d; break
        # 额外：中文很短（<=4汉字）但英文明显是完整句（>=5词，无格式符）
        wc=len(en.replace("\r"," ").replace("\n"," ").split())
        cj=sum(1 for c in zh if '\u4e00'<=c<='\u9fff')
        short_sentence = wc>=6 and cj<=5 and '%' not in en
        if hit or short_sentence:
            n+=1
            e1=en.replace("\r","\\r").replace("\n","\\n")
            z1=zh.replace("\r","\\r").replace("\n","\\n")
            why=[]
            if hit: why.append("结尾="+hit)
            if short_sentence: why.append("英文%d词/中文%d字"%(wc,cj))
            print(f"{i}\t[{','.join(why)}]\n \tEN: {e1}\n \tZH: {z1}")
    print(f"\n共 {n} 条疑似截断")

if __name__=="__main__": main()
