#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""比对 ui.tsv / local.json 的英文 key 是否在 TD 基准中。
输出：命中 / 未命中清单。未命中 = TD 中不存在，候选清理。
归一化：去首尾引号与控制字符、dipthong(’->')、折叠空白、小写。
额外：句子片段用"子串包含"再救一次（简报按行拆分，key 可能是半句）。"""
import os
import re
import json

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
A = os.path.join(ROOT, 'assets', 'zh-cn')
BASE = json.load(open(os.path.join(ROOT, 'extracted_text', 'td_baseline.json'), encoding='utf-8'))


def norm(s):
    s = s.strip().strip('"')
    s = ''.join(c for c in s if c in '\r\n\t' or ord(c) >= 32)
    s = s.replace('\u2019', "'").replace('\u2018', "'")
    s = re.sub(r'\s+', ' ', s).lower()
    return s.strip()


bn = set()
for s in BASE:
    n = norm(s)
    if n:
        bn.add(n)
# 基准的"整段"，用于子串救援（长句被拆成多行 key）
btext = '\n'.join(bn)

rows = []
for ln, line in enumerate(open(os.path.join(A, 'ui.tsv'), encoding='utf-8'), 1):
    if line.startswith('#') or '\t' not in line:
        continue
    k, v = line.rstrip('\n').split('\t', 1)
    nk = norm(k)
    hit = nk in bn
    reason = 'exact' if hit else ''
    if not hit and len(nk) >= 12:
        # 半句救援：key 是否作为子串出现在某个基准长句中
        if nk in btext:
            hit = True
            reason = 'substr'
    rows.append({'line': ln, 'key': k, 'zh': v, 'hit': hit, 'reason': reason})

hit = [r for r in rows if r['hit']]
miss = [r for r in rows if not r['hit']]
json.dump(rows, open(os.path.join(ROOT, 'extracted_text', 'ui_baseline_audit.json'), 'w', encoding='utf-8'),
          ensure_ascii=False, indent=1)
print('ui.tsv total :', len(rows))
print('HIT  (exact+substr):', len(hit), ' exact:', sum(1 for r in hit if r['reason'] == 'exact'),
      ' substr:', sum(1 for r in hit if r['reason'] == 'substr'))
print('MISS (cleanup cand):', len(miss))
print('\n--- MISS 前 80 ---')
for r in miss[:80]:
    print(r['line'], repr(r['key'][:60]), '=>', repr(r['zh'][:40]))
