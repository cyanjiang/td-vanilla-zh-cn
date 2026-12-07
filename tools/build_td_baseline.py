#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""建立 TD 真实英文字符串基准：
  1) MIX CCLOCAL.MIX/conquer.eng 的 NUL 分隔文本
  2) MIX 内 mission.ini / scb*.ini 的文本值（简报/任务名）
  3) Vanilla-Conquer 源码 conquer.h 的 TXT_ 注释原文
  4) 源码所有 C++ 字符串字面量（exe 硬编码 UI）
基准只用于判定 ui.tsv 的英文 key 是否为 TD 可能出现。"""
import os
import re
import glob
import json

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MIXTXT = os.path.join(ROOT, 'extracted_text', 'mix_all')
VC = r'D:\Users\ChenJiang\WorkBuddy\2026-11-15-23-12-32\Vanilla-Conquer\tiberiandawn'
OUT = os.path.join(ROOT, 'extracted_text', 'td_baseline.json')

base = set()
src = {}


def printable(s):
    return s and all(32 <= ord(c) < 127 or c in '\r\n\t' for c in s)


# 1) conquer.eng: NUL 分隔
eng = os.path.join(MIXTXT, 'CCLOCAL__conquer.eng')
n_eng = 0
if os.path.exists(eng):
    d = open(eng, 'rb').read()
    for p in d.split(b'\x00'):
        s = p.decode('latin1')
        if printable(s):
            base.add(s)
            n_eng += 1

# 2) 所有 .ini 文本值（简报/任务名）
n_ini = 0
for f in glob.glob(os.path.join(MIXTXT, '*.ini')):
    for line in open(f, encoding='latin1', errors='replace'):
        m = re.match(r'^\s*[^=;\[#]+=\s*(.*?)\s*$', line)
        if m and printable(m.group(1)):
            base.add(m.group(1))
            n_ini += 1

# 3) conquer.h TXT_ 注释
n_txt = 0
h = open(os.path.join(VC, 'conquer.h'), encoding='latin1', errors='replace').read()
for m in re.finditer(r'#define\s+TXT_\w+\s+\d+\s*//\s*(.*)', h):
    s = m.group(1).strip()
    if printable(s):
        base.add(s)
        n_txt += 1

# 4) C++ 字符串字面量
n_lit = 0
for f in glob.glob(os.path.join(VC, '**', '*.cpp'), recursive=True) + \
         glob.glob(os.path.join(VC, '**', '*.h'), recursive=True):
    try:
        t = open(f, encoding='latin1', errors='replace').read()
    except OSError:
        continue
    for m in re.finditer(r'"((?:[^"\\]|\\.)*)"', t):
        s = m.group(1)
        if re.search(r'[A-Za-z]{3}', s) and len(s) < 160:
            base.add(s)
            n_lit += 1

json.dump(sorted(base), open(OUT, 'w', encoding='utf-8'), ensure_ascii=False, indent=1)
print('eng segments:', n_eng)
print('ini values  :', n_ini)
print('TXT_ literals:', n_txt)
print('C++ literals:', n_lit)
print('UNIQUE baseline:', len(base))
print('->', OUT)
